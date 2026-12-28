/*
 * pad_hid.c: the DualShock 4 and the DualSense, over USB or Bluetooth, read from their HID device.
 *
 * Windows.Gaming.Input (pad_wgi.c) has them too, but as numbered buttons and axes whose order is Windows'
 * to choose, and on some systems not at all. The controllers' own reports are the same everywhere
 * (common/pad_sony.c). Nothing is ever written to them. One that another program holds for itself cannot be
 * opened, and is left to Windows.Gaming.Input.
 *
 * Each open controller has one read under way. pad_hid_read takes all reports that have come since and goes
 * by the last; Windows keeps 32 of them, more than come between two looks. As with Windows.Gaming.Input, a
 * controller is at rest while another program's window has the focus.
 */
#include <windows.h>
#include <hidsdi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pad_hid.h"
#include "pad_map.h"
#include "pad_sony.h"

enum { REPORT_MOST = 1024, READS_A_LOOK = 64, PATH_ROOM = 512 };

static struct device {
    HANDLE     file;                    /* NULL: none here */
    OVERLAPPED wait;
    char       path[PATH_ROOM];
    unsigned   product;
    DWORD      size;                    /* the device's longest input report */
    int        by_usb;
    host_pad   last;
    uint8_t    report[REPORT_MOST];
} devices[PAD_HID_MOST];

/* the paths that could not be opened, by their hash: said once each */
static uint64_t refused[16];
static unsigned nrefused;

static void device_close(struct device *d)
{
    DWORD n;
    /* the read under way writes into d, so it has to be over before d is another's */
    if (CancelIoEx(d->file, &d->wait) || GetLastError() != ERROR_NOT_FOUND)
        GetOverlappedResult(d->file, &d->wait, &n, TRUE);
    CloseHandle(d->file);
    CloseHandle(d->wait.hEvent);
    memset(d, 0, sizeof *d);
}

/* the next read under way; 0 when the device has gone */
static int read_on(struct device *d)
{
    HANDLE event = d->wait.hEvent;
    memset(&d->wait, 0, sizeof d->wait);
    d->wait.hEvent = event;
    return ReadFile(d->file, d->report, d->size, NULL, &d->wait) || GetLastError() == ERROR_IO_PENDING;
}

static int device_open(struct device *d, const char *path, unsigned product)
{
    PHIDP_PREPARSED_DATA about = NULL;
    HIDP_CAPS caps;
    int known;
    memset(d, 0, sizeof *d);
    d->file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (d->file == INVALID_HANDLE_VALUE) {
        d->file = NULL;
        return 0;
    }
    memset(&caps, 0, sizeof caps);
    known = HidD_GetPreparsedData(d->file, &about) && HidP_GetCaps(about, &caps) == HIDP_STATUS_SUCCESS;
    if (about)
        HidD_FreePreparsedData(about);
    d->wait.hEvent = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!known || !caps.InputReportByteLength || caps.InputReportByteLength > REPORT_MOST || !d->wait.hEvent) {
        DWORD why = GetLastError();
        if (d->wait.hEvent)
            CloseHandle(d->wait.hEvent);
        CloseHandle(d->file);
        memset(d, 0, sizeof *d);
        SetLastError(why);
        return 0;
    }
    snprintf(d->path, sizeof d->path, "%s", path);
    d->product = product;
    d->size = caps.InputReportByteLength;
    d->by_usb = d->size == 64;          /* over Bluetooth the longest report is longer, for both */
    snprintf(d->last.name, sizeof d->last.name, "%s", pad_sony_name(SONY_VENDOR, product));
    d->last.style = HOST_PAD_PLAYSTATION;
    d->last.id = pad_hash(path);
    if (!read_on(d)) {
        DWORD why = GetLastError();
        CloseHandle(d->wait.hEvent);
        CloseHandle(d->file);
        memset(d, 0, sizeof *d);
        SetLastError(why);
        return 0;
    }
    return 1;
}

static void say_refused(const char *path, unsigned product, DWORD why)
{
    uint64_t h = pad_hash(path);
    unsigned i;
    for (i = 0; i < nrefused; i++)
        if (refused[i] == h)
            return;
    if (nrefused < sizeof refused / sizeof *refused)
        refused[nrefused++] = h;
    else
        return;
    fprintf(stderr, "pad: %s (054c:%04x) could not be opened (error %lu): left to Windows.Gaming.Input\n",
            pad_sony_name(SONY_VENDOR, product), product, (unsigned long)why);
}

void pad_hid_look(void)
{
    static RAWINPUTDEVICELIST list[256];
    UINT n = sizeof list / sizeof *list, i;
    int k;
    n = GetRawInputDeviceList(list, &n, sizeof *list);
    if (n == (UINT)-1)
        return;
    for (i = 0; i < n; i++) {
        RID_DEVICE_INFO about;
        char path[PATH_ROOM];
        UINT len = sizeof about;
        int have = 0, spare = -1;
        if (list[i].dwType != RIM_TYPEHID)
            continue;
        memset(&about, 0, sizeof about);
        about.cbSize = sizeof about;
        if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICEINFO, &about, &len) == (UINT)-1)
            continue;
        /* the gamepad itself (generic desktop, gamepad), not another part of the same device */
        if (about.hid.usUsagePage != 1 || about.hid.usUsage != 5 || !pad_sony_name(about.hid.dwVendorId, about.hid.dwProductId))
            continue;
        len = sizeof path;
        if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, path, &len) == (UINT)-1)
            continue;
        path[sizeof path - 1] = 0;
        for (k = 0; k < PAD_HID_MOST; k++) {
            if (devices[k].file && !strcmp(devices[k].path, path))
                have = 1;
            else if (!devices[k].file && spare < 0)
                spare = k;
        }
        if (have || spare < 0)
            continue;
        if (device_open(&devices[spare], path, about.hid.dwProductId))
            fprintf(stderr, "pad: %s (054c:%04x), read directly, by %s\n", devices[spare].last.name, devices[spare].product,
                    devices[spare].by_usb ? "USB" : "Bluetooth");
        else
            say_refused(path, about.hid.dwProductId, GetLastError());
    }
}

const char *pad_hid_path(int n) { return n >= 0 && n < PAD_HID_MOST && devices[n].file ? devices[n].path : NULL; }

int pad_hid_has(unsigned vendor, unsigned product)
{
    int k;
    for (k = 0; vendor == SONY_VENDOR && k < PAD_HID_MOST; k++)
        if (devices[k].file && devices[k].product == product)
            return 1;
    return 0;
}

int pad_hid_read(int n, host_pad *o)
{
    struct device *d;
    int i;
    if (!pad_hid_path(n))
        return 0;
    d = &devices[n];
    for (i = 0; i < READS_A_LOOK; i++) {
        DWORD got = 0;
        if (!GetOverlappedResult(d->file, &d->wait, &got, FALSE)) {
            if (GetLastError() == ERROR_IO_INCOMPLETE)
                break;
            fprintf(stderr, "pad: %s has gone (error %lu)\n", d->last.name, (unsigned long)GetLastError());
            device_close(d);
            return 0;
        }
        pad_sony_report(d->product, d->by_usb, d->report, got, &d->last);
        if (!read_on(d)) {
            fprintf(stderr, "pad: %s has gone (error %lu)\n", d->last.name, (unsigned long)GetLastError());
            device_close(d);
            return 0;
        }
    }
    *o = d->last;
    if (GetForegroundWindow() != (HWND)host_window_handle()) {
        o->x = o->y = o->rx = o->ry = o->lt = o->rt = 0;
        o->buttons = 0;
    }
    return 1;
}
