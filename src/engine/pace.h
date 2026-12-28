/* pace.h: which updates a picture shows, on a display that refreshes at the game's own rate.
 *
 * By the clock alone an update runs when its time has come, whenever the display asks for a picture. When a picture is late
 * (another program has the GPU), the next two are asked for close together: the first is then two updates on, the second none,
 * and the game is seen to jump though the display missed nothing. So here each picture is one update on from the one before,
 * and the clock only keeps that within bounds.
 *
 * lag: how far the clock is past the next update's time, in updates: 0 when it is just due. Pure arithmetic: tests/scenes/pace.c. */
#ifndef ENGINE_PACE_H
#define ENGINE_PACE_H

#define PACE_BEHIND 2.5         /* the clock this far past: an update runs, a picture asked for or not */
#define PACE_AHEAD (-1.5)       /* no picture has its update sooner than this before its time */
#define PACE_REST (-0.5)        /* the lag just after a picture's update that the clock is slid towards */
#define PACE_SLIDE 0.01         /* by this part of the way a picture: 1 in 100 at the most for each update of lag */

/* whether the display's rate is the game's own, near enough that a picture an update holds */
static inline int pace_same(double display_hz, double update_hz)
{
    return display_hz > update_hz * 0.99 && display_hz < update_hz * 1.01;
}

/* whether an update runs now: `asked`, a picture is asked for; `stepped`, one has run since the last picture */
static inline int pace_due(double lag, int asked, int stepped)
{
    return lag > PACE_BEHIND || (asked && !stepped && lag > PACE_AHEAD);
}

/* how far the clock is moved after a picture, in updates: time the display lost is let go little by little, never jumped over */
static inline double pace_slide(double lag)
{
    double by = (lag - PACE_REST) * PACE_SLIDE;
    return by > 0.02 ? 0.02 : by < -0.02 ? -0.02 : by;
}

#endif
