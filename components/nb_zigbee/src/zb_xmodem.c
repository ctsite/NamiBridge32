// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_features.h"
#ifdef USE_ZIGBEE_EZSP

#include "zb_xmodem.h"

#include <string.h>

#define SOH 0x01
#define EOT 0x04
#define ACK 0x06
#define NAK 0x15
#define CAN 0x18

#define TRIES 10
#define INSTALL_MS 30000 // measured: 10.5 s
#define TAG "xmodem"

const char *zb_gbl_check(const uint8_t *head, size_t n, size_t total, zb_gbl_for_t what)
{
    // The header tag: id 0x03A617EB, length 8, the version, then the kind:
    // bit 0 encrypted, bit 8 signed. All of it little-endian.
    static const uint8_t HEADER[8] = {0xEB, 0x17, 0xA6, 0x03, 8, 0, 0, 0};
    if (n < ZB_GBL_HEAD || total < 16 * 1024 || total > 1024 * 1024 || memcmp(head, HEADER, sizeof(HEADER))) {
        return "not_radio_firmware";
    }
    if (what == ZB_GBL_SIGNED) {
        return head[13] & 0x01 ? NULL : "unsigned";
    }
    // Next comes what kind of application it is: 1 Zigbee, 2 Thread. New
    // firmware for the bootloader itself has another tag there, and isn't taken.
    static const uint8_t APP[8] = {0xF4, 0x0A, 0x0A, 0xF4, 28, 0, 0, 0};
    return !memcmp(head + 16, APP, sizeof(APP)) && head[24] & (what == ZB_GBL_THREAD ? 2 : 1) ? NULL : "not_radio_firmware";
}

static uint16_t crc16(const uint8_t *p, size_t n)
{
    uint16_t c = 0;
    while (n--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++) {
            c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x1021 : c << 1);
        }
    }
    return c;
}

// Whatever the bootloader prints goes to the log, line by line: its version,
// and in its own words what it thinks of an image.
static void hear(zb_xmodem_t *x, uint8_t c)
{
    const bool prints = c >= ' ' && c < 0x7F;
    if (prints) {
        x->said[x->said_n++] = (char)c;
    }
    if (prints ? x->said_n == sizeof(x->said) - 1 : c == '\r' || c == '\n') {
        x->said[x->said_n] = '\0';
        // Not the Cs it asks for blocks with.
        if (x->said_n > 1 && strspn(x->said, "C") < x->said_n) {
            zb_logf(x->port, 'I', TAG, "Bootloader: %s", x->said);
        }
        x->said_n = 0;
    }
}

// Reads until text or one of the single bytes in any arrives. Returns the
// byte, 1 for the text, 0 for neither within ms.
static uint8_t wait_for(zb_xmodem_t *x, const char *text, const char *any, uint32_t ms)
{
    const zb_port_t *p = x->port;
    const uint32_t from = p->now_ms(p->ctx);
    size_t at = 0;
    for (;;) {
        const uint32_t gone = p->now_ms(p->ctx) - from;
        if (gone >= ms) {
            return 0;
        }
        uint8_t c;
        if (!p->read(p->ctx, &c, 1, ms - gone < 50 ? ms - gone : 50)) {
            continue;
        }
        hear(x, c);
        if (any && c && strchr(any, c)) {
            return c;
        }
        if (text) {
            at = c == (uint8_t)text[at] ? at + 1 : c == (uint8_t)text[0];
            if (!text[at]) {
                return 1;
            }
        }
    }
}

static void put(const zb_port_t *p, uint8_t c)
{
    p->write(p->ctx, &c, 1);
}

const char *zb_xmodem_begin(zb_xmodem_t *x, const zb_port_t *port)
{
    memset(x, 0, sizeof(*x));
    x->port = port;
    x->seq = 1;
    port->reset(port->ctx, true);
    bool menu = wait_for(x, "BL >", NULL, 3000);
    for (int i = 0; i < 3 && !menu; i++) {
        port->write(port->ctx, (const uint8_t *)"\r\n", 2); // it prints the menu again
        menu = wait_for(x, "BL >", NULL, 1500);
    }
    if (!menu) {
        zb_logf(port, 'E', TAG, "The radio's bootloader doesn't answer");
        return "no_bootloader";
    }
    put(port, '1');
    // It asks for the first block with a C, again and again.
    if (wait_for(x, NULL, "C", 10000) != 'C') {
        zb_logf(port, 'E', TAG, "The bootloader doesn't start an upload");
        return "no_bootloader";
    }
    x->open = true;
    return NULL;
}

static const char *send_block(zb_xmodem_t *x)
{
    const zb_port_t *p = x->port;
    uint8_t f[3 + ZB_XMODEM_BLOCK + 2] = {SOH, x->seq, (uint8_t)~x->seq};
    memset(x->block + x->n, 0xFF, sizeof(x->block) - x->n);
    memcpy(f + 3, x->block, sizeof(x->block));
    const uint16_t c = crc16(x->block, sizeof(x->block));
    f[131] = (uint8_t)(c >> 8);
    f[132] = (uint8_t)c;
    for (int i = 0; i < TRIES; i++) {
        p->write(p->ctx, f, sizeof(f));
        // Leftover Cs of its asking are neither.
        const uint8_t r = wait_for(x, NULL, "\x06\x15\x18", 3000);
        if (r == ACK) {
            x->seq++;
            x->n = 0;
            return NULL;
        }
        if (r == CAN) {
            break;
        }
    }
    zb_logf(p, 'E', TAG, "The bootloader stopped at block %u", x->seq);
    x->open = false;
    return "radio_refused";
}

const char *zb_xmodem_write(zb_xmodem_t *x, const uint8_t *data, size_t n)
{
    if (!x->open) {
        return "radio_refused";
    }
    while (n) {
        size_t k = sizeof(x->block) - x->n;
        if (k > n) {
            k = n;
        }
        memcpy(x->block + x->n, data, k);
        x->n = (uint8_t)(x->n + k);
        data += k;
        n -= k;
        const char *why = x->n == sizeof(x->block) ? send_block(x) : NULL;
        if (why) {
            return why;
        }
    }
    return NULL;
}

const char *zb_xmodem_end(zb_xmodem_t *x)
{
    const zb_port_t *p = x->port;
    const char *why = !x->open ? "radio_refused" : x->n ? send_block(x) : NULL;
    if (why) {
        return why;
    }
    x->open = false;
    for (int i = 0; i < 3; i++) {
        put(p, EOT);
        // It checks the signature before it answers.
        const uint8_t r = wait_for(x, NULL, "\x06\x15\x18", 5000);
        if (r == ACK) {
            // "Serial upload complete", or "Serial upload aborted".
            if (!wait_for(x, "complete", NULL, 3000)) {
                break;
            }
            // Only now it installs the image, for some ten seconds and
            // without a word, and then starts it. A reset before that leaves
            // the old firmware in place. An NCP announces itself (RSTACK).
            if (!wait_for(x, "BL >", "\xC1", INSTALL_MS)) {
                zb_logf(p, 'W', TAG, "The new firmware hasn't announced itself");
            }
            return NULL;
        }
        if (r == CAN) {
            wait_for(x, "BL >", NULL, 1500);
            break;
        }
    }
    zb_logf(p, 'E', TAG, "The bootloader refused the image");
    return "radio_refused";
}

void zb_xmodem_cancel(zb_xmodem_t *x)
{
    if (x->open) {
        x->open = false;
        x->port->write(x->port->ctx, (const uint8_t *)"\x18\x18\x18", 3);
    }
}

#endif // USE_ZIGBEE_EZSP
