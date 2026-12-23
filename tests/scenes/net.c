/* net.c: the local network (6.31) on one machine: a game's own packets come back to it whole, with where they came from; too large ones
 * and a step ahead send nothing. Exits 1 with what is wrong. Run: net --headless --updates 120 [--net-lag 50,20] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nshvc/nshvc.h"

enum { PORT = 47115, LOOP = 0x7F000001, PACKETS = 40 };
static int sent, came, seen[PACKETS];
static uint32_t updates;

static void fail(const char *what)
{
    fprintf(stderr, "net: %s\n", what);
    exit(1);
}

static void start(void)
{
    uint32_t ip, mask;
    if (!nshvc_net_open(PORT))
        fail("the port does not open");
    for (uint32_t i = 0; nshvc_net_network(i, &ip, &mask); i++)
        if (!ip || !mask || ip == LOOP)
            fail("a network without an address");
    if (nshvc_net_network(1000, &ip, &mask))
        fail("a thousand networks");
}

static void update(const nshvc_input *input)
{
    static uint8_t data[NSHVC_NET_PACKET + 1];
    nshvc_net_address from, to = { LOOP, PORT };
    uint32_t n;
    (void)input;
    if (sent < PACKETS) {
        n = sent == 0 ? 1 : (uint32_t)(sent * NSHVC_NET_PACKET / (PACKETS - 1));
        memset(data, sent + 1, n);
        if (!nshvc_net_send(to, data, n))
            fail("a packet does not leave");
        sent++;
    }
    while ((n = nshvc_net_receive(&from, data, NSHVC_NET_PACKET)) != 0) {
        int which = data[0] - 1;
        if (from.ip != LOOP || from.port != PORT)
            fail("a packet comes from somewhere else");
        if (which < 0 || which >= PACKETS || seen[which]++)
            fail("a packet that was not sent, or twice");
        if (n != (which == 0 ? 1u : (uint32_t)(which * NSHVC_NET_PACKET / (PACKETS - 1))))
            fail("a packet of another size");
        for (uint32_t i = 0; i < n; i++)
            if (data[i] != which + 1)
                fail("a packet with something else in it");
        came++;
    }
    if (++updates == 100) {
        if (came != PACKETS)
            fail("packets are missing");
        if (nshvc_net_send(to, data, NSHVC_NET_PACKET + 1))
            fail("a packet that is too large leaves");
        nshvc_net_close();
        if (nshvc_net_send(to, data, 1) || nshvc_net_receive(&from, data, NSHVC_NET_PACKET))
            fail("a closed socket still works");
        printf("net: %d packets went and came\n", came);
    }
}

static void draw(float between) { (void)between; }

int main(int argc, char **argv)
{
    static const nshvc_game game = { .id = "net-check", .update_hz = 60, .init = start, .update = update, .draw = draw };
    return nshvc_run(&game, argc, argv);
}
