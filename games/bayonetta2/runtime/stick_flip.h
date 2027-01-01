/* The left stick goes straight from one side to the other (issue #192: S then W on the keyboard).
 *
 * Pure header for standalone unit testing (tests/stick_flip_test.c). */
#ifndef MOONRIVER_STICK_FLIP_H
#define MOONRIVER_STICK_FLIP_H

#include <stdint.h>

#define STICK_X1 0x10000u       /* the pad words' bits for the left stick's directions: one pair for each axis */
#define STICK_X2 0x20000u
#define STICK_Y1 0x40000u
#define STICK_Y2 0x80000u

/* the frame's pressed and released pad words: one way is let go in the same frame as the other way starts */
static inline int stick_flipped(uint32_t pressed, uint32_t released) {
    return ((pressed & STICK_X1) && (released & STICK_X2)) || ((pressed & STICK_X2) && (released & STICK_X1)) ||
           ((pressed & STICK_Y1) && (released & STICK_Y2)) || ((pressed & STICK_Y2) && (released & STICK_Y1));
}

#endif
