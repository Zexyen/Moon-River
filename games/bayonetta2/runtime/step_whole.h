/* Whole clock steps for real-time cutscenes at 60 fps (issue #112).
 *
 * With cutscene_fps = 60 the game's clock (0x7100dd1d60) follows real time, so a step is 0.83 or 1.49 now and then. The
 * cutscene player keeps one time per shot (0x7100e322e8) and the cutscene's events keep another; on the console both only
 * ever see the fixed step 2.0. With fractions they came apart by a frame: in the clock-frame cutscenes (Chapter VIII
 * opening) the picture inside the frame was frozen one frame after the cut to the next shot instead of before it, and
 * that shot's first frame, drawn for the next panel and so turned 90 degrees, stood there until the frame swung away.
 *
 * So the step the game sees is 1 or 2, and what real time is owed is carried (*acc, in steps): over a cutscene the sum
 * is real time within two steps, which keeps picture and sound together (issue #61).
 * shortcut: a clock that runs fast for long is not followed (the debt stops at one step: there is no step 0 to pay it
 * with); the frame limiter keeps 60, so that is jitter only. Upgrade if a step of 0 proves safe. */
#ifndef STEP_WHOLE_H
#define STEP_WHOLE_H
static inline float step_whole(float *acc, float step) {
    if (!(step > 0.0f)) return step;               /* a stopped clock (or NaN) stays as it is */
    float t = *acc + step, out = t >= 2.0f ? 2.0f : 1.0f;
    *acc = t - out < -1.0f ? -1.0f : t - out;
    return out;
}
#endif
