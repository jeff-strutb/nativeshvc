/* net_win32.c: the local network on Windows (host.h): what net_posix.c is elsewhere. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

static int started(void)
{
    static int up = -1;
    WSADATA data;
    if (up < 0)
        up = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    return up;
}

static struct sockaddr_in address(uint32_t ip, uint16_t port)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip);
    a.sin_port = htons(port);
    return a;
}

int host_udp_open(uint16_t port)
{
    struct sockaddr_in a = address(INADDR_ANY, port);
    BOOL on = TRUE, off = FALSE;
    u_long nowait = 1;
    DWORD n;
    SOCKET s;
    if (!started())
        return -1;
    s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return -1;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&on, sizeof on);
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || ioctlsocket(s, FIONBIO, &nowait) != 0) {
        closesocket(s);
        return -1;
    }
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char *)&on, sizeof on);
    /* (else a packet nobody took makes the next recvfrom fail) */
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, NULL, 0, &n, NULL, NULL);
    return (int)s;                      /* (the system's handles are small numbers) */
}

void host_udp_close(int s) { closesocket((SOCKET)s); }

int host_udp_send(int s, uint32_t ip, uint16_t port, const void *data, int size)
{
    struct sockaddr_in a = address(ip, port);
    return sendto((SOCKET)s, (const char *)data, size, 0, (struct sockaddr *)&a, sizeof a) == size;
}

int host_udp_receive(int s, uint32_t *ip, uint16_t *port, void *data, int room)
{
    struct sockaddr_in a;
    int tries;
    for (tries = 0; tries < 64; tries++) {
        int len = sizeof a, e;
        int n = recvfrom((SOCKET)s, (char *)data, room, 0, (struct sockaddr *)&a, &len);
        if (n > 0) {
            *ip = ntohl(a.sin_addr.s_addr);
            *port = ntohs(a.sin_port);
            return n;
        }
        e = n < 0 ? WSAGetLastError() : 0;
        if (e == WSAEWOULDBLOCK)
            return 0;
        if (e == WSAENOTSOCK || e == WSAENOTCONN || e == WSAESHUTDOWN || e == WSAENETDOWN)
            return -1;
    }
    return 0;
}

int host_net_ifs(host_net_if *ifs, int most)
{
    IP_ADAPTER_ADDRESSES *list = NULL, *i;
    IP_ADAPTER_UNICAST_ADDRESS *u;
    ULONG size = 16384, r = ERROR_BUFFER_OVERFLOW;
    int n = 0, tries;
    if (!started())
        return 0;
    for (tries = 0; tries < 4 && r == ERROR_BUFFER_OVERFLOW; tries++) {
        free(list);
        list = (IP_ADAPTER_ADDRESSES *)malloc(size);
        if (!list)
            return 0;
        r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                                 NULL, list, &size);
    }
    for (i = r == NO_ERROR ? list : NULL; i; i = i->Next) {
        if (i->OperStatus != IfOperStatusUp || i->IfType == IF_TYPE_SOFTWARE_LOOPBACK || i->IfType == IF_TYPE_TUNNEL)
            continue;
        for (u = i->FirstUnicastAddress; u && n < most; u = u->Next) {
            ULONG mask = 0;
            if (u->Address.lpSockaddr->sa_family != AF_INET)
                continue;
            ConvertLengthToIpv4Mask(u->OnLinkPrefixLength, &mask);
            ifs[n].ip = ntohl(((struct sockaddr_in *)(void *)u->Address.lpSockaddr)->sin_addr.s_addr);
            ifs[n].mask = ntohl(mask);
            n++;
        }
    }
    free(list);
    return n;
}
