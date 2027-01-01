/* Unit test for games/bayonetta2/runtime/stick_flip.h (issue #192: S then W within one frame).
 *   clang -O2 -Wall -Wextra -Werror -I games/bayonetta2/runtime tests/stick_flip_test.c -o /tmp/stick_flip_test && /tmp/stick_flip_test */
#include <stdio.h>
#include "stick_flip.h"

#define CHECK(x) do { if (!(x)) { printf("stick_flip_test: line %d failed: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void) {
    CHECK(stick_flipped(STICK_Y1, STICK_Y2) && stick_flipped(STICK_Y2, STICK_Y1));
    CHECK(stick_flipped(STICK_X1, STICK_X2) && stick_flipped(STICK_X2, STICK_X1));
    /* with other buttons, and out of a diagonal */
    CHECK(stick_flipped(STICK_Y1 | 0x40, STICK_Y2 | STICK_X1 | 0x800));
    /* a plain push, a let go, a quarter turn and buttons are none */
    CHECK(!stick_flipped(STICK_Y1, 0) && !stick_flipped(0, STICK_Y1) && !stick_flipped(0, 0));
    CHECK(!stick_flipped(STICK_Y1, STICK_X1) && !stick_flipped(STICK_X2, STICK_Y2) && !stick_flipped(0x40, 0x80));
    puts("stick_flip_test: ok");
    return 0;
}
