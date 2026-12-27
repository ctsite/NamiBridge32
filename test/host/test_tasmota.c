// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading what Tasmota stored.

#include <string.h>

#include "check.h"
#include "nb_tasmota_text.h"

int main(void)
{
    static uint8_t t[TAS_SETTINGS_SIZE];
    static const char *const TEXTS[] = {"http://ota.example/x.bin", "cmnd", "stat", "tele", "Home", "", "secret1", "", "%s-%04d",
                                        "", "", "", "192.0.2.5", "DVES_%06X", "user", "secret2", "%prefix%/%topic%/", "gw"};
    t[2] = 0;
    t[3] = 0x10;
    size_t at = 0x17;
    for (size_t i = 0; i < sizeof(TEXTS) / sizeof(TEXTS[0]); i++) {
        strcpy((char *)t + at, TEXTS[i]);
        at += strlen(TEXTS[i]) + 1;
    }
    t[0xEFC] = 0x5B;
    t[0xEFD] = 0x07;
    CHECK(!strcmp(tas_text(t, sizeof(t), TAS_SSID1), "Home"));
    CHECK(!strcmp(tas_text(t, sizeof(t), TAS_SSID2), ""));
    CHECK(!strcmp(tas_text(t, sizeof(t), TAS_PASSWORD1), "secret1"));
    CHECK(!strcmp(tas_text(t, sizeof(t), TAS_MQTT_HOST), "192.0.2.5"));
    CHECK(!strcmp(tas_text(t, sizeof(t), TAS_MQTT_USER), "user"));
    CHECK(!strcmp(tas_text(t, sizeof(t), TAS_MQTT_PASSWORD), "secret2"));
    CHECK(!strcmp(tas_text(t, sizeof(t), TAS_MQTT_TOPIC), "gw"));
    CHECK(tas_mqtt_port(t, sizeof(t)) == 1883);
    // Not Tasmota's, or damaged.
    CHECK(!*tas_text(t, 100, TAS_SSID1) && !tas_mqtt_port(t, 100));
    memset(t + 0x17, 'x', 699);
    CHECK(!*tas_text(t, sizeof(t), 0) && !*tas_text(t, sizeof(t), TAS_SSID1));
    t[3] = 0;
    CHECK(!*tas_text(t, sizeof(t), 0));
    return report("test_tasmota");
}
