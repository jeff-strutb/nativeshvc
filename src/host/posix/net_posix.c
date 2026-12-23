/* net_posix.c: the local network on macOS, Linux, iOS and Android (host.h). */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "host.h"

static struct sockaddr_in address(uint32_t ip, uint16_t port)
{
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
#ifdef __APPLE__
    a.sin_len = sizeof a;
#endif
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(ip);
    a.sin_port = htons(port);
    return a;
}

int host_udp_open(uint16_t port)
{
    struct sockaddr_in a = address(INADDR_ANY, port);
    int on = 1, tos = 0xB8;             /* (what cannot wait: a wireless network sends it first) */
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0)
        return -1;
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK) != 0) {
        close(s);
        return -1;
    }
    fcntl(s, F_SETFD, FD_CLOEXEC);
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof on);
    setsockopt(s, IPPROTO_IP, IP_TOS, &tos, sizeof tos);
#ifdef SO_NOSIGPIPE
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    return s;
}

void host_udp_close(int s) { close(s); }

int host_udp_send(int s, uint32_t ip, uint16_t port, const void *data, int size)
{
    struct sockaddr_in a = address(ip, port);
    return sendto(s, data, (size_t)size, 0, (struct sockaddr *)&a, sizeof a) == size;
}

int host_udp_receive(int s, uint32_t *ip, uint16_t *port, void *data, int room)
{
    struct sockaddr_in a;
    int tries;
    for (tries = 0; tries < 64; tries++) {
        socklen_t len = sizeof a;
        ssize_t n = recvfrom(s, data, (size_t)room, 0, (struct sockaddr *)&a, &len);
        if (n > 0) {
            *ip = ntohl(a.sin_addr.s_addr);
            *port = ntohs(a.sin_port);
            return (int)n;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return 0;
        if (n < 0 && (errno == EBADF || errno == ENOTCONN || errno == EPIPE || errno == ENOTSOCK))
            return -1;
        /* (an empty packet, or word that an earlier one did not arrive: the next) */
    }
    return 0;
}

int host_net_ifs(host_net_if *ifs, int most)
{
    struct ifaddrs *list, *i;
    int n = 0;
    if (getifaddrs(&list) != 0)
        return 0;
    for (i = list; i && n < most; i = i->ifa_next) {
        if (!i->ifa_addr || !i->ifa_netmask || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) ||
            (i->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)))
            continue;
        ifs[n].ip = ntohl(((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr.s_addr);
        ifs[n].mask = ntohl(((struct sockaddr_in *)(void *)i->ifa_netmask)->sin_addr.s_addr);
        n++;
    }
    freeifaddrs(list);
    return n;
}
