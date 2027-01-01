/* Unit test for games/bayonetta2/runtime/lock_dodge.h (issue #189: Jump is Dodge while Lock-On is held).
 *   clang -O2 -Wall -Wextra -Werror -I games/bayonetta2/runtime tests/lock_dodge_test.c -o /tmp/lock_dodge_test && /tmp/lock_dodge_test */
#include <assert.h>
#include <stdio.h>
#include "lock_dodge.h"

enum { LOCK = 0x800, JUMP = 0x20, DODGE = 0x4000, PUNCH = 0x40 };
static int on;
static uint32_t prev;

/* one frame with these buttons held: what the game gets must be want_held, with the edges that go with it */
static void frame(int live, uint32_t held, uint32_t want_held, uint32_t want_pressed, uint32_t want_released) {
    uint32_t pad[4] = {held, held & ~prev, prev & ~held, held & ~prev};
    prev = held;
    lock_dodge_step(&on, live, LOCK, JUMP, DODGE, pad);
    assert(pad[0] == want_held && pad[1] == want_pressed && pad[2] == want_released && pad[3] == want_pressed);
}

int main(void) {
    /* without Lock-On it jumps, and locking on during the jump changes nothing */
    frame(1, JUMP, JUMP, JUMP, 0);
    frame(1, JUMP | LOCK, JUMP | LOCK, LOCK, 0);
    frame(1, LOCK, LOCK, 0, JUMP);
    /* with Lock-On it dodges, held for as long as the button, other buttons untouched */
    frame(1, LOCK | JUMP | PUNCH, LOCK | DODGE | PUNCH, DODGE | PUNCH, 0);
    frame(1, LOCK | JUMP, LOCK | DODGE, 0, PUNCH);
    frame(1, JUMP, DODGE, 0, LOCK);
    frame(1, 0, 0, 0, DODGE);
    /* the next press without Lock-On is a jump again */
    frame(1, JUMP, JUMP, JUMP, 0);
    frame(1, 0, 0, 0, JUMP);
    /* both in one frame is a dodge */
    frame(1, LOCK | JUMP, LOCK | DODGE, LOCK | DODGE, 0);
    frame(1, 0, 0, 0, LOCK | DODGE);
    /* off, in a menu or in a mash prompt: nothing changes */
    frame(0, LOCK | JUMP, LOCK | JUMP, LOCK | JUMP, 0);
    frame(1, LOCK | JUMP, LOCK | JUMP, 0, 0);
    puts("lock_dodge_test: ok");
    return 0;
}
