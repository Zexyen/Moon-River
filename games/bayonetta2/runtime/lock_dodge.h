/* Jump dodges while locked on (issue #189, as in Bayonetta 1).
 *
 * Pure header for standalone unit testing (tests/lock_dodge_test.c). */
#ifndef MOONRIVER_LOCK_DODGE_H
#define MOONRIVER_LOCK_DODGE_H

#include <stdint.h>

/* pad: the frame's pad words, held / pressed / released / repeat. The press decides, so letting go of Lock-On doesn't turn
 * a held dodge into a jump, and a jump that started without it stays one. on: this press is a dodge. */
static inline void lock_dodge_step(int *on, int live, uint32_t lock, uint32_t jump, uint32_t dodge, uint32_t pad[4]) {
    if (!live) { *on = 0; return; }
    if (pad[1] & jump) *on = (pad[0] & lock) != 0;
    if (!*on) return;
    *on = (pad[0] & jump) != 0;
    for (int i = 0; i < 4; i++) if (pad[i] & jump) pad[i] = (pad[i] & ~jump) | dodge;
}

#endif
