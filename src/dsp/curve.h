/*
 * curve.h: how a sample is read between its values for the native sound (curve.c): 32 values round the place, each
 * with a weight.
 */
#ifndef PORT_CURVE_H
#define PORT_CURVE_H

#include <stdint.h>

#define CURVE_TAPS 32
#define CURVE_BEFORE 15         /* the first weight is the value's this many before the place */

/* once, with the DSP's own table */
void curve_make(const int16_t gauss[512]);
/* softened as the DSP softens it, for a voice that goes `rate` values on in a frame of the DSP's; between: 0 to 1 */
const float *curve_soft(float rate, float between);
/* as it is, with nothing taken off */
const float *curve_flat(float between);

/* the values from v[0] on, weighed */
static inline float curve_sum(const float *w, const float *v)
{
    float a[4] = { 0, 0, 0, 0 };
    int i, k;
    for (i = 0; i < CURVE_TAPS; i += 4)
        for (k = 0; k < 4; k++)
            a[k] += w[i + k] * v[i + k];
    return (a[0] + a[1]) + (a[2] + a[3]);
}

#endif
