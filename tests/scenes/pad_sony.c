/* pad_sony.c: the reports of Sony's controllers (src/host/common/pad_sony.c) against states worked out by hand:
   each kind of report, each button alone, the d-pad's eight ways, sticks and triggers, and what is no state */
#include <stdio.h>
#include <string.h>

#include "pad_sony.h"

static int bad;

static void is(const char *what, double got, double want)
{
    double d = got - want;
    if (d < -0.001 || d > 0.001) {
        printf("FAIL %s: %g, not %g\n", what, got, want);
        bad++;
    }
}

/* the kinds of report: where the sticks, the buttons and the triggers are in each */
static const struct kind { const char *name; unsigned product; int usb; int number, size, sticks, buttons, triggers; } kinds[] = {
    { "DualSense, USB", 0x0CE6, 1, 0x01, 64, 1, 8, 5 },
    { "DualSense, Bluetooth, short", 0x0CE6, 0, 0x01, 78, 1, 5, 8 },
    { "DualSense, Bluetooth", 0x0CE6, 0, 0x31, 78, 2, 9, 6 },
    { "DualSense Edge, USB", 0x0DF2, 1, 0x01, 64, 1, 8, 5 },
    { "DualShock 4, USB", 0x09CC, 1, 0x01, 64, 1, 5, 8 },
    { "DualShock 4, Bluetooth, short", 0x05C4, 0, 0x01, 547, 1, 5, 8 },
    { "DualShock 4, Bluetooth", 0x05C4, 0, 0x11, 547, 3, 7, 10 },
};

static void rest(const struct kind *k, uint8_t *r)
{
    memset(r, 0, 547);
    r[0] = (uint8_t)k->number;
    memset(r + k->sticks, 128, 4);
    r[k->buttons] = 8;                  /* the d-pad let go */
}

int main(void)
{
    /* square, cross, circle, triangle, then the second byte's */
    static const unsigned face[4] = { 1u << 2, 1u << 0, 1u << 1, 1u << 3 };
    static const unsigned others[8] = { 1u << 4, 1u << 5, 0, 0, 1u << 6, 1u << 7, 1u << 8, 1u << 9 };
    static const unsigned ways[8] = { 1, 3, 2, 6, 4, 12, 8, 9 };
    uint8_t r[547];
    host_pad o;
    size_t n;
    int i;
    for (n = 0; n < sizeof kinds / sizeof *kinds; n++) {
        const struct kind *k = &kinds[n];
#define READ() (memset(&o, 0x55, sizeof o), is(k->name, pad_sony_report(k->product, k->usb, r, (size_t)k->size, &o), 1))
        rest(k, r);
        READ();
        is(k->name, o.buttons, 0);
        is(k->name, o.x, 0); is(k->name, o.y, 0); is(k->name, o.rx, 0); is(k->name, o.ry, 0);
        is(k->name, o.lt, 0); is(k->name, o.rt, 0);
        for (i = 0; i < 4; i++) {
            rest(k, r);
            r[k->buttons] |= (uint8_t)(0x10 << i);
            READ();
            is(k->name, o.buttons, face[i]);
        }
        for (i = 0; i < 8; i++) {
            rest(k, r);
            r[k->buttons + 1] = (uint8_t)(1 << i);
            READ();
            is(k->name, o.buttons, others[i]);
        }
        for (i = 0; i < 8; i++) {
            rest(k, r);
            r[k->buttons] = (uint8_t)i;
            READ();
            is(k->name, o.buttons, ways[i] << 12);
        }
        rest(k, r);
        r[k->sticks] = 0; r[k->sticks + 1] = 255; r[k->sticks + 2] = 255; r[k->sticks + 3] = 0;
        r[k->triggers] = 255; r[k->triggers + 1] = 100;
        r[k->buttons + 2] = 0xFF;       /* the PS button, the touch pad and a count: no button here */
        READ();
        is(k->name, o.x, -1); is(k->name, o.y, 1); is(k->name, o.rx, 1); is(k->name, o.ry, -1);
        is(k->name, o.lt, 1); is(k->name, o.rt, 100 / 255.0);
        is(k->name, o.buttons, 1u << 10);
        /* another report, or one cut short, changes nothing */
        memset(&o, 0, sizeof o);
        o.buttons = 7;
        is("cut short", pad_sony_report(k->product, k->usb, r, 5, &o), 0);
        r[0] = 0x05;
        is("another report", pad_sony_report(k->product, k->usb, r, (size_t)k->size, &o), 0);
        is("another report", o.buttons, 7);
    }
    is("known", pad_sony_name(0x054C, 0x0CE6) != NULL, 1);
    is("another maker's", pad_sony_name(0x045E, 0x0CE6) != NULL, 0);
    is("another of Sony's", pad_sony_name(0x054C, 0x0268) != NULL, 0);
    printf(bad ? "%d wrong\n" : "all as worked out\n", bad);
    return bad != 0;
}
