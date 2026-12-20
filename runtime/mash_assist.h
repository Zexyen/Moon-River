/* [moonriver] Mash assist (issue #140): while the game shows a mash prompt (Torture Attack and the like), a face button the
 * player holds is handed to the game as presses at a steady rate, so the prompt can be done without rapid presses.
 * Works on the game's own pad words (held, pressed, released, repeat: game_shim_eh.c recomps_rebind_pad), after rebinding.
 * Pure header for standalone unit testing (tests/mash_assist_test.c). */
#ifndef MOONRIVER_MASH_ASSIST_H
#define MOONRIVER_MASH_ASSIST_H

#include <stdint.h>

#define MASH_BUTTONS 0x00f0u            /* A B X Y of the game's pad word (rebind.h) */
#define MASH_HALF_NS 50000000LL         /* held and let go 50 ms each: 10 presses a second, at any frame rate */

typedef struct { uint32_t prev; int up; long long flip_ns; } MashAssist;

/* once a frame; pad = { held, pressed, released, repeat }. live = the option is on and a mash prompt is up. */
static inline void mash_assist_step(MashAssist *s, int live, long long now_ns, uint32_t pad[4]) {
    uint32_t m = live ? pad[0] & MASH_BUTTONS : 0;
    if (!m) { s->up = 0; s->flip_ns = now_ns; s->prev = pad[0] & MASH_BUTTONS; return; }
    if (now_ns - s->flip_ns >= MASH_HALF_NS) { s->up = !s->up; s->flip_ns = now_ns; }
    if (s->up) pad[0] &= ~m;
    uint32_t o = pad[0] & MASH_BUTTONS;
    pad[1] = (pad[1] & ~MASH_BUTTONS) | (o & ~s->prev);
    pad[2] = (pad[2] & ~MASH_BUTTONS) | (s->prev & ~o);
    pad[3] = (pad[3] & (~MASH_BUTTONS | o)) | (pad[1] & MASH_BUTTONS);
    s->prev = o;
}

#endif
