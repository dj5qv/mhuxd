/*
 *  mhuxd - mircoHam device mutliplexer/demultiplexer
 *  Copyright (C) 2012-2026  Matthias Moeller, DJ5QV
 *
 *  This program can be distributed under the terms of the GNU GPLv2.
 *  See the file COPYING
 */

/*
 * Command layouts: Ten-Tec "OMNI-VII Programmer's Reference Guide" 1.009,
 * compared with Hamlib's backend (rigs/tentec/omnivii.c).
 */

#include <stdlib.h>
#include <string.h>
#include "cat_tentec.h"

#define CR 0x0d
#define PEND_MAX 8

// Length of a frame, see cmd_len() and answer_len().
#define LEN_MORE 0		// can't tell yet
#define LEN_TEXT (-1)		// text, ends with the first CR

struct tt_rx {
	uint8_t buf[TENTEC_MAX_FRAME];
	size_t len;
	uint64_t t_ms;		// last byte
	int broken;		// doesn't fit the expected length: dropped at the next CR
};

// A framer per source: one per client (index client - 1), mhuxd's own queries, the radio.
#define RX_OWN   CAT_MAX_CLIENTS
#define RX_RADIO (CAT_MAX_CLIENTS + 1)
#define RX_NUM   (CAT_MAX_CLIENTS + 2)

struct tt_pending {
	char key[3];		// "A", or "C1X" for the commands of REMOTE mode
	uint64_t t_ms;		// sent, or the last answer to "?*"
	uint8_t own;		// mhuxd's own query
	uint8_t client;		// the client that sent it
	uint8_t query;		// the radio answers it
	uint8_t answered;	// "?*": the answers have begun
};

struct cat_tentec {
	struct cat_state *st;
	cat_frame_cb cb;
	void *cb_data;
	struct tt_rx rx[RX_NUM];
	struct tt_pending pend[PEND_MAX];
	int npend;
	struct cat_stats stats;
};

struct cat_tentec *cat_tentec_create(struct cat_state *st) {
	struct cat_tentec *tt = calloc(1, sizeof(*tt));
	if(tt)
		tt->st = st;
	return tt;
}

void cat_tentec_destroy(struct cat_tentec *tt) {
	free(tt);
}

void cat_tentec_set_frame_cb(struct cat_tentec *tt, cat_frame_cb cb, void *user_data) {
	tt->cb = cb;
	tt->cb_data = user_data;
}

const struct cat_stats *cat_tentec_get_stats(const struct cat_tentec *tt) {
	return &tt->stats;
}

static void emit(struct cat_tentec *tt, enum cat_frame_kind kind, enum cat_dir dir, const uint8_t *buf,
		 size_t len, int applied, int own, int client, uint64_t t_ms) {
	switch(kind) {
	case CAT_FRAME_REPLY:     tt->stats.replies++; break;
	case CAT_FRAME_UNMATCHED: tt->stats.unmatched++; break;
	case CAT_FRAME_BAD:       tt->stats.bad++; break;
	case CAT_FRAME_DROPPED:   tt->stats.dropped++; break;
	case CAT_FRAME_ERROR:     tt->stats.errors++; break;
	default: break;
	}
	if(applied)
		tt->stats.applied++;
	if(own && dir == CAT_DIR_RADIO)
		tt->stats.own++;

	if(tt->cb) {
		struct cat_frame f = {
			.kind = kind, .dir = dir, .t_ms = t_ms,
			.buf = buf, .len = len, .applied = applied, .text = 1, .own = own,
			.client = client,
		};
		tt->cb(&f, tt->cb_data);
	}
}

/*
 * Frame lengths, including the CR
 */

// Commands to the radio.
static int cmd_len(const uint8_t *b, size_t n) {
	if(b[0] != '*')
		return LEN_TEXT;	// queries, "XX", "ZM"
	if(n < 2)
		return LEN_MORE;
	switch(b[1]) {
	case 'A': case 'B':
		// 4 bytes binary, or in REMOTE mode at least 5 ASCII characters: the radio tells them
		// apart by the position of the CR.
		if(n < 7)
			return LEN_MORE;
		if(b[6] == CR)
			return 7;
		for(size_t i = 2; i < 7; i++)
			if((b[i] < '0' || b[i] > '9') && b[i] != ',' && b[i] != '.')
				return 7;	// binary without its CR
		return LEN_TEXT;
	case 'G': case 'H': case 'I': case 'J': case 'N': case 'U': case 'W': case 'Q': case 'D':
		return 4;
	case 'M': case 'P': case 'T':
		return 5;
	case 'K': case 'L':
		return 6;
	case 'E':			// serial pass through, with a byte count
		return n < 3 ? LEN_MORE : 4 + b[2];
	case 'C':
		if(n < 4)
			return LEN_MORE;
		if(b[2] == '2' && b[3] == 'A')
			return 5;	// start the tuner
		if(b[2] == '2' && b[3] == 'K')
			return 7;	// CW character with a count
		return 6;
	default:
		return LEN_TEXT;
	}
}

// Answers and notifications of the radio.
static int answer_len(const uint8_t *b, size_t n) {
	switch(b[0]) {
	case 'A': case 'B':
		return 6;
	case 'G': case 'H': case 'I': case 'J': case 'N': case 'U': case 'W':
	case 'Q': case '!':		// keys and encoder of the remote pod
	case 'Z':
		return 3;
	case 'M': case 'P':
		return 4;
	case 'K': case 'L':
		return 5;
	case 'S': case 'F':		// 4 digits, transmitting 2 bytes: forward power + 80h, reflected
		return n < 2 ? LEN_MORE : b[1] & 0x80 ? 4 : 6;
	case 'T':			// Ethernet settings
		return 20;
	case 'C':
		if(n < 3)
			return LEN_MORE;
		if(b[1] == '1' && b[2] == 'T')
			return 6;
		if(b[1] == '1' && b[2] == 'X')
			return 7;
		return 5;
	default:			// "@...", "VER ...", " RADIO START ..."
		return LEN_TEXT;
	}
}

/*
 * State. The radio always receives on VFO A; split transmits on VFO B.
 */

static int freq_ok(uint32_t hz) {
	return hz >= 100 && hz <= 54000000;
}

static uint32_t be32(const uint8_t *p) {
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

// "14074000", "14,074,000" in Hz or "14.074" in MHz. 0 if malformed.
static uint32_t ascii_freq(const uint8_t *p, size_t n) {
	uint64_t f = 0;
	int decimals = -1;

	for(size_t i = 0; i < n; i++) {
		if(p[i] == ',')
			continue;
		if(p[i] == '.' && decimals < 0) {
			decimals = 0;
			continue;
		}
		if(p[i] < '0' || p[i] > '9')
			return 0;
		if(decimals == 6)
			continue;	// below 1 Hz
		f = f * 10 + p[i] - '0';
		if(f > UINT32_MAX)
			return 0;
		if(decimals >= 0)
			decimals++;
	}
	for(; decimals >= 0 && decimals < 6; decimals++)
		f *= 10;
	return f > UINT32_MAX ? 0 : (uint32_t)f;
}

static int apply_freq(struct cat_tentec *tt, int slot, uint32_t hz, uint64_t t) {
	if(!freq_ok(hz))
		return -1;
	cat_state_set_freq(tt->st, slot, hz, t);
	return 1;
}

static enum cat_mode mode_of(uint8_t c) {
	static const enum cat_mode modes[] = {
		CAT_MODE_AM, CAT_MODE_USB, CAT_MODE_LSB, CAT_MODE_CW, CAT_MODE_FM, CAT_MODE_CWR, CAT_MODE_RTTY,
	};
	return c >= '0' && c <= '6' ? modes[c - '0'] : CAT_MODE_NONE;
}

// The ORION's codes, "@RMM<c>".
static enum cat_mode mode_of_orion(uint8_t c) {
	static const enum cat_mode modes[] = {
		CAT_MODE_USB, CAT_MODE_LSB, CAT_MODE_CW, CAT_MODE_CWR, CAT_MODE_AM, CAT_MODE_FM, CAT_MODE_RTTY,
	};
	return c >= '0' && c <= '6' ? modes[c - '0'] : CAT_MODE_NONE;
}

// The radio has no data mode.
static void set_mode(struct cat_tentec *tt, int slot, enum cat_mode mode, uint64_t t) {
	cat_state_set_mode(tt->st, slot, mode, t);
	if(cat_mode_with_data(mode, 1) != mode)
		cat_state_set_data(tt->st, slot, 0, t);
}

static int apply_modes(struct cat_tentec *tt, const uint8_t *p, uint64_t t) {
	enum cat_mode a = mode_of(p[0]), b = mode_of(p[1]);

	if(!a || !b)
		return -1;
	set_mode(tt, CAT_VFO_SEL, a, t);
	set_mode(tt, CAT_VFO_UNSEL, b, t);
	return 1;
}

static int apply_split(struct cat_tentec *tt, uint8_t v, uint64_t t) {
	if(v > 1)
		return -1;
	cat_state_set_split(tt->st, v, t);
	return 1;
}

// p: a set without its '*', or an answer; n: its length with the CR. slot_a: the VFO of an "A"
// frame. Returns 1 if the state was updated, 0 if the frame carries nothing of interest, -1 if
// its values don't fit.
static int apply_frame(struct cat_tentec *tt, const uint8_t *p, size_t n, int slot_a, uint64_t t) {
	switch(p[0]) {
	case 'A': case 'B':
		return apply_freq(tt, p[0] == 'A' ? slot_a : CAT_VFO_UNSEL,
				  n == 6 ? be32(p + 1) : ascii_freq(p + 1, n - 2), t);
	case 'M':
		return apply_modes(tt, p + 1, t);
	case 'N':
		return apply_split(tt, p[1], t);
	case 'C':
		return p[1] == '2' && p[2] == 'B' ? apply_split(tt, p[3], t) : 0;
	case '@':
		// The ORION's formats: "@AF14074000", the answer to ?A with the radio's menu "SERIAL IF"
		// set to "SteppIR/CT", and "@RMM1" to ?RMM.
		if(n == 12 && p[1] == 'A' && (p[2] == 'F' || p[2] == 'f'))
			return apply_freq(tt, CAT_VFO_SEL, ascii_freq(p + 3, 8), t);
		if(n == 6 && !memcmp(p, "@RMM", 4)) {
			enum cat_mode m = mode_of_orion(p[4]);
			if(!m)
				return -1;
			set_mode(tt, CAT_VFO_SEL, m, t);
			return 1;
		}
		return 0;
	default:
		return 0;
	}
}

/*
 * Commands waiting for their answer
 */

static void key_of(const uint8_t *p, size_t n, char key[3]) {
	memset(key, 0, 3);
	key[0] = p[0];
	if(p[0] == 'C' && n > 3)
		memcpy(key, p, 3);
}

static int pend_live(const struct tt_pending *p, uint64_t t) {
	return p->t_ms + (!p->query ? TENTEC_SET_WAIT_MS : p->answered ? TENTEC_ALL_GAP_MS : TENTEC_ANSWER_MS) >= t;
}

// Removes the n oldest.
static void pend_drop(struct cat_tentec *tt, int n) {
	memmove(&tt->pend[0], &tt->pend[n], (tt->npend - n) * sizeof(tt->pend[0]));
	tt->npend -= n;
}

static void pend_clean(struct cat_tentec *tt, int client, uint64_t t) {
	int n = 0;
	for(int i = 0; i < tt->npend; i++)
		if(client ? tt->pend[i].client != client : pend_live(&tt->pend[i], t))
			tt->pend[n++] = tt->pend[i];
	tt->npend = n;
}

static void pend_add(struct cat_tentec *tt, const uint8_t *buf, size_t len, int own, int client, uint64_t t) {
	int text = buf[0] != '*' && buf[0] != '?';

	pend_clean(tt, 0, t);
	if(tt->npend == PEND_MAX)
		pend_drop(tt, 1);
	struct tt_pending *p = &tt->pend[tt->npend++];
	memset(p, 0, sizeof(*p));
	key_of(text ? buf : buf + 1, text ? len : len - 1, p->key);
	p->t_ms = t;
	p->own = own;
	p->client = client;
	p->query = buf[0] == '?' || buf[0] == 'X';
}

// The answer with this key can be the one to the query p.
static int key_match(const struct tt_pending *p, const char key[3]) {
	if(!memcmp(p->key, key, 3))
		return 1;
	// ?S and ?F are the same query. "XX" is answered with " RADIO START ...".
	return (p->key[0] == 'S' && key[0] == 'F') || (p->key[0] == 'F' && key[0] == 'S') ||
	       (p->key[0] == 'X' && key[0] == ' ');
}

// The query an answer belongs to: the oldest one with its key. The radio answers in order, so
// older ones got none. *vfo_b: "A..." answers ?B (the guide's quick list has it that way, its
// text and Hamlib don't). Returns 0 if there is none.
static int pend_take(struct cat_tentec *tt, const uint8_t *buf, size_t len, uint64_t t, int *own, int *client,
		     int *vfo_b) {
	int found = -1, error = buf[0] == 'Z';
	char key[3];

	pend_clean(tt, 0, t);
	if(!tt->npend)
		return 0;
	if(error) {
		found = 0;
	} else {
		int orion = buf[0] == '@' && len > 2;
		key_of(orion ? buf + 1 : buf, orion ? len - 1 : len, key);
		for(int i = 0; i < tt->npend && found < 0; i++)
			if(tt->pend[i].query && (tt->pend[i].key[0] == '*' || key_match(&tt->pend[i], key)))
				found = i;
		for(int i = 0; i < tt->npend && found < 0 && buf[0] == 'A'; i++) {
			if(tt->pend[i].query && tt->pend[i].key[0] == 'B') {
				found = i;
				*vfo_b = 1;
			}
		}
	}
	if(found < 0)
		return 0;
	*own = tt->pend[found].own;
	*client = tt->pend[found].client;
	if(tt->pend[found].key[0] == '*' && !error) {
		tt->pend[found].t_ms = t;
		tt->pend[found].answered = 1;
		pend_drop(tt, found);
	} else {
		pend_drop(tt, found + 1);
	}
	return 1;
}

static void process_frame(struct cat_tentec *tt, enum cat_dir dir, int client, const uint8_t *buf, size_t len,
			  uint64_t t) {
	int own = dir == CAT_DIR_OWN, vfo_b = 0, r = 0;

	tt->stats.frames++;
	if(!tt->st->vfo_ab.valid)
		cat_state_select_vfo(tt->st, 0, t);

	if(dir != CAT_DIR_RADIO) {
		pend_add(tt, buf, len, own, client, t);
		// The radio limits a frequency out of its range: that is no error, the next answer tells.
		if(buf[0] == '*' && len > 2)
			r = apply_frame(tt, buf + 1, len - 1, CAT_VFO_SEL, t);
		emit(tt, CAT_FRAME_CMD, dir, buf, len, r > 0, own, client, t);
		return;
	}

	if(buf[0] == 'Q' || buf[0] == '!') {
		emit(tt, CAT_FRAME_UNSOLICITED, dir, buf, len, 0, 0, 0, t);
		return;
	}
	int reply = pend_take(tt, buf, len, t, &own, &client, &vfo_b);
	if(buf[0] == 'Z') {
		emit(tt, CAT_FRAME_ERROR, dir, buf, len, 0, own, client, t);
		return;
	}
	r = apply_frame(tt, buf, len, vfo_b ? CAT_VFO_UNSEL : CAT_VFO_SEL, t);
	emit(tt, r < 0 ? CAT_FRAME_BAD : reply ? CAT_FRAME_REPLY :
	     buf[0] == ' ' ? CAT_FRAME_UNSOLICITED :	// " RADIO START ..." after switching on
	     CAT_FRAME_UNMATCHED, dir, buf, len, r > 0, own, client, t);
}

/*
 * Framer
 */

static void rx_drop(struct cat_tentec *tt, enum cat_dir dir, int client, struct tt_rx *rx, size_t len) {
	emit(tt, CAT_FRAME_DROPPED, dir, rx->buf, len, 0, dir == CAT_DIR_OWN, client, rx->t_ms);
	memmove(rx->buf, rx->buf + len, rx->len - len);
	rx->len -= len;
	rx->broken = 0;
}

static void rx_expire(struct cat_tentec *tt, enum cat_dir dir, int client, struct tt_rx *rx, uint64_t t) {
	if(rx->len && rx->t_ms + (dir == CAT_DIR_RADIO ? TENTEC_ANSWER_GAP_MS : TENTEC_CMD_GAP_MS) < t)
		rx_drop(tt, dir, client, rx, rx->len);
}

static void rx_byte(struct cat_tentec *tt, enum cat_dir dir, int client, struct tt_rx *rx, uint8_t b, uint64_t t) {
	rx_expire(tt, dir, client, rx, t);
	rx->t_ms = t;
	// The answer to "XX" begins with two CRs.
	if(!rx->len && b == CR)
		return;
	rx->buf[rx->len++] = b;

	int want = rx->broken ? LEN_TEXT : dir == CAT_DIR_RADIO ? answer_len(rx->buf, rx->len) :
								  cmd_len(rx->buf, rx->len);
	if(b == CR && (want == LEN_TEXT || (size_t)want == rx->len)) {
		if(rx->broken) {
			rx_drop(tt, dir, client, rx, rx->len);
			return;
		}
		size_t len = rx->len;
		rx->len = 0;
		process_frame(tt, dir, client, rx->buf, len, t);
		return;
	}
	if(rx->len == TENTEC_MAX_FRAME) {
		rx_drop(tt, dir, client, rx, rx->len);
		return;
	}
	if(want <= 0 || rx->len < (size_t)want)
		return;

	// No CR where it belongs. With a CR before that, a byte was lost and the next frame has
	// begun after it; without, the rest up to the next CR belongs to the broken frame.
	size_t cut = rx->len;
	while(cut && rx->buf[cut - 1] != CR)
		cut--;
	if(!cut) {
		rx->broken = 1;
		return;
	}
	uint8_t rest[TENTEC_MAX_FRAME];
	size_t n = rx->len - cut;
	memcpy(rest, rx->buf + cut, n);
	rx->len = cut;
	rx_drop(tt, dir, client, rx, cut);
	for(size_t i = 0; i < n; i++)
		rx_byte(tt, dir, client, rx, rest[i], t);
}

void cat_tentec_expire(struct cat_tentec *tt, uint64_t t_ms) {
	for(int i = 0; i < CAT_MAX_CLIENTS; i++)
		rx_expire(tt, CAT_DIR_HOST, i + 1, &tt->rx[i], t_ms);
	rx_expire(tt, CAT_DIR_RADIO, 0, &tt->rx[RX_RADIO], t_ms);
}

static int rx_partial(const struct tt_rx *rx, uint64_t t_ms) {
	return rx->len && rx->t_ms + TENTEC_CMD_GAP_MS >= t_ms;
}

unsigned cat_tentec_pending(const struct cat_tentec *tt, uint64_t t_ms) {
	unsigned r = 0;

	for(int c = 0; c < CAT_MAX_CLIENTS; c++)
		if(rx_partial(&tt->rx[c], t_ms))
			r |= CAT_PENDING_CLIENT;
	for(int i = 0; i < tt->npend; i++)
		if(pend_live(&tt->pend[i], t_ms))
			r |= tt->pend[i].own ? CAT_PENDING_OWN : CAT_PENDING_CLIENT;
	return r;
}

int cat_tentec_client_busy(const struct cat_tentec *tt, int client, uint64_t t_ms) {
	if(client < 1 || client > CAT_MAX_CLIENTS)
		return 0;
	if(rx_partial(&tt->rx[client - 1], t_ms))
		return 1;
	for(int i = 0; i < tt->npend; i++)
		if(tt->pend[i].client == client && pend_live(&tt->pend[i], t_ms))
			return 1;
	return 0;
}

void cat_tentec_client_discard(struct cat_tentec *tt, int client) {
	if(client < 1 || client > CAT_MAX_CLIENTS)
		return;
	tt->rx[client - 1].len = 0;
	tt->rx[client - 1].broken = 0;
	pend_clean(tt, client, 0);
}

void cat_tentec_feed(struct cat_tentec *tt, enum cat_dir dir, int client, const uint8_t *buf, size_t len,
		     uint64_t t_ms) {
	struct tt_rx *rx;

	switch(dir) {
	case CAT_DIR_HOST:
		if(client < 1 || client > CAT_MAX_CLIENTS)
			return;
		rx = &tt->rx[client - 1];
		break;
	case CAT_DIR_OWN:
		rx = &tt->rx[RX_OWN];
		client = 0;
		break;
	case CAT_DIR_RADIO:
		rx = &tt->rx[RX_RADIO];
		client = 0;
		break;
	default:
		return;
	}
	for(size_t i = 0; i < len; i++)
		rx_byte(tt, dir, client, rx, buf[i], t_ms);
}
