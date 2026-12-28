/* pad_sony: what Sony's controllers send, read into the engine's positional buttons. The reports are the
 * controllers' own and the same on every system; the Windows host reads them from the HID device itself
 * (pad_hid.c), and tests/scenes/pad_sony.c checks this without one. */
#ifndef NSHVC_PAD_SONY_H
#define NSHVC_PAD_SONY_H
#include <stddef.h>
#include <stdint.h>
#include "host.h"

enum { SONY_VENDOR = 0x054C };

/* the product's name when it is a controller read here (DualShock 4, DualSense, DualSense Edge), else NULL */
const char *pad_sony_name(unsigned vendor, unsigned product);

/* one input report of n bytes, its number first, as the device sent it: o's sticks, triggers and buttons.
   by_usb: over a cable, where a DualSense's report 1 is its whole state; over Bluetooth it is a short one of
   another order until a program asks the controller for more. 0, and o as it was, when the report is not one
   that has them */
int pad_sony_report(unsigned product, int by_usb, const uint8_t *r, size_t n, host_pad *o);
#endif
