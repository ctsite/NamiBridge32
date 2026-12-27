// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of lwIP's.

#pragma once

#include <arpa/inet.h>

static inline char *lwip_inet_ntoa_r(struct in_addr a, char *text, socklen_t size)
{
    return (char *)inet_ntop(AF_INET, &a, text, size);
}
#define inet_ntoa_r(a, text, size) lwip_inet_ntoa_r(a, text, size)
