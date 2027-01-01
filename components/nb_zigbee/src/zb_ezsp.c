// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_features.h"
#ifdef USE_ZIGBEE_EZSP

#include "zb_ezsp.h"

#include <stdio.h>

#define FLAG 0x7E
#define ESC 0x7D
#define XON 0x11
#define XOFF 0x13
#define SUB 0x18
#define CAN 0x1A
#define C_RST 0xC0
#define C_RSTACK 0xC1
#define C_ERROR 0xC2

#define PROTOCOL 19      // the newest frame formats this host speaks
#define PROTOCOL_MIN 14  // where the 32-bit status codes start
#define CMD_VERSION 0x0000
#define CMD_INVALID 0x0058
#define ACK_TIMEOUT 800
#define REPLY_TIMEOUT 6000
#define RSTACK_TIMEOUT 3000

static const char *TAG = "ezsp";

static struct {
    const zb_port_t *port;
    ezsp_link_t link;
    uint32_t waiting_since; // for an RSTACK
    uint8_t reset_tries;
    bool ready;             // the version handshake is done
    bool heard;
    bool resync;            // an RSTACK came while it ran

    uint8_t rx[256];
    uint16_t rx_len;
    bool rx_esc, rx_skip, rejecting;
    uint8_t rx_num;         // number of the next DATA frame expected

    uint8_t tx[EZSP_MAX];   // the DATA frame in flight, already randomized
    uint16_t tx_len;
    uint8_t tx_num;         // its frame number
    bool tx_waiting, tx_nak;

    uint8_t seq;
    ezsp_frame_t *want;     // where the awaited reply goes
    uint8_t want_seq;
    bool want_legacy, got;

    uint8_t cbq[4096];      // callbacks: length, id (2), parameters
    uint16_t cb_head, cb_used;
    uint32_t cb_dropped;

    uint8_t proto;
    char stack[20];
} s;

static uint32_t now(void)
{
    return s.port->now_ms(s.port->ctx);
}

static uint16_t crc16(uint16_t crc, uint8_t b)
{
    crc ^= (uint16_t)(b << 8);
    for (int i = 0; i < 8; i++) {
        crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

static void put(uint8_t *out, size_t *n, uint8_t b)
{
    if (b == FLAG || b == ESC || b == XON || b == XOFF || b == SUB || b == CAN) {
        out[(*n)++] = ESC;
        b ^= 0x20;
    }
    out[(*n)++] = b;
}

static void send_frame(uint8_t control, const uint8_t *p, size_t n)
{
    // Only this task sends, so one buffer is enough.
    static uint8_t out[2 * (EZSP_MAX + 3) + 1];
    size_t len = 0;
    uint16_t crc = crc16(0xFFFF, control);
    put(out, &len, control);
    for (size_t i = 0; i < n; i++) {
        put(out, &len, p[i]);
        crc = crc16(crc, p[i]);
    }
    put(out, &len, (uint8_t)(crc >> 8));
    put(out, &len, (uint8_t)crc);
    out[len++] = FLAG;
    s.port->write(s.port->ctx, out, len);
}

static void randomize(uint8_t *p, size_t n)
{
    uint8_t r = 0x42;
    while (n--) {
        *p++ ^= r;
        r = (uint8_t)(r & 1 ? (r >> 1) ^ 0xB8 : r >> 1);
    }
}

static void send_data(bool again)
{
    send_frame((uint8_t)(s.tx_num << 4 | (again ? 0x08 : 0) | s.rx_num), s.tx, s.tx_len);
}

static void queue_push(uint8_t b)
{
    s.cbq[(s.cb_head + s.cb_used++) % sizeof(s.cbq)] = b;
}

static uint8_t queue_pop(void)
{
    uint8_t b = s.cbq[s.cb_head];
    s.cb_head = (uint16_t)((s.cb_head + 1) % sizeof(s.cbq));
    s.cb_used--;
    return b;
}

static void queue_callback(uint16_t id, const uint8_t *p, size_t n)
{
    if (s.cb_used + n + 3u > sizeof(s.cbq)) {
        s.cb_dropped++;
        return;
    }
    queue_push((uint8_t)n);
    queue_push((uint8_t)id);
    queue_push((uint8_t)(id >> 8));
    while (n--) {
        queue_push(*p++);
    }
}

static void take_reply(uint16_t id, const uint8_t *p, size_t n)
{
    s.want->id = id;
    memcpy(s.want->d, p, n);
    s.want->r = zb_rd(s.want->d, n);
    s.got = true;
}

static void take_ezsp(const uint8_t *p, size_t n)
{
    if (n > EZSP_MAX) {
        return;
    }
    if (s.want && s.want_legacy && n >= 7 && p[0] == s.want_seq && p[2] == 0) {
        // The first version reply uses the old header: sequence, control, id.
        take_reply(CMD_VERSION, p + 3, n - 3);
        return;
    }
    if (n < 5) {
        return;
    }
    uint16_t id = (uint16_t)(p[3] | p[4] << 8);
    if (p[1] & 0x18) {
        queue_callback(id, p + 5, n - 5);
    } else if (s.want && p[0] == s.want_seq) {
        take_reply(id, p + 5, n - 5);
    }
}

static void lost(const char *why)
{
    if (s.link == EZSP_UP) {
        zb_logf(s.port, 'W', TAG, "Link lost: %s", why);
    }
    s.link = EZSP_FAILED;
}

static void take_ack(uint8_t control)
{
    if (s.tx_waiting && (control & 7) == ((s.tx_num + 1) & 7)) {
        s.tx_waiting = false;
    }
}

static void reject(void)
{
    if (!s.rejecting) {
        s.rejecting = true;
        send_frame((uint8_t)(0xA0 | s.rx_num), NULL, 0);
    }
}

static void take_frame(uint8_t *f, size_t n)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i + 2 < n; i++) {
        crc = crc16(crc, f[i]);
    }
    if (n < 3 || crc != (uint16_t)(f[n - 2] << 8 | f[n - 1])) {
        if (s.link == EZSP_UP) {
            reject();
        }
        return;
    }
    n -= 2;
    uint8_t c = f[0];
    if (c == C_RSTACK) {
        // A module that boots and is then told to reset announces itself
        // twice. Until the handshake is done, the latest one counts.
        if (s.ready) {
            lost("the radio restarted");
            return;
        }
        s.link = EZSP_UP;
        s.heard = s.resync = true;
        s.rx_num = s.tx_num = 0;
        s.tx_waiting = s.tx_nak = s.rejecting = false;
        return;
    }
    if (s.link != EZSP_UP) {
        return;
    }
    if (c == C_ERROR) {
        lost("the radio reported an ASH error");
        return;
    }
    if (!(c & 0x80)) {
        take_ack(c);
        if (((c >> 4) & 7) == s.rx_num) {
            s.rejecting = false;
            s.rx_num = (s.rx_num + 1) & 7;
            send_frame((uint8_t)(0x80 | s.rx_num), NULL, 0);
            randomize(f + 1, n - 1);
            take_ezsp(f + 1, n - 1);
        } else if (c & 0x08) {
            send_frame((uint8_t)(0x80 | s.rx_num), NULL, 0); // a repeat of one already taken
        } else {
            reject();
        }
    } else if ((c & 0xE0) == 0x80) {
        take_ack(c);
    } else if ((c & 0xE0) == 0xA0) {
        take_ack(c);
        if (s.tx_waiting) {
            s.tx_nak = true;
        }
    }
}

static void read_uart(uint32_t wait_ms)
{
    uint8_t buf[128];
    size_t n = s.port->read(s.port->ctx, buf, sizeof(buf), wait_ms);
    for (size_t i = 0; i < n; i++) {
        uint8_t b = buf[i];
        if (b == XON || b == XOFF) {
            continue;
        }
        if (b == FLAG || b == CAN) {
            if (b == FLAG && s.rx_len && !s.rx_skip) {
                take_frame(s.rx, s.rx_len);
            }
            s.rx_len = 0;
            s.rx_esc = s.rx_skip = false;
        } else if (b == SUB) {
            s.rx_skip = true;
        } else if (b == ESC) {
            s.rx_esc = true;
        } else {
            if (s.rx_esc) {
                b ^= 0x20;
            }
            s.rx_esc = false;
            if (s.rx_len < sizeof(s.rx)) {
                s.rx[s.rx_len++] = b;
            } else {
                s.rx_skip = true;
            }
        }
    }
}

static bool transact(uint8_t seq, bool legacy, ezsp_frame_t *reply)
{
    reply->id = 0xFFFF;
    reply->r = zb_rd(reply->d, 0);
    s.want = reply;
    s.want_seq = seq;
    s.want_legacy = legacy;
    s.got = false;
    randomize(s.tx, s.tx_len);
    s.tx_waiting = true;
    s.tx_nak = false;
    send_data(false);
    uint32_t started = now(), sent = started;
    int tries = 1;
    while (s.link == EZSP_UP && !s.resync && !s.got && now() - started < REPLY_TIMEOUT) {
        read_uart(20);
        if (s.got) {
            break;
        }
        if (s.tx_waiting && (s.tx_nak || now() - sent > ACK_TIMEOUT)) {
            if (++tries > 5) {
                break;
            }
            s.tx_nak = false;
            send_data(true);
            sent = now();
        }
    }
    s.want = NULL;
    if (s.resync) {
        return false; // the frame numbers start over
    }
    s.tx_num = (s.tx_num + 1) & 7;
    s.tx_waiting = false;
    if (!s.got && s.link == EZSP_UP) {
        lost("no answer to a command");
    }
    return s.got;
}

static void take_stack(uint16_t v)
{
    snprintf(s.stack, sizeof(s.stack), "%u.%u.%u.%u", v >> 12, (v >> 8) & 15, (v >> 4) & 15, v & 15);
}

static bool handshake(void)
{
    static ezsp_frame_t r;
    // The version command goes out once in the old frame format, then again
    // in the current one with the version the NCP named.
    uint8_t seq = s.seq++;
    s.tx[0] = seq;
    s.tx[1] = 0;
    s.tx[2] = 0;
    s.tx[3] = PROTOCOL;
    s.tx_len = 4;
    if (!transact(seq, true, &r)) {
        return false;
    }
    s.proto = zb_u8(&r.r);
    zb_u8(&r.r);
    take_stack(zb_u16(&r.r));
    if (s.proto < PROTOCOL_MIN || s.proto > PROTOCOL) {
        zb_logf(s.port, 'W', TAG, "The radio has EmberZNet %s, EZSP version %u; this firmware needs %d to %d", s.stack,
                s.proto, PROTOCOL_MIN, PROTOCOL);
        s.link = EZSP_OLD;
        return false;
    }
    uint8_t a[1];
    zb_wr_t w = zb_wr(a, sizeof(a));
    zb_w8(&w, s.proto);
    if (!ezsp_cmd(CMD_VERSION, &w, &r)) {
        return false;
    }
    zb_u8(&r.r);
    zb_u8(&r.r);
    take_stack(zb_u16(&r.r));
    zb_logf(s.port, 'I', TAG, "EmberZNet %s, EZSP version %u", s.stack, s.proto);
    return true;
}

static void send_reset(void)
{
    s.reset_tries++;
    s.waiting_since = now();
    // XON in case a stray XOFF paused it, CAN to drop a half-received frame.
    static const uint8_t lead[] = {XON, CAN};
    s.port->write(s.port->ctx, lead, sizeof(lead));
    send_frame(C_RST, NULL, 0);
}

void ezsp_connect(const zb_port_t *port, bool booting)
{
    uint32_t dropped = s.cb_dropped;
    memset(&s, 0, sizeof(s));
    s.cb_dropped = dropped;
    s.port = port;
    s.link = EZSP_RESETTING;
    s.waiting_since = now();
    if (!booting) {
        // What came before belongs to an older session.
        uint8_t old[64];
        while (port->read(port->ctx, old, sizeof(old), 0)) {
        }
        send_reset();
    }
}

void ezsp_stop(void)
{
    s.link = EZSP_OFF;
    s.ready = false;
    s.cb_head = s.cb_used = 0;
}

void ezsp_poll(uint32_t wait_ms)
{
    if (s.link != EZSP_RESETTING && s.link != EZSP_UP) {
        return;
    }
    if (s.link == EZSP_RESETTING && now() - s.waiting_since > RSTACK_TIMEOUT) {
        // At the wrong speed asking again is of no use, and with RTS and CTS
        // it may not even get out.
        if (s.reset_tries >= 3 || s.port->next_line) {
            s.link = EZSP_FAILED;
            return;
        }
        send_reset();
    }
    read_uart(s.cb_used ? 0 : wait_ms);
    if (s.link != EZSP_UP || s.ready) {
        return;
    }
    for (int i = 0; i < 4 && s.link == EZSP_UP && !s.ready; i++) {
        s.resync = false;
        s.ready = handshake();
        if (!s.ready && !s.resync) {
            break;
        }
    }
    if (!s.ready && s.link != EZSP_OLD) {
        s.link = EZSP_FAILED;
    }
}

ezsp_link_t ezsp_link(void)
{
    return s.link;
}

bool ezsp_ready(void)
{
    return s.link == EZSP_UP && s.ready;
}

bool ezsp_heard(void)
{
    return s.heard;
}

bool ezsp_cmd(uint16_t id, const zb_wr_t *args, ezsp_frame_t *reply)
{
    size_t n = args ? args->len : 0;
    if (s.link != EZSP_UP || (args && args->bad) || n + 5 > sizeof(s.tx)) {
        return false;
    }
    uint8_t seq = s.seq++;
    s.tx[0] = seq;
    s.tx[1] = 0x00;
    s.tx[2] = 0x01; // frame format 1: 16-bit ids
    s.tx[3] = (uint8_t)id;
    s.tx[4] = (uint8_t)(id >> 8);
    if (n) {
        memcpy(s.tx + 5, args->p, n);
    }
    s.tx_len = (uint16_t)(n + 5);
    if (!transact(seq, false, reply)) {
        return false;
    }
    if (reply->id != id) {
        zb_logf(s.port, 'W', TAG, "Command 0x%04X refused (%s)", id,
                reply->id == CMD_INVALID ? "unknown to the radio" : "wrong reply");
        return false;
    }
    return true;
}

bool ezsp_next(ezsp_frame_t *cb)
{
    if (!s.cb_used) {
        return false;
    }
    uint8_t n = queue_pop();
    cb->id = queue_pop();
    cb->id |= (uint16_t)(queue_pop() << 8);
    for (int i = 0; i < n; i++) {
        cb->d[i] = queue_pop();
    }
    cb->r = zb_rd(cb->d, n);
    return true;
}

uint8_t ezsp_version(void)
{
    return s.proto;
}

const char *ezsp_stack_version(void)
{
    return s.stack;
}

uint32_t ezsp_dropped(void)
{
    return s.cb_dropped;
}

#endif // USE_ZIGBEE_EZSP
