/* pad_sony: see pad_sony.h */
#include "pad_sony.h"

enum { DUALSHOCK_4 = 0x05C4, DUALSHOCK_4_SLIM = 0x09CC, DUALSHOCK_4_ADAPTER = 0x0BA0, DUALSENSE = 0x0CE6, DUALSENSE_EDGE = 0x0DF2 };

const char *pad_sony_name(unsigned vendor, unsigned product)
{
    if (vendor != SONY_VENDOR)
        return NULL;
    switch (product) {
    case DUALSHOCK_4: case DUALSHOCK_4_SLIM: case DUALSHOCK_4_ADAPTER: return "DualShock 4";
    case DUALSENSE: return "DualSense";
    case DUALSENSE_EDGE: return "DualSense Edge";
    }
    return NULL;
}

/* a stick's byte, 128 at rest, as -1..1 */
static float stick(uint8_t v)
{
    float f = ((float)v - 128.0f) / 127.0f;
    return f < -1.0f ? -1.0f : f;
}

/* sticks: four bytes; buttons: three, the first with the d-pad in its low half (0 up, then clockwise by eighths,
   8 and more nothing); triggers: two */
static void read_state(const uint8_t *sticks, const uint8_t *buttons, const uint8_t *triggers, host_pad *o)
{
    static const uint8_t ways[8] = { 1, 3, 2, 6, 4, 12, 8, 9 };    /* 1 up, 2 right, 4 down, 8 left */
    /* square, cross, circle, triangle; L1, R1, L2, R2, Create or Share, Options, L3, R3: by host_pad's bits. L2 and
       R2 go by how far they are pressed, as every other controller's */
    static const int8_t face[4] = { 2, 0, 1, 3 }, others[8] = { 4, 5, -1, -1, 6, 7, 8, 9 };
    unsigned b = 0, way = buttons[0] & 15;
    int i;
    for (i = 0; i < 4; i++)
        if (buttons[0] >> (4 + i) & 1)
            b |= 1u << face[i];
    for (i = 0; i < 8; i++)
        if (others[i] >= 0 && (buttons[1] >> i & 1))
            b |= 1u << others[i];
    if (way < 8)
        b |= (unsigned)ways[way] << 12;
    o->x = stick(sticks[0]);
    o->y = stick(sticks[1]);
    o->rx = stick(sticks[2]);
    o->ry = stick(sticks[3]);
    o->lt = (float)triggers[0] / 255.0f;
    o->rt = (float)triggers[1] / 255.0f;
    if (o->lt > 0.5f)
        b |= 1u << 10;
    if (o->rt > 0.5f)
        b |= 1u << 11;
    o->buttons = b;
}

int pad_sony_report(unsigned product, int by_usb, const uint8_t *r, size_t n, host_pad *o)
{
    int dualsense = product == DUALSENSE || product == DUALSENSE_EDGE;
    if (n < 1)
        return 0;
    if (r[0] == 0x01 && dualsense && by_usb && n >= 11) {
        read_state(r + 1, r + 8, r + 5, o);     /* sticks, triggers, a count, buttons */
        return 1;
    }
    if (r[0] == 0x01 && n >= 10 && !(dualsense && by_usb)) {
        read_state(r + 1, r + 5, r + 8, o);     /* the DualShock 4's, and either's short one: buttons before triggers */
        return 1;
    }
    if (r[0] == 0x31 && dualsense && n >= 12) {
        read_state(r + 2, r + 9, r + 6, o);     /* the DualSense's whole state over Bluetooth, behind one byte more */
        return 1;
    }
    if (r[0] == 0x11 && !dualsense && n >= 12) {
        read_state(r + 3, r + 7, r + 10, o);    /* the DualShock 4's, behind two */
        return 1;
    }
    return 0;
}
