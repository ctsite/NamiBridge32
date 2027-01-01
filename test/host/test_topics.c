// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which values are sent alone, and what becomes of them on the MQTT server
// when a device gets another name, also while nothing can be sent.

#include <stdlib.h>

#include "check.h"
#include "nb_topics.c"

static struct {
    char topic[96], text[96];
    bool retain;
} kept[64];
static int n_kept, tries;
static bool full;
static uint32_t now;
static zb_dev_t *devices;

uint32_t bridge_ms(void) { return now; }
zb_dev_t *zb_net_devices(void) { return devices; }
int sensors_count(void) { return 0; }
zb_dev_t *sensors_at(int i) { (void)i; return NULL; }

// A server that remembers what is retained.
bool nb_mqtt_publish(const char *prefix, const char *leaf, const char *text, bool retain)
{
    CHECK_STR(prefix, "tele");
    tries++;
    if (full) {
        return false;
    }
    int i = 0;
    while (i < n_kept && strcmp(kept[i].topic, leaf)) {
        i++;
    }
    if (retain) {
        snprintf(kept[i].topic, sizeof(kept[i].topic), "%s", leaf);
        snprintf(kept[i].text, sizeof(kept[i].text), "%s", text);
        n_kept += i == n_kept;
    }
    return true;
}

static const char *at(const char *topic)
{
    for (int i = 0; i < n_kept; i++) {
        if (!strcmp(kept[i].topic, topic)) {
            return kept[i].text;
        }
    }
    return "never told";
}

static zb_dev_t *sensor(const char *name)
{
    static uint8_t ieee[8] = {1};
    ieee[0]++;
    zb_dev_t *d = zb_dev_new(ieee);
    d->node = 0x1A00 + ieee[0];
    d->name = strdup(name);
    zb_ep_t *e = zb_dev_add_ep(d, 1);
    e->values = e->values ? e->values : cJSON_CreateObject();
    d->next = devices;
    devices = d;
    return d;
}

static void says(zb_dev_t *d, const char *attr, double v)
{
    cJSON *values = d->ep[0].values;
    cJSON_DeleteItemFromObjectCaseSensitive(values, attr);
    cJSON_AddNumberToObject(values, attr, v);
    cJSON *one = cJSON_CreateObject();
    cJSON_AddNumberToObject(one, attr, v);
    topics_alone(d, one);
    cJSON_Delete(one);
}

static void rename_to(zb_dev_t *d, const char *name)
{
    topics_was_t was = topics_was(d);
    free(d->name);
    d->name = strdup(name);
    topics_now(&was, d);
}

int main(void)
{
    now = 5000;
    zb_dev_t *d = sensor("Attic");
    says(d, "Temperature", 21.5);
    CHECK_STR(at("Attic/Temperature"), "21.5");

    // Another name: nothing stays under the old one, the last value goes along.
    rename_to(d, "Loft");
    CHECK_STR(at("Attic/Temperature"), "");
    CHECK_STR(at("Loft/Temperature"), "21.5");

    // While there is no room it waits, and is tried once a second and not at
    // every turn of the bridge's task: each try is told in the log.
    full = true;
    tries = 0;
    rename_to(d, "Roof");
    CHECK(tries == 1);
    for (int i = 0; i < 500; i++) {
        now += 20;
        topics_tick();
    }
    CHECK(tries >= 9 && tries <= 11);
    CHECK_STR(at("Loft/Temperature"), "21.5");
    // What the device says meanwhile is newer than what waits.
    full = false;
    says(d, "Temperature", 19);
    CHECK_STR(at("Roof/Temperature"), "19");
    now += 1000;
    topics_tick();
    CHECK_STR(at("Loft/Temperature"), "");
    CHECK_STR(at("Roof/Temperature"), "19");
    tries = 0;
    now += 5000;
    topics_tick();
    CHECK(!tries && !s_due);

    // The clock starts again after 49.7 days.
    now = UINT32_MAX - 300;
    full = true;
    rename_to(d, "Den");
    for (int i = 0; i < 100; i++) {
        now += 20;
        topics_tick();
    }
    full = false;
    now += 1000;
    topics_tick();
    CHECK_STR(at("Roof/Temperature"), "");
    CHECK_STR(at("Den/Temperature"), "19");

    // Two of one name: what the other one still uses is left.
    zb_dev_t *twin = sensor("Den");
    says(twin, "Temperature", 18);
    rename_to(d, "Study");
    CHECK_STR(at("Den/Temperature"), "18");
    CHECK_STR(at("Study/Temperature"), "19");

    // So it is with keys of two remotes, whose messages go by the key's name.
    zb_dev_t *both[] = {sensor("Remote"), sensor("Pad")};
    for (int i = 0; i < 2; i++) {
        zb_name_set(&zb_dev_add_ep(both[i], 2)->name, "Evening");
        both[i]->mqtt = cJSON_Parse("{\"retain\":true}");
        topics_message(both[i], 2, i ? "pad" : "remote");
        CHECK_STR(at("Evening/SENSOR"), i ? "pad" : "remote");
    }
    topics_was_t was = topics_was(both[0]);
    zb_name_set(&zb_dev_ep(both[0], 2)->name, "Night");
    topics_now(&was, both[0]);
    CHECK_STR(at("Evening/SENSOR"), "pad");
    was = topics_was(both[1]);
    zb_name_set(&zb_dev_ep(both[1], 2)->name, NULL);
    topics_now(&was, both[1]);
    CHECK_STR(at("Evening/SENSOR"), "");

    while (devices) {
        zb_dev_t *next = devices->next;
        zb_dev_free(devices);
        devices = next;
    }
    printf("test_topics: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
