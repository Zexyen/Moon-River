/* Gameplay button rebinding (Bayonetta 2 v1.2): the prompts' side of it.
 *
 * The pad layer (affogato/runtime/nnhid.c) gives the game its buttons as the player bound them, in play only. Here
 * r[b] is the physical Pro button that triggers Type A's logical button b, RB_NONE where nothing does: what the
 * game's own prompts must show.
 *
 * Pro button numbering matches nnpad.h / nnhid.c:
 *   0 A, 1 B, 2 X, 3 Y, 4 STICK_L, 5 STICK_R, 6 L, 7 R, 8 ZL, 9 ZR,
 *   10 PLUS, 11 MINUS, 12 LEFT, 13 UP, 14 RIGHT, 15 DOWN.
 *
 * Bayonetta 2 internal pad bitmask (f_7100d9f83c / f_7100d9eef4, c_0122.c):
 *   low 16 bits: 0x0001 Left, 0x0002 Right, 0x0004 Down, 0x0008 Up,
 *                0x0010 A, 0x0020 B, 0x0040 X, 0x0080 Y,
 *                0x0100 Plus, 0x0200 Minus,
 *                0x0400 L, 0x0800 ZL, 0x1000 L3, 0x2000 R, 0x4000 ZR, 0x8000 R3.
 *   bits 24..27: non-exclusive D-pad Left/Right/Down/Up (0x01000000..0x08000000).
 *   bits 16..23: left/right stick directions; bit 28: touch (preserved as-is). */
#ifndef BAYONETTA2_REBIND_H
#define BAYONETTA2_REBIND_H

#include <stdint.h>

enum {
    RB_A = 0, RB_B, RB_X, RB_Y,
    RB_STICK_L, RB_STICK_R,
    RB_L, RB_R, RB_ZL, RB_ZR,
    RB_PLUS, RB_MINUS,
    RB_LEFT, RB_UP, RB_RIGHT, RB_DOWN,
    RB_NONE = 255
};

/* Bayonetta 2 low-16-bit mask for each Pro button 0..15. */
static const uint32_t rb_game_bit[16] = {
    0x0010u, 0x0020u, 0x0040u, 0x0080u,   /* A, B, X, Y */
    0x1000u, 0x8000u,                     /* STICK_L, STICK_R */
    0x0400u, 0x2000u, 0x0800u, 0x4000u,   /* L, R, ZL, ZR */
    0x0100u, 0x0200u,                     /* PLUS, MINUS */
    0x0001u, 0x0008u, 0x0002u, 0x0004u    /* LEFT, UP, RIGHT, DOWN */
};

/* Bayonetta 2 non-exclusive D-pad high bits (bits 24..27) for Pro buttons 0..15. */
static const uint32_t rb_dpad_hi[16] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0x01000000u, 0x08000000u, 0x02000000u, 0x04000000u
};

/* Bayonetta 2 inline button-prompt table IDs (0x7101537d88, searched by f_7100bd1b0c)
 * for each Pro button 0..15. IDs 0 (Confirm) and 1 (Cancel) are menu-only and untouched. */
static const uint8_t rb_pro_to_btn_id[16] = {
    3,  2,  5,  4,    /* A, B, X, Y */
    20, 18,           /* STICK_L, STICK_R */
    8,  6,  9,  7,    /* L, R, ZL, ZR */
    21, 22,           /* PLUS, MINUS */
    15, 13, 16, 14    /* LEFT, UP, RIGHT, DOWN */
};

/* Logical Type A gameplay bits -> the physical pad word. Non-button bits (sticks 0x00ff0000, touch 0x10000000) pass through. */
static inline uint32_t rb_to_pad(const uint8_t r[16], uint32_t w) {
    uint32_t out = w & ~0x0f00ffffu;
    for (int b = 0; b < 16; b++) {
        if (w & (rb_game_bit[b] | rb_dpad_hi[b])) {
            uint8_t p = r[b];
            if (p < 16) out |= rb_game_bit[p] | rb_dpad_hi[p];
        }
    }
    return out;
}

/* Map a Bayonetta 2 guide table button ID (0x7101537d88) to Pro button 0..15, or -1. */
static inline int rb_btn_id_to_pro(uint32_t id) {
    switch (id) {
    case 3:  return RB_A;
    case 2:  return RB_B;
    case 5:  return RB_X;
    case 4:  return RB_Y;
    case 20: return RB_STICK_L;
    case 18: return RB_STICK_R;
    case 8:  return RB_L;
    case 6:  return RB_R;
    case 9:  return RB_ZL;
    case 7:  return RB_ZR;
    case 21: return RB_PLUS;
    case 22: return RB_MINUS;
    case 15: return RB_LEFT;
    case 13: return RB_UP;
    case 16: return RB_RIGHT;
    case 14: return RB_DOWN;
    default: return -1;
    }
}

/* Remap a Bayonetta 2 guide table button ID through r[].
 * Leaves menu Confirm (0), Cancel (1), stick icons, and multi-way D-pad icons untouched. */
static inline uint32_t rb_btn_id(const uint8_t r[16], uint32_t id) {
    int b = rb_btn_id_to_pro(id);
    return b >= 0 && r[b] < 16 ? (uint32_t)rb_pro_to_btn_id[r[b]] : id;
}

#endif
