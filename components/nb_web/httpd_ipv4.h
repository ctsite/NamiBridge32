// SPDX-License-Identifier: GPL-3.0-or-later
//
// Put before the source of ESP-IDF's web server (CMakeLists.txt): it listens on
// IPv4 alone, also on a board that has IPv6 for Thread. A router that doesn't
// look at IPv6 would let the whole internet in, to a page that may have no
// password; and who is on the hotspot, or has tried too many passwords, goes by
// an IPv4 address. A browser that tries IPv6 first is refused at once and takes
// the other.

#pragma once

#include "sdkconfig.h"

#undef CONFIG_LWIP_IPV6
