/*
 *  mhuxd - mircoHam device mutliplexer/demultiplexer
 *  Copyright (C) 2012-2026  Matthias Moeller, DJ5QV
 *
 *  This program can be distributed under the terms of the GNU GPLv2.
 *  See the file COPYING
 */

/*
 * Native CAT with the Ten-Tec OMNI-VII (src/cat_tentec.c) end to end, through
 * the real router: an emulated keyer with an emulated radio behind it, own
 * queries, two clients on connectors of their own taking turns (each must get
 * exactly the answers to its queries), and Hamlib's backend (rigctl, if
 * installed) on a pseudo terminal connector next to a polling client.
 */

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include "cat_native.h"
#include "app_ctx.h"
#include "channel.h"
#include "device.h"
#include "mhrouter.h"
#include "stubs.h"

#define RIG_OMNI_VII 0x63
#define RADIO_DELAY 0.005	// the radio's processing time before an answer

// Stubs for the router's dependencies
const char *ch_channel2str(int channel) {
	return channel == MH_CHANNEL_R1 ? "R1" : "?";
}

void tty_close(int fd) {
	close(fd);
}

/*
 * Keyer and radio
 */

static int kfd[2] = { -1, -1 };
static ev_io keyer_w;
static struct keyer_rx krx = { -1, 0 };

static uint32_t freq[2] = { 14074000, 7030000 };
static char mode[2] = { '1', '3' };
static uint8_t split;
static int steppir;		// menu "SERIAL IF" = "SteppIR/CT"
static int radio_off;
static int queries, collisions;	// queries the radio got, commands while an answer was due

static uint8_t out[64];		// answer waiting for RADIO_DELAY
static size_t nout;
static ev_timer out_timer;

static void out_cb(struct ev_loop *l, struct ev_timer *w, int revents) {
	uint8_t f[4 * sizeof(out)];
	(void)l; (void)w; (void)revents;
	for(size_t i = 0; i < nout; i++)
		keyer_r1_encode(out[i], f + 4 * i);
	if(write(kfd[1], f, 4 * nout) != (ssize_t)(4 * nout))
		CHECK(0, "keyer write: %s", strerror(errno));
	nout = 0;
}

// Answer to a query, without the '?'. Returns its length.
static size_t radio_answer(const char *q, uint8_t *a) {
	switch(q[0]) {
	case 'A': case 'B': {
		uint32_t f = freq[q[0] - 'A'];
		if(q[0] == 'A' && steppir)
			return sprintf((char *)a, "@AF%08u\r", f);
		a[0] = q[0];
		a[1] = f >> 24;
		a[2] = f >> 16;
		a[3] = f >> 8;
		a[4] = f;
		a[5] = '\r';
		return 6;
	}
	case 'M': return sprintf((char *)a, "M%c%c\r", mode[0], mode[1]);
	case 'N': memcpy(a, (uint8_t[]){ 'N', split, '\r' }, 3); return 3;
	case 'W': memcpy(a, "W\x0d\r", 3); return 3;	// filter 13
	case 'S': return sprintf((char *)a, "S0912\r");
	case 'V': return sprintf((char *)a, "VER 1010-588 RADIO  \r");
	default:  return sprintf((char *)a, "Z%c\r", q[0]);
	}
}

static void radio_rx(uint8_t b) {
	static uint8_t cmd[32];
	static size_t n;
	size_t want = 0;

	if(radio_off)
		return;
	if(!n && nout)
		collisions++;
	cmd[n++] = b;
	if(cmd[0] == '*' && n > 1)
		want = cmd[1] == 'A' || cmd[1] == 'B' ? 7 : cmd[1] == 'M' ? 5 : cmd[1] == 'N' || cmd[1] == 'W' ? 4 : 0;
	if(n < sizeof(cmd) && (want ? n < want : b != '\r' || n < 2))
		return;
	CHECK(b == '\r', "command '%.2s' ends with CR, got %02x", cmd, b);
	if(cmd[0] == '?') {
		queries++;
		nout += radio_answer((char *)cmd + 1, out + nout);
		ev_timer_stop(loop, &out_timer);
		ev_timer_set(&out_timer, RADIO_DELAY, 0.);
		ev_timer_start(loop, &out_timer);
	} else if(want == 7) {
		freq[cmd[1] - 'A'] = (uint32_t)cmd[2] << 24 | cmd[3] << 16 | cmd[4] << 8 | cmd[5];
	} else if(want == 5) {
		mode[0] = cmd[2];
		mode[1] = cmd[3];
	} else if(cmd[1] == 'N') {
		split = cmd[2];
	}
	n = 0;
}

static void keyer_cb(struct ev_loop *l, struct ev_io *w, int revents) {
	uint8_t buf[256], b;
	ssize_t r = read(w->fd, buf, sizeof(buf));
	(void)l; (void)revents;
	for(ssize_t i = 0; i < r; i++)
		if(keyer_r1_decode(&krx, buf[i], &b))
			radio_rx(b);
}

/*
 * Client applications: one query at a time, the answer compared byte by byte
 */

struct client {
	int fd[2];
	const char *polls;	// the queries' letters
	int step;
	int waiting;
	ev_tstamp sent;
	uint8_t rx[64];
	size_t got;
	double ival;
	ev_timer timer;
	int done, timeouts, wrong;
};

static struct client cl[2];

static void client_cb(struct ev_loop *l, struct ev_timer *w, int revents) {
	struct client *c = w->data;
	uint8_t want[64];
	ssize_t r;
	(void)revents;

	r = read(c->fd[1], c->rx + c->got, sizeof(c->rx) - c->got);
	if(r > 0)
		c->got += r;
	if(!c->waiting && c->got) {
		c->wrong++;	// bytes nobody asked for
		c->got = 0;
	}
	if(c->waiting) {
		size_t n = radio_answer(&c->polls[c->step], want);
		if(c->got >= n) {
			if(c->got != n || memcmp(c->rx, want, n))
				c->wrong++;
			c->done++;
			c->waiting = 0;
		} else if(ev_now(l) - c->sent > 0.6) {
			c->timeouts++;
			c->waiting = 0;
		}
		if(c->waiting)
			return;
		c->got = 0;
		c->step++;
	}
	if(!c->polls || ev_now(l) - c->sent < c->ival)
		return;
	if(!c->polls[c->step])
		c->step = 0;
	char q[3] = { '?', c->polls[c->step], '\r' };
	if(write(c->fd[1], q, 3) != 3)
		CHECK(0, "client write: %s", strerror(errno));
	c->sent = ev_now(l);
	c->waiting = 1;
}

static void client_poll(struct client *c, const char *polls, double ival) {
	c->polls = polls;
	c->ival = ival;
	c->step = 0;
	c->done = c->timeouts = c->wrong = 0;
}

static void client_stop(struct client *c) {
	c->ival = 1000;
	run_for(0.2);
}

static void client_init(struct client *c) {
	if(socketpair(AF_UNIX, SOCK_STREAM, 0, c->fd))
		exit(1);
	fcntl(c->fd[0], F_SETFL, O_NONBLOCK);
	fcntl(c->fd[1], F_SETFL, O_NONBLOCK);
	ev_timer_init(&c->timer, client_cb, 0.002, 0.002);
	c->timer.data = c;
	ev_timer_start(loop, &c->timer);
}

/*
 * Tests
 */

static void check_pub(const char *what, uint32_t hz, int keyer_mode) {
	const struct mhc_radio_info *p = last_pub();
	CHECK(p && p->rxFreq == hz && p->mode == keyer_mode, "%s: got %u, keyer mode %d", what, p ? p->rxFreq : 0,
	      p ? p->mode : -9);
}

static void test_own_queries(void) {
	struct client *c = &cl[0];

	run_for(1.0);
	check_pub("own queries, USB", 14074000, MOD_VOICE);
	freq[0] = 14073869;	// 00 d6 c0 0d
	mode[0] = '6';
	run_for(1.2);
	check_pub("front panel, FSK, a CR in the frequency", 14073869, MOD_FSK);
	steppir = 1;
	freq[0] = 7025000;
	mode[0] = '3';
	run_for(1.2);
	check_pub("SERIAL IF = SteppIR/CT, CW", 7025000, MOD_CW);
	steppir = 0;
	CHECK(c->wrong == 0, "idle client got %d answers", c->wrong);

	// The application keeps the values fresh: mhuxd doesn't ask.
	client_poll(c, "AM", 0.1);
	run_for(0.7);
	int before = queries - c->done;
	run_for(1.5);
	CHECK(queries - c->done - before <= 1, "own queries while a client polls: %d", queries - c->done - before);
	CHECK(c->done > 10 && !c->timeouts && !c->wrong, "client: %d answered, %d timeouts, %d wrong", c->done,
	      c->timeouts, c->wrong);

	// It doesn't ask for the mode: mhuxd does, in between.
	client_poll(c, "ASW", 0);
	mode[0] = '0';
	run_for(1.5);
	check_pub("mode found next to a client that polls without pause", 7025000, MOD_VOICE);
	CHECK(c->done > 50 && !c->timeouts && !c->wrong && !collisions,
	      "back to back: %d answered, %d timeouts, %d wrong, %d collisions", c->done, c->timeouts, c->wrong,
	      collisions);
	client_stop(c);

	// Radio off and on again
	radio_off = 1;
	run_for(1.5);
	radio_off = 0;
	freq[0] = 3573000;
	run_for(3.5);
	check_pub("radio off and on", 3573000, MOD_VOICE);
}

static void test_two_clients(struct mh_router *router) {
	struct client *a = &cl[0], *b = &cl[1];

	mhr_add_endpoint_fd(router, b->fd[0], MH_CHANNEL_R1, "cat1_2");
	freq[0] = 14073869;
	split = 1;
	client_poll(a, "ABMNV", 0);
	client_poll(b, "WASBYM", 0);	// Y: error
	run_for(3.0);
	CHECK(a->done > 50 && b->done > 50 && !a->timeouts && !b->timeouts, "two clients: %d and %d answered, "
	      "%d and %d timeouts", a->done, b->done, a->timeouts, b->timeouts);
	CHECK(!a->wrong && !b->wrong, "two clients: %d and %d wrong answers", a->wrong, b->wrong);
	CHECK(!collisions, "two clients: %d commands while an answer was due", collisions);
	CHECK(last_pub()->txFreq == freq[1], "split: tx %u", last_pub()->txFreq);
	client_stop(a);
	client_stop(b);
	mhr_rem_endpoint_fd(router, b->fd[0], MH_CHANNEL_R1);
}

static int child_status = -1;

static void child_cb(struct ev_loop *l, ev_child *w, int revents) {
	(void)revents;
	child_status = w->rstatus;
	ev_child_stop(l, w);
}

static void test_hamlib(struct mh_router *router) {
	struct client *a = &cl[0];
	char txt[512];
	size_t len = 0;
	int out_fd[2];
	ssize_t r;
	ev_child cw;

	int m = posix_openpt(O_RDWR | O_NOCTTY);
	if(m < 0 || grantpt(m) || unlockpt(m) || pipe(out_fd)) {
		CHECK(0, "pseudo terminal: %s", strerror(errno));
		return;
	}
	fcntl(m, F_SETFL, O_NONBLOCK);
	fcntl(out_fd[0], F_SETFL, O_NONBLOCK);
	freq[0] = 14074000;
	mode[0] = '1';
	split = 0;
	mhr_add_endpoint_fd(router, m, MH_CHANNEL_R1, "cat1_3");
	client_poll(a, "MB", 0.05);

	pid_t pid = fork();
	if(pid == 0) {
		dup2(out_fd[1], 1);
		execlp("rigctl", "rigctl", "-m", "16011", "-r", ptsname(m), "f", "m", "F", "7030000", "M", "CW",
		       "0", "f", "m", (char *)NULL);
		_exit(127);
	}
	close(out_fd[1]);
	ev_child_init(&cw, child_cb, pid, 0);
	ev_child_start(loop, &cw);
	for(int i = 0; i < 200 && pid > 0 && child_status < 0; i++) {
		run_for(0.1);
		while((r = read(out_fd[0], txt + len, sizeof(txt) - 1 - len)) > 0)
			len += r;
	}
	if(child_status < 0 && pid > 0)
		kill(pid, SIGKILL);
	ev_child_stop(loop, &cw);
	txt[len] = '\0';
	close(out_fd[0]);
	client_stop(a);
	mhr_rem_endpoint_fd(router, m, MH_CHANNEL_R1);
	close(m);
	if(WIFEXITED(child_status) && WEXITSTATUS(child_status) == 127) {
		printf("skip omni7_test: no rigctl\n");
		return;
	}
	// The width is the emulated radio's filter 13.
	CHECK(child_status == 0 && !strcmp(txt, "14074000\nUSB\n3400\n7030000\nCW\n3400\n"),
	      "rigctl through mhuxd: status %d, '%s'", child_status, txt);
	CHECK(freq[0] == 7030000 && mode[0] == '3', "rigctl sets reached the radio: %u %c", freq[0], mode[0]);
	CHECK(a->done > 5 && !a->timeouts, "client next to rigctl: %d answered, %d timeouts", a->done, a->timeouts);
	check_pub("rigctl sets", 7030000, MOD_CW);
}

int main(void) {
	struct device dev = { .ctl = (struct mh_control *)&dev, .serial = "TEST0001" };
	struct cat_native_cfg cfg = { .radio = 1, .own_queries = 1 };

	loop = ev_default_loop(0);
	signal(SIGPIPE, SIG_IGN);
	if(socketpair(AF_UNIX, SOCK_STREAM, 0, kfd))
		return 1;
	fcntl(kfd[0], F_SETFL, O_NONBLOCK);
	fcntl(kfd[1], F_SETFL, O_NONBLOCK);
	client_init(&cl[0]);
	client_init(&cl[1]);
	dev.router = mhr_create(loop, "TEST0001", 0);
	mhr_set_keyer_fd(dev.router, kfd[0]);
	mhr_add_endpoint_fd(dev.router, cl[0].fd[0], MH_CHANNEL_R1, "cat1");
	ev_io_init(&keyer_w, keyer_cb, kfd[1], EV_READ);
	ev_io_start(loop, &keyer_w);
	ev_timer_init(&out_timer, out_cb, 0., 0.);
	speed_valid = 1;
	speed.rigtype = RIG_OMNI_VII;

	struct cat_native *cn = cat_native_create((app_ctx *)&dev, &dev, &cfg);
	test_own_queries();
	test_two_clients(dev.router);
	test_hamlib(dev.router);

	cat_native_destroy(cn);
	mhr_destroy(dev.router);
	printf("%s omni7_test: radio got %d queries\n", failures ? "FAIL" : "ok  ", queries);
	return failures ? 1 : 0;
}
