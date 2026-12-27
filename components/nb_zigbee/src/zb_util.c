// SPDX-License-Identifier: GPL-3.0-or-later

#include <stdarg.h>
#include <stdio.h>

#include "zb_port.h"
#include "zb_radio.h"

void zb_logf(const zb_port_t *port, char level, const char *tag, const char *fmt, ...)
{
    if (!port || !port->log) {
        return;
    }
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    port->log(port->ctx, level, tag, line);
}

const char *zb_radio_state_name(zb_radio_state_t s)
{
    switch (s) {
    case ZB_RADIO_STARTING:
        return "starting";
    case ZB_RADIO_NO_NETWORK:
        return "no_network";
    case ZB_RADIO_FORMING:
        return "forming";
    case ZB_RADIO_RESUMING:
        return "resuming";
    case ZB_RADIO_ONLINE:
        return "online";
    case ZB_RADIO_LEAVING:
        return "leaving";
    case ZB_RADIO_NO_ANSWER:
        return "no_answer";
    case ZB_RADIO_OLD_FIRMWARE:
        return "old_firmware";
    case ZB_RADIO_UPDATING:
        return "updating";
    default:
        return "off";
    }
}
