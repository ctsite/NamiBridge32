// SPDX-License-Identifier: GPL-3.0-or-later
//
// Uploading to a simulated bootloader: blocks, repeats, refusals.

#include "check.h"
#include "fake_boot.h"
#include "zb_xmodem.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static uint32_t now;
static bool dead;
static int resets;
static char said[4000]; // the log

static void p_write(void *c, const uint8_t *p, size_t n)
{
    (void)c;
    if (!dead) {
        boot_feed(p, n);
    }
}

static size_t p_read(void *c, uint8_t *p, size_t max, uint32_t ms)
{
    (void)c;
    size_t n = dead ? 0 : boot_take(p, max);
    if (!n) {
        now += ms ? ms : 1;
        boot_tick(ms ? ms : 1);
    }
    return n;
}

static void p_reset(void *c, bool bootloader)
{
    (void)c;
    resets++;
    if (bootloader) {
        const fake_boot_t was = boot;
        boot_enter();
        boot.lose_ack = was.lose_ack;
        boot.garble = was.garble;
        boot.refuse = was.refuse;
        boot.mute = was.mute;
    }
}

static uint32_t p_now(void *c)
{
    (void)c;
    return now;
}

static void p_log(void *c, char level, const char *tag, const char *msg)
{
    (void)c, (void)level, (void)tag, (void)msg;
}

static const zb_port_t PORT = {.write = p_write, .read = p_read, .reset = p_reset, .now_ms = p_now, .log = p_log};

// Uploads an image of n bytes in pieces of a size that fits no block.
static const char *upload(size_t n, size_t piece, uint32_t *sum)
{
    zb_xmodem_t x;
    uint8_t b[700];
    const char *why = zb_xmodem_begin(&x, &PORT);
    *sum = 0;
    for (size_t at = 0; at < n && !why;) {
        size_t k = n - at < piece ? n - at : piece;
        for (size_t i = 0; i < k; i++) {
            b[i] = (uint8_t)((at + i) * 7 + (at + i) / 251);
            *sum = *sum * 31 + b[i];
        }
        why = zb_xmodem_write(&x, b, k);
        at += k;
    }
    for (size_t i = n; i % 128; i++) {
        *sum = *sum * 31 + 0xFF; // the last block is filled up
    }
    return why ? why : zb_xmodem_end(&x);
}

void zb_logf(const zb_port_t *port, char level, const char *tag, const char *fmt, ...)
{
    (void)port, (void)level, (void)tag;
    const size_t n = strlen(said);
    va_list a;
    va_start(a, fmt);
    vsnprintf(said + n, sizeof(said) - n, fmt, a);
    va_end(a);
    strncat(said, "\n", sizeof(said) - strlen(said) - 1);
}

int main(void)
{
    uint8_t h[28] = {0xEB, 0x17, 0xA6, 0x03, 8, 0, 0, 0, 0, 0, 0, 3, 1, 1, 0, 0, 0xFA, 0x06, 0x06, 0xFA, 16};
    CHECK(!zb_gbl_check(h, 28, 228000, ZB_GBL_SIGNED));
    h[13] = 0;
    CHECK_STR(zb_gbl_check(h, 28, 228000, ZB_GBL_SIGNED), "unsigned");
    h[13] = 1;
    CHECK_STR(zb_gbl_check(h, 28, 900, ZB_GBL_SIGNED), "not_radio_firmware");
    CHECK_STR(zb_gbl_check(h, 27, 228000, ZB_GBL_SIGNED), "not_radio_firmware");
    h[0] = 0xE9; // an ESP32 image
    CHECK_STR(zb_gbl_check(h, 28, 228000, ZB_GBL_SIGNED), "not_radio_firmware");

    // A radio that takes anybody's: the file says what it is for.
    uint8_t z[28] = {0xEB, 0x17, 0xA6, 0x03, 8, 0, 0, 0, 0, 0, 0, 3, 0, 0, 0, 0, 0xF4, 0x0A, 0x0A, 0xF4, 28, 0, 0, 0, 1};
    CHECK(!zb_gbl_check(z, 28, 270328, ZB_GBL_ZIGBEE));
    CHECK_STR(zb_gbl_check(z, 28, 270328, ZB_GBL_THREAD), "not_radio_firmware");
    CHECK_STR(zb_gbl_check(z, 28, 270328, ZB_GBL_SIGNED), "unsigned");
    z[24] = 2;
    CHECK(!zb_gbl_check(z, 28, 125908, ZB_GBL_THREAD));
    CHECK_STR(zb_gbl_check(z, 28, 125908, ZB_GBL_ZIGBEE), "not_radio_firmware");
    z[16] = 0xF5, z[17] = 9, z[18] = 9, z[19] = 0xF5; // a bootloader
    CHECK_STR(zb_gbl_check(z, 28, 116280, ZB_GBL_THREAD), "not_radio_firmware");

    uint32_t sum;
    // More than 255 blocks, so the number wraps.
    CHECK(!upload(40000, 700, &sum));
    // The bootloader's own words are in the log, without its Cs.
    CHECK(strstr(said, "Bootloader: Gecko Bootloader v1.9.1.04\n") != NULL);
    CHECK(strstr(said, "Bootloader: Serial upload complete\n") != NULL);
    CHECK(strstr(said, ": C") == NULL);
    CHECK(boot.blocks == 313 && boot.sum == sum && boot.ended && !boot.bad);
    CHECK(!upload(128 * 20, 100, &sum)); // ends on a block's edge
    CHECK(boot.blocks == 20 && boot.sum == sum);

    boot.garble = 3;
    boot.lose_ack = 2;
    CHECK(!upload(5000, 333, &sum));
    CHECK(boot.bad == 3 && boot.blocks == 40 && boot.sum == sum);

    memset(&boot, 0, sizeof(boot));
    boot.refuse = true;
    said[0] = '\0';
    CHECK_STR(upload(5000, 333, &sum), "radio_refused");
    CHECK(!boot.ended);
    CHECK(strstr(said, "Bootloader: Serial upload aborted\n") != NULL);
    CHECK(strstr(said, "Bootloader: XModem block error 0x18\n") != NULL);

    // Firmware that says nothing by itself is waited for, but not forever.
    memset(&boot, 0, sizeof(boot));
    boot.mute = true;
    uint32_t begun = now;
    CHECK(!upload(5000, 333, &sum));
    CHECK(boot.ended && now - begun > BOOT_INSTALL && now - begun < 40000);

    memset(&boot, 0, sizeof(boot));
    boot.garble = 1000; // a line too noisy
    CHECK_STR(upload(5000, 333, &sum), "radio_refused");
    CHECK(boot.bad == 10);

    // Given up half way, and done again.
    memset(&boot, 0, sizeof(boot));
    zb_xmodem_t x;
    CHECK(!zb_xmodem_begin(&x, &PORT));
    CHECK(!zb_xmodem_write(&x, h, sizeof(h)));
    zb_xmodem_cancel(&x);
    CHECK(!boot.running && boot.on);
    CHECK_STR(zb_xmodem_write(&x, h, sizeof(h)), "radio_refused");
    CHECK(!upload(3000, 512, &sum) && boot.sum == sum);

    dead = true;
    const uint32_t from = now;
    resets = 0;
    CHECK_STR(zb_xmodem_begin(&x, &PORT), "no_bootloader");
    CHECK(resets == 1 && now - from < 10000);
    return report("test_zb_xmodem");
}
