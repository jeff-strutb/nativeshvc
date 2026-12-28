/* pad_hid: Sony's controllers on Windows, read from the HID device itself (pad_hid.c), for pad_wgi.c */
#ifndef NSHVC_PAD_HID_H
#define NSHVC_PAD_HID_H
#include "host.h"

enum { PAD_HID_MOST = 4 };

/* looks for controllers that have come (those gone are found as they are read). About once a second */
void pad_hid_look(void);
/* controller n (0 to PAD_HID_MOST - 1) is open: its device path, which stays its own while it is connected, else NULL */
const char *pad_hid_path(int n);
/* its state now: 1, or 0 when it has gone, and then it is closed */
int pad_hid_read(int n, host_pad *o);
/* whether a controller of this vendor and product is read here, so not to be read through another door too */
int pad_hid_has(unsigned vendor, unsigned product);
#endif
