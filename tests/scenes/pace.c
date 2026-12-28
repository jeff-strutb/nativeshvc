/* pace.c: the updates each picture shows (src/engine/pace.h), on made-up displays: no window, no renderer.
 *
 *   pace
 *
 * A display that refreshes at `hz` and keeps a queue of pictures; each picture is asked for as one before leaves the queue, and
 * some are late. Checked: the updates between one picture and the next, and that the clock is kept to. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "../../src/engine/pace.h"

static int failed;

/* pictures asked for at refreshes but where late: then the ones after come at once until they have caught up. Returns the
   pictures not one update on from the last; *drift the game's time less the clock's, in updates */
static int run(const char *name, double hz, int every, double late, int slides, int by_clock, double *drift)
{
    double base = 0, busy = 0, worst = 0;
    int n = 0, k, odd = 0, before = 0, stepped = 0;
    srand(1);
    for (k = 1; k < 36000; k++) {
        double t = k / hz * 60.0 + (rand() % 1000) / 1000.0 * 0.05, lag;      /* in updates; a little jitter */
        if (every && k % every == 0)
            busy = t + late;
        if (t < busy - 2)
            continue;                   /* the queue ran dry: the refresh is lost */
        if (t < busy)
            t = busy;
        if (by_clock) {
            while (t >= n)
                n++;
        } else {
            for (;;) {
                lag = t - (base + n);
                if (!pace_due(lag, 1, stepped))
                    break;
                n++;
                stepped = 1;
            }
            stepped = 0;
            lag = t - (base + n);
            if (slides)
                base += pace_slide(lag);
            if (fabs(lag) > worst)
                worst = fabs(lag);
        }
        if (k > 1 && n - before != 1)
            odd++;
        before = n;
    }
    *drift = k / hz * 60.0 - n;
    printf("%-34s %5d of %d pictures not one update on, %.1f updates from the clock at the end, at most %.1f\n", name, odd, k, *drift, worst);
    return odd;
}

static void check(int ok, const char *what)
{
    if (!ok) {
        printf("FAIL %s\n", what);
        failed = 1;
    }
}

int main(void)
{
    double d;
    int old = run("by the clock, late now and then", 60.0, 20, 1.3, 0, 1, &d);
    check(old > 1000, "by the clock alone the late ones show");
    check(run("late now and then", 60.0, 20, 1.3, 1, 0, &d) == 0, "one update a picture");
    check(fabs(d) < 3, "the clock kept to");
    check(run("late, the clock not moved", 60.0, 20, 1.3, 0, 0, &d) == 0, "one update a picture, the clock not moved");
    check(fabs(d) < 3, "the clock kept to, not moved");
    check(run("59.94 Hz", 59.94, 0, 0, 1, 0, &d) == 0, "one update a picture at 59.94 Hz");
    check(run("59.94 Hz, the clock not moved", 59.94, 0, 0, 0, 0, &d) <= 37, "one more in 17 s, no more");
    check(fabs(d) < 3.5, "the clock kept to at 59.94 Hz");
    check(run("60.06 Hz, the clock not moved", 60.06, 0, 0, 0, 0, &d) <= 37, "one fewer in 17 s, no more");
    check(fabs(d) < 3.5, "the clock kept to at 60.06 Hz");
    check(run("long stalls", 60.0, 600, 12, 1, 0, &d) <= 2 * 60, "a long stall is caught up with once");
    check(pace_same(59.94, 60) && pace_same(60, 60) && !pace_same(120, 60) && !pace_same(50, 60) && !pace_same(0, 60), "the rates it is for");
    printf("pace: %s\n", failed ? "FAILED" : "ok");
    return failed;
}
