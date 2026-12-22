/*
 *  mhuxd - mircoHam device mutliplexer/demultiplexer
 *  Copyright (C) 2012-2026  Matthias Moeller, DJ5QV
 *
 *  This program can be distributed under the terms of the GNU GPLv2.
 *  See the file COPYING
 */

/*
 * Decoder for the CAT protocol of the Ten-Tec OMNI-VII (model 588), see
 * docs/task_native_cat.md. "*A<data>" sets, "?A" asks, the radio answers
 * "A<data>"; every frame ends with CR. The data is partly binary and may
 * contain a CR itself (frequencies do), so commands and answers are framed by
 * their documented lengths. Sets get no answer, a command the radio doesn't
 * accept gets "Z<c>". Pure code, like cat_civ.c.
 */

#ifndef CAT_TENTEC_H
#define CAT_TENTEC_H

#include <stddef.h>
#include <stdint.h>
#include "cat.h"
#include "cat_state.h"

#define TENTEC_MAX_FRAME 64	// longer frames are dropped

struct cat_tentec;

struct cat_tentec *cat_tentec_create(struct cat_state *st);
void cat_tentec_destroy(struct cat_tentec *tt);
// Called for every frame, for the CAT monitor and tests.
void cat_tentec_set_frame_cb(struct cat_tentec *tt, cat_frame_cb cb, void *user_data);
// client: 1..CAT_MAX_CLIENTS for CAT_DIR_HOST, ignored otherwise.
void cat_tentec_feed(struct cat_tentec *tt, enum cat_dir dir, int client, const uint8_t *buf, size_t len,
		     uint64_t t_ms);
const struct cat_stats *cat_tentec_get_stats(const struct cat_tentec *tt);
// CAT_PENDING_* flags: commands that may still get an answer.
unsigned cat_tentec_pending(const struct cat_tentec *tt, uint64_t t_ms);
// The client has a frame partly received or a command that may still get an answer.
int cat_tentec_client_busy(const struct cat_tentec *tt, int client, uint64_t t_ms);
// Forgets the client's commands waiting for an answer and its partly received frame.
void cat_tentec_client_discard(struct cat_tentec *tt, int client);
// A frame that stops short is noticed after a gap (TENTEC_*_GAP_MS): with the next data, or
// with this call, which the caller makes now and then.
void cat_tentec_expire(struct cat_tentec *tt, uint64_t t_ms);

// Bytes of a frame come at most this far apart.
#define TENTEC_CMD_GAP_MS 300
#define TENTEC_ANSWER_GAP_MS 100
// An answer comes within this time, or the query is given up.
#define TENTEC_ANSWER_MS 1000
// A set has no answer, but may get an error: it keeps the line this long.
#define TENTEC_SET_WAIT_MS 100
// "?*" is answered with a series of frames, which is over after a pause of this length.
#define TENTEC_ALL_GAP_MS 150

#endif // CAT_TENTEC_H
