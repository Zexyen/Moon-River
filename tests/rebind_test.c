/* Unit test for the prompts' side of button rebinding (games/bayonetta2/runtime/rebind.h).
 *   clang -O2 -Wall -Wextra -I games/bayonetta2/runtime tests/rebind_test.c -o /tmp/rebind_test && /tmp/rebind_test */
#undef NDEBUG
#include <assert.h>
#include <stdio.h>
#include "rebind.h"

int main(void) {
    uint8_t r[16];
    for (int b = 0; b < 16; b++) {
        r[b] = (uint8_t)b;
        assert(rb_btn_id_to_pro(rb_pro_to_btn_id[b]) == b);
    }
    for (uint32_t id = 0; id < 32; id++) assert(rb_btn_id(r, id) == id);

    /* Punch (X) and L change places, so do Dodge (ZR) and Jump (B), and Item Left and Y */
    r[RB_X] = RB_L; r[RB_L] = RB_X; r[RB_ZR] = RB_B; r[RB_B] = RB_ZR; r[RB_LEFT] = RB_Y; r[RB_Y] = RB_LEFT;
    r[RB_PLUS] = RB_NONE;                                  /* and nothing pauses */
    assert(rb_btn_id(r, 0) == 0 && rb_btn_id(r, 1) == 1);  /* the menus' Confirm and Cancel */
    assert(rb_btn_id(r, 10) == 10 && rb_btn_id(r, 17) == 17 && rb_btn_id(r, 19) == 19);      /* the stick and the whole d-pad */
    assert(rb_btn_id(r, 7) == 2 && rb_btn_id(r, 2) == 7 && rb_btn_id(r, 5) == 8 && rb_btn_id(r, 8) == 5);
    assert(rb_btn_id(r, 21) == 21);

    /* the pad word: chords, the d-pad's second bits; the sticks and the touch bit stay */
    const uint32_t rest = 0x10a50000u;
    assert(rb_to_pad(r, rest | rb_game_bit[RB_X] | rb_game_bit[RB_ZR]) == (rest | rb_game_bit[RB_L] | rb_game_bit[RB_B]));
    assert(rb_to_pad(r, rb_game_bit[RB_Y]) == (rb_game_bit[RB_LEFT] | rb_dpad_hi[RB_LEFT]));
    assert(rb_to_pad(r, rb_dpad_hi[RB_LEFT]) == rb_game_bit[RB_Y]);
    assert(rb_to_pad(r, rb_game_bit[RB_PLUS]) == 0);
    printf("rebind_test: all checks passed\n");
    return 0;
}
