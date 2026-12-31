// SPDX-License-Identifier: GPL-3.0-or-later
//
// The home's network between the bridge's sockets (nb_relay.c, which is part of
// the test) and a ZigRouter (fake_zr.c): it loses packets, doubles them, changes
// their order and spoils them. The test has `clock_ms` and `locked`.

#pragma once

#define BRIDGE 0x0A000001
#define ROUTER 0x0A000005

static struct {
    bool there;                 // the router is on it
    uint32_t ip, named_ip;      // where, and what mDNS says of that; 0: nothing
    int lose, garble, twice;    // so many packets in 100
    uint32_t slow;              // the most one takes; the order isn't kept
    int questions, packets, open;
    bool half;                  // the bridge's sockets can't be had
    bool full, strange;         // it takes nothing; it has no hardware address of the router
    uint32_t back_ms;           // it starts anew, which takes it longer than any packet
} lan;

static struct {
    bool used, down;            // down: for the bridge
    uint32_t at, from;
    uint8_t p[IN_SIZE];
    size_t n;
} wire[200];

static void put(bool down, uint32_t from, const uint8_t *p, size_t n)
{
    for (int copies = 1 + (rand() % 100 < lan.twice); copies; copies--) {
        if (rand() % 100 < lan.lose) {
            continue;
        }
        int i = 0;
        while (i < 200 && wire[i].used) {
            i++;
        }
        CHECK(i < 200);
        wire[i].used = true;
        wire[i].down = down;
        wire[i].from = from;
        wire[i].at = clock_ms + 1 + (lan.slow ? (uint32_t)rand() % lan.slow : 0);
        wire[i].n = n;
        memcpy(wire[i].p, p, n);
        if (rand() % 100 < lan.garble) {
            wire[i].p[(size_t)rand() % n] ^= (uint8_t)(1 << rand() % 8);
        }
    }
}

void zr_write(uint32_t ip, uint16_t port, const uint8_t *p, size_t n)
{
    CHECK(ip == BRIDGE && port == 4711);
    if (lan.there) {
        put(true, lan.ip, p, n);
    }
}

int sim_socket(int family, int type, int protocol)
{
    (void)family;
    (void)protocol;
    CHECK(type == SOCK_DGRAM && !lan.open && !locked);
    lan.open += !lan.half;
    return lan.half ? -1 : 10;
}

bool nb_net_knows(uint32_t addr)
{
    CHECK(!locked && addr);
    return !lan.strange;
}

int sim_close(int fd)
{
    CHECK(fd == 10 && lan.open);
    lan.open--;
    return 0;
}

ssize_t sim_sendto(int fd, const void *data, size_t n, int flags, const struct sockaddr *to, socklen_t len)
{
    (void)flags;
    (void)len;
    const struct sockaddr_in *a = (const void *)to;
    const uint32_t ip = ntohl(a->sin_addr.s_addr);
    CHECK(fd == 10 && !locked);
    if (ip == MDNS_GROUP) {
        CHECK(ntohs(a->sin_port) == 5353);
        lan.questions++;
        if (lan.named_ip) { // the question, turned into an answer
            uint8_t p[IN_SIZE];
            const uint8_t tail[] = {0xC0, 12, 0, 1, 0x80, 1, 0, 0, 0, 120, 0, 4, (uint8_t)(lan.named_ip >> 24), (uint8_t)(lan.named_ip >> 16),
                                    (uint8_t)(lan.named_ip >> 8), (uint8_t)lan.named_ip};
            memcpy(p, data, n);
            p[2] = 0x84;
            p[7] = 1;
            memcpy(p + n, tail, sizeof(tail));
            put(true, lan.named_ip, p, n + sizeof(tail));
        }
        return (ssize_t)n;
    }
    CHECK(ntohs(a->sin_port) == RELAY_PORT && n <= RELAY_PACKET);
    if (lan.full) {
        errno = ENOMEM;
        return -1;
    }
    lan.packets++;
    if (lan.there && ip == lan.ip && !lan.strange) {
        put(false, BRIDGE, data, n);
    }
    return (ssize_t)n;
}

ssize_t sim_recvfrom(int fd, void *data, size_t size, int flags, struct sockaddr *from, socklen_t *len)
{
    (void)flags, (void)from, (void)len;
    CHECK(fd == 10 && !locked);
    for (int i = 0; i < 200; i++) {
        if (wire[i].used && wire[i].down && (int32_t)(clock_ms - wire[i].at) >= 0) {
            wire[i].used = false;
            const size_t n = wire[i].n < size ? wire[i].n : size;
            memcpy(data, wire[i].p, n);
            return (ssize_t)n;
        }
    }
    errno = EAGAIN;
    return -1;
}

// What has arrived at the router. The bridge fetches its own.
static void lan_tick(void)
{
    if (lan.back_ms && (int32_t)(clock_ms - lan.back_ms) >= 0) {
        lan.back_ms = 0;
        lan.there = true;
    }
    for (int i = 0; i < 200; i++) {
        if (wire[i].used && !wire[i].down && (int32_t)(clock_ms - wire[i].at) >= 0) {
            wire[i].used = false;
            if (lan.there) {
                uint8_t *exact = malloc(wire[i].n); // so that a byte too far is seen
                memcpy(exact, wire[i].p, wire[i].n);
                zr_packet(exact, wire[i].n, wire[i].from, 4711);
                free(exact);
            }
        }
    }
}
