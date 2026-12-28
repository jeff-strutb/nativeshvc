/*
 * curve.c: the curves a sample is read by (curve.h).
 *
 * The DSP reads a sample by a bell over four values, once a frame. The bell is the tone the samples were made for, and
 * is kept. But it does not end where the sample's own sound ends (half a cycle a value): some of what lies above, the
 * sample's mirror image, comes through. And what a fast voice holds above half the DSP's rate, once a frame cannot
 * say: it folds back down as another tone.
 *
 * So each curve here is that bell, sharply ended: at the end of the sample's own sound, or at half the DSP's rate where
 * that is higher, since what a slow voice gives up to there is part of how the console sounds. Read by it as often as
 * one likes, a voice has all the console gives it and all its sample has, and nothing folded or mirrored.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "curve.h"

#define PHASES 512
#define ENDS 13                 /* the curves: ended at 0.5 cycles a value, and on by 0.0625 to 1.25; past it the bell gives next to nothing */
#define END_STEP 0.0625
#define FINE 256                /* the DSP's table: so many places between two values */
#define SKIP 8                  /* of which every eighth is enough to join two smooth curves */

static float soft[ENDS][PHASES + 1][CURVE_TAPS], flat[PHASES + 1][CURVE_TAPS];

static double bessel_i0(double x)
{
    double s = 1, t = 1;
    int k;
    for (k = 1; k < 30; k++) {
        t *= (x / (2 * k)) * (x / (2 * k));
        s += t;
    }
    return s;
}

/* a low pass that ends at `end` cycles a value, at x values from its middle; `reach` is where its window ends */
static double low_pass(double x, double end, double reach)
{
    const double beta = 5.0;
    double u = x / reach;
    if (fabs(u) >= 1)
        return 0;
    return (fabs(x) < 1e-9 ? 2 * end : sin(2 * M_PI * end * x) / (M_PI * x)) * bessel_i0(beta * sqrt(1 - u * u)) / bessel_i0(beta);
}

static void even_out(float *w)
{
    double sum = 0;
    int k;
    for (k = 0; k < CURVE_TAPS; k++)
        sum += w[k];
    for (k = 0; k < CURVE_TAPS; k++)
        w[k] = (float)(w[k] / sum);
}

void curve_make(const int16_t gauss[512])
{
    enum { REACH = 14, PASS = REACH * FINE };   /* with the bell's two values at each end: the 32 */
    double *pass = (double *)malloc((2 * PASS + 1) * sizeof *pass);
    int e, p, k, u;
    if (!pass)
        exit(70);
    for (e = 0; e < ENDS; e++) {
        for (u = -PASS; u <= PASS; u++)
            pass[u + PASS] = low_pass((double)u / FINE, 0.5 + e * END_STEP, REACH);
        for (p = 0; p <= PHASES; p++) {
            for (k = 0; k < CURVE_TAPS; k++) {
                /* the place less the value's, in FINE's steps: between two of them where p is odd */
                int at2 = p - (k - CURVE_BEFORE) * 2 * FINE;
                int at = at2 >> 1;
                double part = (at2 & 1) * 0.5, sum = 0;
                for (u = -2 * FINE + SKIP; u < 2 * FINE; u += SKIP) {
                    int i = at - u + PASS;
                    if (i >= 0 && i < 2 * PASS)
                        sum += gauss[511 - (u < 0 ? -u : u)] * (pass[i] + (pass[i + 1] - pass[i]) * part);
                }
                soft[e][p][k] = (float)sum;
            }
            even_out(soft[e][p]);
        }
    }
    for (p = 0; p <= PHASES; p++) {
        for (k = 0; k < CURVE_TAPS; k++)
            flat[p][k] = (float)low_pass((double)p / PHASES - (k - CURVE_BEFORE), 0.5, 16);
        even_out(flat[p]);
    }
    free(pass);
}

const float *curve_soft(float rate, float between)
{
    int e = 0;
    if (rate < 1) {
        /* the first that ends no lower than half the DSP's rate */
        float end = rate > 0.4f ? 0.5f / rate : 1.25f;
        e = (int)ceilf((end - 0.5f) / (float)END_STEP - 0.001f);
        e = e < 0 ? 0 : e >= ENDS ? ENDS - 1 : e;
    }
    return soft[e][(int)(between * PHASES + 0.5f)];
}

const float *curve_flat(float between) { return flat[(int)(between * PHASES + 0.5f)]; }
