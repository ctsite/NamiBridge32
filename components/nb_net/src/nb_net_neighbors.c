// SPDX-License-Identifier: GPL-3.0-or-later
//
// Who sends us something over IPv6 in the home's network gets an answer at once.
//
// To answer, lwIP asks for the other's hardware address by multicast, unless it
// knows it already. A phone or hub that knew the bridge before its restart doesn't
// ask for ours, so it isn't known, and where an access point or switch loses that
// question the answer waits: until the other side checks up on us by itself, some
// five seconds later. Matter's first message fails then, and with it the pairing.
//
// The frame that came in says the address. It is taken as Linux takes the one in a
// neighbour's own question: as one to be confirmed, which lwIP does by itself,
// directly and not by multicast, as soon as it has been used.
//
// This stands in front of ESP-IDF's own hook, which is part of its border router's
// closed library, and reads lwIP's table: look at both after an update of ESP-IDF.

#include "sdkconfig.h"

#if CONFIG_LWIP_HOOK_IP6_INPUT_CUSTOM

#include <string.h>

#include "lwip/ethip6.h"
#include "lwip/ip6.h"
#include "lwip/nd6.h"
#include "lwip/priv/nd6_priv.h"
#include "lwip/prot/ethernet.h"
#include "lwip/prot/ip6.h"
#include "lwip/prot/nd6.h"

static bool on_link(const ip6_addr_t *a, const struct netif *inp)
{
    if (ip6_addr_islinklocal(a)) {
        return true;
    }
    for (int i = 0; i < LWIP_ND6_NUM_PREFIXES; i++) {
        if (prefix_list[i].netif == inp && prefix_list[i].invalidation_timer > 0 && ip6_addr_net_eq(&prefix_list[i].prefix, a)) {
            return true;
        }
    }
    return false;
}

// Whether it isn't known yet, and there is a place for it that nobody needs.
static bool wanted(const ip6_addr_t *from, const struct netif *inp)
{
    bool room = false;
    for (int i = 0; i < LWIP_ND6_NUM_NEIGHBORS; i++) {
        const struct nd6_neighbor_cache_entry *e = &neighbor_cache[i];
        if (e->state == ND6_NO_ENTRY) {
            room = true;
        } else if (e->netif == inp && ip6_addr_eq(&e->next_hop_address, from)) {
            return e->state == ND6_INCOMPLETE; // asked for, with an answer that waits
        } else if (e->state == ND6_STALE && !e->isrouter && !e->q) {
            room = true;
        }
    }
    return room;
}

// In lwIP's own task, as ip6_input() is.
static void learn(const struct pbuf *p, struct netif *inp)
{
    if (inp->output_ip6 != ethip6_output || inp->hwaddr_len != ETH_HWADDR_LEN || p->len < IP6_HLEN) {
        return; // Thread's interface has no such addresses
    }
    ip6_addr_t from;
    ip6_addr_copy_from_packed(from, ((const struct ip6_hdr *)p->payload)->src);
    ip6_addr_assign_zone(&from, IP6_UNICAST, inp);
    if (ip6_addr_isany(&from) || ip6_addr_ismulticast(&from) || ip6_addr_isloopback(&from) || netif_get_ip6_addr_match(inp, &from) >= 0) {
        return; // what the bridge sends itself has no frame around it
    }
    const struct eth_hdr *eth = (const struct eth_hdr *)((const uint8_t *)p->payload - SIZEOF_ETH_HDR);
    if (eth->type != PP_HTONS(ETHTYPE_IPV6) || memcmp(eth->dest.addr, inp->hwaddr, ETH_HWADDR_LEN) || (eth->src.addr[0] & 1)) {
        return; // only what was meant for us alone
    }
    if (!wanted(&from, inp) || !on_link(&from, inp)) {
        return;
    }
    // This sends what has been waiting for the address as well. It is to be one that
    // is confirmed and may change, though, not one that is set for good.
    if (nd6_add_static_neighbor(inp, &from, eth->src.addr) != ERR_OK) {
        return;
    }
    for (int i = 0; i < LWIP_ND6_NUM_NEIGHBORS; i++) {
        struct nd6_neighbor_cache_entry *e = &neighbor_cache[i];
        if (e->state == ND6_STATIC && e->netif == inp && ip6_addr_eq(&e->next_hop_address, &from)) {
            e->counter.stale_time = 0;
            e->state = ND6_STALE;
        }
    }
}

int __real_lwip_hook_ip6_input(struct pbuf *p, struct netif *inp);
int __wrap_lwip_hook_ip6_input(struct pbuf *p, struct netif *inp)
{
    learn(p, inp);
    return __real_lwip_hook_ip6_input(p, inp);
}

#endif
