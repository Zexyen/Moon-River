/* Unit test for games/bayonetta2/runtime/dpad_weapons.h (issue #162: tap and hold on the D-pad, the stored pairs' text form).
 *   clang -O2 -Wall -Wextra -Werror -I games/bayonetta2/runtime tests/dpad_weapons_test.c -o /tmp/dpad_weapons_test && /tmp/dpad_weapons_test */
#include <assert.h>
#include "dpad_weapons.h"

#define MS 1000000LL

int main(void) {
    for (int fps = 20; fps <= 240; fps += 20) {
        for (int d = 0; d < 4; d++) {
            DpadWeapons s = {0};
            long long t = 0, dt = 1000 * MS / fps;
            uint32_t b = dpad_dir_bit[d];
            int stored = 0;
            assert(dpad_weapons_step(&s, 1, t, 0) == -1);
            assert(dpad_weapons_step(&s, 1, t += dt, b) == -1);
            assert(dpad_weapons_step(&s, 1, t += dt, 0) == d);                      /* a tap, once */
            assert(dpad_weapons_step(&s, 1, t += dt, 0) == -1);
            for (long long end = t + 2000 * MS, at = t; t < end; ) {                /* a hold stores once, at half a second, and is no tap */
                int r = dpad_weapons_step(&s, 1, t += dt, b);
                if (r >= 0) { assert(r == 4 + d && t - at >= 500 * MS && t - at <= 500 * MS + 2 * dt); stored++; }
            }
            assert(stored == 1 && dpad_weapons_step(&s, 1, t += dt, 0) == -1);
        }
    }
    {   /* held before it went live (a menu closing): nothing until it is let go and pressed again */
        DpadWeapons s = {0};
        assert(dpad_weapons_step(&s, 0, 0, 8) == -1);
        for (int i = 1; i < 100; i++) assert(dpad_weapons_step(&s, 1, i * 16 * MS, 8) == -1);
        assert(dpad_weapons_step(&s, 1, 1700 * MS, 0) == -1);
        assert(dpad_weapons_step(&s, 1, 1716 * MS, 8) == -1 && dpad_weapons_step(&s, 1, 1732 * MS, 0) == 0);
        /* going dead in the middle of a press drops it */
        assert(dpad_weapons_step(&s, 1, 1800 * MS, 8) == -1 && dpad_weapons_step(&s, 0, 1816 * MS, 8) == -1);
        assert(dpad_weapons_step(&s, 1, 1832 * MS, 0) == -1);
        /* rolling from Up to Right is neither */
        assert(dpad_weapons_step(&s, 1, 1900 * MS, 8) == -1 && dpad_weapons_step(&s, 1, 1916 * MS, 2) == -1);
        assert(dpad_weapons_step(&s, 1, 2900 * MS, 2) == -1 && dpad_weapons_step(&s, 1, 2916 * MS, 0) == -1);
    }
    int p[4];
    char t[64];
    dpad_pairs_parse("13/13 - 7/6 -", p);
    assert(p[0] == (13 | 13 << 8) && p[1] == -1 && p[2] == (7 | 6 << 8) && p[3] == -1);
    dpad_pairs_format(p, t, sizeof t);
    assert(!strcmp(t, "13/13 - 7/6 -"));
    dpad_pairs_parse("", p);
    assert(p[0] == -1 && p[1] == -1 && p[2] == -1 && p[3] == -1);
    dpad_pairs_parse("99/1  6/6 -1/3 15/15x", p);                                     /* no such weapon; a leg-only one in the hands; junk */
    assert(p[0] == -1 && p[1] == -1 && p[2] == -1 && p[3] == -1);
    dpad_pairs_parse("oops 1/1", p);
    assert(p[0] == -1 && p[1] == (1 | 1 << 8));
    for (int i = 0; i < 4; i++) p[i] = 15 | 15 << 8;
    dpad_pairs_format(p, t, sizeof t);
    assert(!strcmp(t, "15/15 15/15 15/15 15/15"));
    dpad_pairs_parse("0/0 0/6 6/0 0/2", p);                                              /* the guns she starts with */
    assert(p[0] == 0 && p[1] == 6 << 8 && p[2] == -1 && p[3] == -1);
    puts("dpad_weapons_test: ok");
    return 0;
}
