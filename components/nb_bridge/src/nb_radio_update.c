// SPDX-License-Identifier: GPL-3.0-or-later
//
// New firmware for the radio, straight from an upload into its bootloader:
// nothing is stored here on the way (docs/firmware-update.md).

#include "nb_bridge_i.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nb_board.h"
#include "zb_net.h"

// The radio's own bootloader decides what a file looks like and how it gets
// there; both ways have the same functions.
#ifdef USE_ZIGBEE_ZNP
#include "zb_bsl.h"
#define FORMAT "hex"
#define file_check(head, n, total) zb_hex_check(head, n, total)
#define boot_begin zb_bsl_begin
#define boot_write zb_bsl_write
#define boot_end zb_bsl_end
#define boot_cancel zb_bsl_cancel
static zb_bsl_t s_x;
#else
#include "zb_xmodem.h"
#define FORMAT "gbl"
#define file_check(head, n, total) zb_gbl_check(head, n, total, NB_RADIO_ANY_MAKER ? ZB_GBL_ZIGBEE : ZB_GBL_SIGNED)
#define boot_begin zb_xmodem_begin
#define boot_write zb_xmodem_write
#define boot_end zb_xmodem_end
#define boot_cancel zb_xmodem_cancel
static zb_xmodem_t s_x;
#endif

static const char *TAG = "radio";

static size_t s_done;

const char *nb_bridge_radio_format(void)
{
    return FORMAT;
}

const char *nb_bridge_radio_begin(const uint8_t *head, size_t n, size_t total)
{
    const char *why = file_check(head, n, total);
    if (why) {
        return why;
    }
    if (zb_net_held()) {
        return "busy";
    }
    nb_bridge_device_fw_drop(); // no device can fetch it meanwhile
    zb_net_hold(true, links_read); // a CC2652 is erased as a whole
    for (int i = 0; i < 300 && !zb_net_held(); i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (!zb_net_held()) {
        zb_net_hold(false, NULL);
        return "busy";
    }
    links_keep();
    ESP_LOGW(TAG, "Updating the radio's firmware: %u bytes", (unsigned)total);
    s_done = 0;
    why = boot_begin(&s_x, radio_port());
    if (why) {
        zb_net_hold(false, NULL);
    }
    return why;
}

const char *nb_bridge_radio_write(const uint8_t *data, size_t n)
{
    s_done += n;
    return boot_write(&s_x, data, n);
}

const char *nb_bridge_radio_end(bool complete)
{
    const char *why = NULL;
    if (complete) {
        why = boot_end(&s_x);
    } else {
        boot_cancel(&s_x);
    }
    if (complete && !why) {
        ESP_LOGW(TAG, "The radio took the new firmware");
    } else {
        ESP_LOGE(TAG, "The radio's update stopped after %u bytes; it waits in its bootloader for another try",
                 (unsigned)s_done);
    }
    zb_net_hold(false, NULL); // with a reset
    return why;
}
