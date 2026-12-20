/* Unit test for runtime/mash_assist.h (issue #140: a held button becomes steady presses while a mash prompt is up).
 *   clang -O2 -Wall -Wextra -Werror -I runtime tests/mash_assist_test.c -o /tmp/mash_assist_test && /tmp/mash_assist_test */
#include <assert.h>
#include <stdio.h>
#include "mash_assist.h"

/* hold `held` for a second at this frame rate; returns the presses the game saw on `bit` */
static int presses(int live, int fps, uint32_t held, uint32_t bit) {
    MashAssist s = {0};
    int n = 0, down = 0;
    uint32_t last = 0;
    for (int f = 0; f < fps; f++) {
        uint32_t pad[4] = {held, held & ~last, last & ~held, 0};     /* the game's own edges: one press on the first frame */
        last = held;
        mash_assist_step(&s, live, (long long)f * 1000000000LL / fps, pad);
        assert(!(pad[1] & ~pad[0]) && !(pad[2] & pad[0]));           /* pressed only while held, released only while up */
        assert(!!(pad[0] & bit) == (down ^ !!(pad[1] & bit) ^ !!(pad[2] & bit)));   /* every change has its edge */
        down = !!(pad[0] & bit);
        n += !!(pad[1] & bit);
    }
    return n;
}

int main(void) {
    assert(presses(0, 60, 0x10, 0x10) == 1);                         /* off, or no prompt: a hold is one press */
    for (int fps = 20; fps <= 240; fps += 10) {                      /* about 10 a second at any frame rate */
        int n = presses(1, fps, 0x10, 0x10);
        assert(n >= 6 && n <= 11);
    }
    assert(presses(1, 60, 0x10, 0x40) == 0);                         /* a button not held is never pressed */
    assert(presses(1, 60, 0x0810, 0x0800) == 1);                     /* shoulder buttons and the rest are left alone */
    {   /* letting go is seen at once, and nothing is pressed afterwards */
        MashAssist s = {0};
        uint32_t pad[4] = {0x10, 0x10, 0, 0};
        mash_assist_step(&s, 1, 0, pad);
        assert(pad[0] == 0x10 && pad[1] == 0x10);
        uint32_t up[4] = {0, 0, 0x10, 0};
        mash_assist_step(&s, 1, 16000000LL, up);
        assert(up[0] == 0 && up[1] == 0 && up[2] == 0x10);
        for (int f = 2; f < 30; f++) { uint32_t idle[4] = {0}; mash_assist_step(&s, 1, f * 16000000LL, idle); assert(!idle[0] && !idle[1]); }
    }
    puts("mash_assist_test: ok");
    return 0;
}
