// Game speed while the frame rate changes (runtime/gameplay_clock.h): over any mix of rates between 20 and 60 FPS the
// game must have made 60 steps per second of real time, never more than 3 in one frame, and after a load (100 ms and
// more) it must not hurry to catch up. Made-up times; no game files.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "../runtime/gameplay_clock.h"

static int checks, failures;
static void check(bool ok, const char *what, double a, double b) {
    checks++;
    if (!ok) failures++;
    printf("%s %s (%.3f, %.3f)\n", ok ? "PASS" : "FAIL", what, a, b);
}

// frames of ms(i) milliseconds for `seconds`: the largest difference between the steps made and 60 per second
static double drift(double (*ms)(int), double seconds, unsigned *most) {
    GameplayClock c = {0};
    uint64_t now = 1000000000ull;
    gameplay_clock_steps(&c, now, true);  // (the first call only starts the clock)
    double t = 0, steps = 0, worst = 0;
    *most = 0;
    for (int i = 0; t < seconds; i++) {
        double d = ms(i);
        t += d / 1000, now += (uint64_t)(d * 1e6);
        unsigned n = gameplay_clock_steps(&c, now, true);
        steps += n;
        if (n > *most) *most = n;
        double off = fabs(steps - t * 60);
        if (off > worst) worst = off;
    }
    return worst;
}
static double at60(int i) { (void)i; return 1000.0 / 60; }
static double at40(int i) { (void)i; return 25; }
static double at33(int i) { (void)i; return 30; }
static double at20(int i) { (void)i; return 50; }
static double falling(int i) { return 1000.0 / (60 - (i / 30) % 31); }      // 60 -> 30 FPS, a frame a second less each 30
static double jumping(int i) { return i / 45 % 2 ? 1000.0 / 60 : 33.3333; }  // 30 and 60 by turns
static double single(int i) { return i % 120 == 60 ? 48 : 1000.0 / 60; }     // 60 with one long frame every two seconds
static double noise(int i) { (void)i; return 16.7 + rand() % 2900 / 100.0; }

int main(void) {
    struct { const char *name; double (*ms)(int); } runs[] = {
        {"60 FPS", at60}, {"40 FPS", at40}, {"33 FPS", at33}, {"20 FPS", at20}, {"60 falling to 30 FPS", falling},
        {"30 and 60 FPS by turns", jumping}, {"60 FPS with single long frames", single}, {"any length from 17 to 46 ms", noise}};
    for (unsigned i = 0; i < sizeof runs / sizeof *runs; i++) {
        unsigned most;
        double off = drift(runs[i].ms, 120, &most);
        check(off <= 2.0 && most <= 3, runs[i].name, off, most);
    }
    GameplayClock c = {0};
    uint64_t now = 1000000000ull;
    gameplay_clock_steps(&c, now, true);
    unsigned n = gameplay_clock_steps(&c, now += 700000000ull, true), after = 0;
    for (int i = 0; i < 60; i++) after += gameplay_clock_steps(&c, now += 16666667ull, true);
    check(n == 1 && after <= 61, "a load of 0.7 s isn't caught up", n, after);
    n = 0;
    for (int i = 0; i < 60; i++) n += gameplay_clock_steps(&c, now += 25000000ull, false);
    check(n == 60, "one step a frame where it isn't active (menus, loading)", n, 60);
    printf("%d checks, %d failed\n", checks, failures);
    return failures != 0;
}
