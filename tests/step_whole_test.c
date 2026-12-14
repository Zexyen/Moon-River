/* games/bayonetta2/runtime/step_whole.h: the clock steps of a 60 fps cutscene are whole and add up to real time.
 *   clang -O2 -Wall -I games/bayonetta2/runtime tests/step_whole_test.c -o build/step_whole_test */
#include <stdio.h>
#include "step_whole.h"

int main(void) {
    /* a start as logged in Chapter VIII (2.0, 0.836, 1.0, 2.0, 0.106, 0.83), then 59.94 Hz frames with jitter */
    float acc = 0, in = 0, out = 0;
    static const float head[] = {2.0f, 0.836f, 1.0f, 2.0f, 0.106f, 0.83f};
    int ok = 1, twos = 0;
    for (int i = 0; i < 20000; i++) {
        float s = i < 6 ? head[i] : 1.001f + ((i * 7919) % 13 - 6) * 0.02f;
        if (i % 997 == 500) s = 1.488f;            /* a long frame */
        float o = step_whole(&acc, s);
        in += s; out += o; twos += o == 2.0f;
        ok = ok && (o == 1.0f || o == 2.0f) && in - out < 2.0f && in - out > -1.5f;
    }
    ok = ok && twos > 10 && twos < 100;            /* 0.1 % slow display + the long frames: a doubled step now and then */
    acc = 0;
    ok = ok && step_whole(&acc, 0.0f) == 0.0f && acc == 0.0f;      /* a stopped clock */
    for (int i = 0; i < 100; i++) ok = ok && step_whole(&acc, 0.5f) == 1.0f;      /* a fast clock: steps of 1, the debt stops at one step */
    ok = ok && acc == -1.0f;
    printf("step_whole: %s\n", ok ? "ok" : "FAILED");
    return !ok;
}
