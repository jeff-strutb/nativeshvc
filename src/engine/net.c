/* net.c: the local network (6.31; docs/api.md section 8.1), over the host's
 * sockets. One socket a game, on the game thread. What arrives can be held
 * back, or lost, to try a game on a worse network than there is (--net-lag). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "host.h"

enum { HELD = 1024, NETWORKS = 16 };
typedef struct {
    uint64_t when;              /* host ns it arrives at; 0: nothing here */
    nshvc_net_address from;
    uint32_t size;
    uint8_t data[NSHVC_NET_PACKET];
} Held;

static int sock = -1;
static uint16_t port_asked;
static host_net_if networks[NETWORKS];
static int nnetworks;
static int lag_ms, jitter_ms, loss;
static Held *held;
static uint32_t chance = 0x2545F491u;

void eng_net_start(const char *lag)
{
    if (!lag)
        return;
    sscanf(lag, "%d,%d,%d", &lag_ms, &jitter_ms, &loss);
    if ((lag_ms > 0 || jitter_ms > 0 || loss > 0) && !(held = (Held *)calloc(HELD, sizeof *held)))
        exit(70);
}

void eng_net_stop(void)
{
    if (sock >= 0)
        host_udp_close(sock);
    sock = -1;
    free(held);
    held = NULL;
}

/* a step ahead is taken back, and a packet cannot be */
static int may(const char *call) { return eng_on(call, ENG_GAME) && !eng_ahead; }

int eng_net_is_open(void) { return sock >= 0; }

int nshvc_net_open(uint16_t port)
{
    if (!may("nshvc_net_open"))
        return 0;
    nshvc_net_close();
    port_asked = port;
    sock = host_udp_open(port);
    return sock >= 0;
}

void nshvc_net_close(void)
{
    int i;
    if (!may("nshvc_net_close"))
        return;
    if (sock >= 0)
        host_udp_close(sock);
    sock = -1;
    for (i = 0; held && i < HELD; i++)
        held[i].when = 0;
}

int nshvc_net_send(nshvc_net_address to, const void *data, uint32_t size)
{
    static const char call[] = "nshvc_net_send";
    if (!may(call))
        return 0;
    if (!data || !size || size > NSHVC_NET_PACKET) {
        eng_report(call, "%u bytes: a packet has 1 to %d", size, NSHVC_NET_PACKET);
        return 0;
    }
    return sock >= 0 && host_udp_send(sock, to.ip, to.port, data, (int)size);
}

/* the next packet as the system has it */
static uint32_t take(nshvc_net_address *from, void *data)
{
    int n;
    if (sock < 0)
        return 0;
    n = host_udp_receive(sock, &from->ip, &from->port, data, NSHVC_NET_PACKET);
    if (n < 0) {
        host_udp_close(sock);
        sock = host_udp_open(port_asked);
    }
    return n > 0 ? (uint32_t)n : 0;
}

static uint32_t dice(uint32_t most)
{
    chance ^= chance << 13;
    chance ^= chance >> 17;
    chance ^= chance << 5;
    return chance % most;
}

static void hold_back(uint64_t now)
{
    nshvc_net_address from;
    uint8_t data[NSHVC_NET_PACKET];
    uint32_t n;
    int i;
    while ((n = take(&from, data)) != 0) {
        if (dice(100) < (uint32_t)loss)
            continue;
        for (i = 0; i < HELD && held[i].when; i++)
            ;
        if (i == HELD)
            continue;
        held[i].when = now + (uint64_t)(lag_ms + (jitter_ms > 0 ? (int)dice((uint32_t)jitter_ms + 1) : 0)) * 1000000u;
        held[i].from = from;
        held[i].size = n;
        memcpy(held[i].data, data, n);
    }
}

uint32_t nshvc_net_receive(nshvc_net_address *from, void *data, uint32_t max)
{
    static const char call[] = "nshvc_net_receive";
    uint64_t now;
    int i, next = -1;
    if (!may(call))
        return 0;
    if (!from || !data || max < NSHVC_NET_PACKET) {
        eng_report(call, "room for %u bytes: a packet can have %d", max, NSHVC_NET_PACKET);
        return 0;
    }
    if (!held)
        return take(from, data);
    now = host_ticks_ns();
    hold_back(now);
    for (i = 0; i < HELD; i++)
        if (held[i].when && held[i].when <= now && (next < 0 || held[i].when < held[next].when))
            next = i;
    if (next < 0)
        return 0;
    held[next].when = 0;
    *from = held[next].from;
    memcpy(data, held[next].data, held[next].size);
    return held[next].size;
}

int nshvc_net_network(uint32_t i, uint32_t *ip, uint32_t *mask)
{
    if (!may("nshvc_net_network"))
        return 0;
    if (i == 0)
        nnetworks = host_net_ifs(networks, NETWORKS);   /* a phone goes over from one to another */
    if (i >= (uint32_t)nnetworks)
        return 0;
    if (ip)
        *ip = networks[i].ip;
    if (mask)
        *mask = networks[i].mask;
    return 1;
}
