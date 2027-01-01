// SPDX-License-Identifier: GPL-3.0-or-later
//
// The link to an EFR32's NCP firmware: EZSP commands over ASH, Silicon Labs'
// framing for a UART (UG101). One command is in flight at a time and
// ezsp_cmd() waits for its reply; what the NCP sends on its own accord
// (callbacks) is queued for ezsp_next(). Ported from ZigRouter, where it
// runs on hardware.
//
// Connecting resets the NCP: ASH has no other way to synchronise. Right
// after a hardware reset the NCP announces itself, and that is enough.

#pragma once

#include "zb_buf.h"
#include "zb_port.h"

#define EZSP_MAX 224

typedef enum { EZSP_OFF, EZSP_RESETTING, EZSP_UP, EZSP_FAILED, EZSP_OLD } ezsp_link_t;

typedef struct {
    uint16_t id;
    zb_rd_t r;
    uint8_t d[EZSP_MAX];
} ezsp_frame_t;

// Starts the connection; ezsp_poll() finishes it. booting: the NCP was just
// reset by its pin, so its announcement is on the way.
void ezsp_connect(const zb_port_t *port, bool booting);
void ezsp_stop(void);
void ezsp_poll(uint32_t wait_ms);
ezsp_link_t ezsp_link(void);
bool ezsp_ready(void);      // up, with the version handshake done
bool ezsp_heard(void);      // it announced itself since ezsp_connect()

// Sends a command and waits for its reply. False when the NCP doesn't answer
// or doesn't know the command; a dead link becomes EZSP_FAILED.
bool ezsp_cmd(uint16_t id, const zb_wr_t *args, ezsp_frame_t *reply);
bool ezsp_next(ezsp_frame_t *cb);

uint8_t ezsp_version(void); // 0 until known
const char *ezsp_stack_version(void); // "9.1.2.0"
uint32_t ezsp_dropped(void); // callbacks lost because the queue was full
