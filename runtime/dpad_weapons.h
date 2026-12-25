/* [moonriver] D-pad weapon sets (issue #162): hold a D-pad direction to store the weapons in Bayonetta's hands and on her
 * feet on it, tap it to load them into her other weapon set. Here: the button logic and the text form of the stored pairs;
 * the loading is game_shim_eh.c dpad_tick, the settings nnpad_sdl.c.
 * Pure header for standalone unit testing (tests/dpad_weapons_test.c). */
#ifndef MOONRIVER_DPAD_WEAPONS_H
#define MOONRIVER_DPAD_WEAPONS_H

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define DPAD_HOLD_NS 500000000LL
#define DPAD_PAD_BITS 0x0f00000fu       /* the D-pad in the game's pad words, both forms (rebind.h) */

/* directions: 0 Up, 1 Down, 2 Left, 3 Right */
static const uint32_t dpad_dir_bit[4] = {0x8u, 0x4u, 0x1u, 0x2u};

/* what the game library tells the runtime (game_dpad_event): kind | dir << 4 | set << 6 | hand << 8 | leg << 16 */
enum { DPAD_STORED = 1, DPAD_LOADED, DPAD_EMPTY, DPAD_NOT_OWNED, DPAD_NOT_NOW };

typedef struct { int armed, dir; long long since; } DpadWeapons;        /* dir: the direction held + 1, 0 = none or already stored */

/* once a frame with the game's held buttons: -1 nothing, 0..3 that direction was tapped, 4..7 it has now been held long enough.
 * A direction already down when it goes live (a menu closing) counts only once the D-pad has been let go. */
static inline int dpad_weapons_step(DpadWeapons *s, int live, long long now_ns, uint32_t held) {
    int d = -1, ret = -1;
    for (int i = 0; i < 4; i++) if (held & dpad_dir_bit[i]) { d = i; break; }
    if (!live) { s->armed = 0; s->dir = 0; return -1; }
    if (d < 0) {
        if (s->dir) ret = s->dir - 1;
        s->armed = 1; s->dir = 0;
        return ret;
    }
    if (s->armed) { s->armed = 0; s->dir = d + 1; s->since = now_ns; }
    else if (s->dir && s->dir != d + 1) s->dir = 0;                     /* rolled over to another direction: neither */
    else if (s->dir && now_ns - s->since >= DPAD_HOLD_NS) { s->dir = 0; return 4 + d; }
    return -1;
}

/* the weapon ids by slot: 0 is the guns she starts with, the others are in the game's file table at 0x710152dfe8 */
static inline int dpad_pair_valid(int hand, int leg) {
    return hand >= 0 && hand < 16 && leg >= 0 && leg < 16 && (0xf1bfu >> hand & 1) && (0xb1cbu >> leg & 1);
}

/* "13/13 - 7/6 -" (Up Down Left Right) <-> hand | leg << 8, -1 = empty. Anything that is not a pair reads as empty. */
static inline void dpad_pairs_parse(const char *t, int out[4]) {
    for (int i = 0; i < 4; i++) {
        int h, l, n = 0;
        out[i] = -1;
        while (*t == ' ' || *t == '\t') t++;
        if (sscanf(t, "%d/%d%n", &h, &l, &n) == 2 && (!t[n] || t[n] == ' ' || t[n] == '\t') && dpad_pair_valid(h, l)) out[i] = h | l << 8;
        while (*t && *t != ' ' && *t != '\t') t++;
    }
}
static inline void dpad_pairs_format(const int in[4], char *t, size_t cap) {
    size_t n = 0;
    t[0] = 0;
    for (int i = 0; i < 4 && n < cap; i++) {
        if (in[i] < 0) n += (size_t)snprintf(t + n, cap - n, "%s-", i ? " " : "");
        else n += (size_t)snprintf(t + n, cap - n, "%s%d/%d", i ? " " : "", in[i] & 0xff, in[i] >> 8);
    }
}

#endif
