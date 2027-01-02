// SPDX-License-Identifier: GPL-3.0-or-later
//
// What Home Assistant is told and when, against a server that remembers. What
// it makes of the messages is looked at by test/emulator/ha_entities.py, which reads
// what this one writes with --dump.

#include <stdlib.h>

#define CONFIG_NB_BOARD_MODEL "ZB-GW03"
#include "check.h"
#include "nb_ha.c"

#define KEPT 400
static struct {
    char *topic, *text;
} kept[KEPT];
static int n_kept, sent, refuse, events, configs;
static size_t longest;
static char last_event[200], last_topic[ZB_HA_TOPIC];
static uint32_t now = 5000, session_no = 1;
static bool on = true, room = true;
static size_t space = 100000;
static nb_mqtt_state_t mqtt = NB_MQTT_CONNECTED;
static const char *host = "Hall.local", *resting;
static zb_radio_state_t radio = ZB_RADIO_ONLINE;
static zb_dev_t *devices_list, *sensors_list[8];
static int n_sensors;
static const zb_dev_t *dark;
static bool routed;
static char told[300];
static const char *answer;
static FILE *dump;

uint32_t bridge_ms(void) { return now; }
const char *bridge_resting(void) { return resting; }
bool circuits_dark(const zb_dev_t *d) { return d == dark; }
zb_dev_t *zb_net_devices(void) { return devices_list; }
zb_radio_state_t zb_net_state(void) { return radio; }
int sensors_count(void) { return n_sensors; }
zb_dev_t *sensors_at(int i) { return i < n_sensors ? sensors_list[i] : NULL; }
uint32_t nb_mqtt_session(void) { return mqtt == NB_MQTT_CONNECTED ? session_no : 0; }
nb_mqtt_state_t nb_mqtt_state(void) { return mqtt; }
bool nb_mqtt_room(size_t bytes) { return room && bytes <= space; }
bool nb_mqtt_ha(void) { return on; }
void nb_mqtt_topic(char *out, size_t len) { snprintf(out, len, "nami_7F3A"); }
const char *nb_net_bridge_id(void) { return "7F3A"; }
void nb_net_hostname(char *out, size_t len) { snprintf(out, len, "%s", host); }
const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t D = {"0.11.0"};
    return &D;
}
bool zb_net_routed(const zb_target_t *t) { (void)t; return routed; }

zb_dev_t *zb_net_by_ieee(const uint8_t ieee[8])
{
    zb_dev_t *d = devices_list;
    while (d && memcmp(d->ieee, ieee, 8)) {
        d = d->next;
    }
    return d;
}

zb_dev_t *sensors_by_ieee(const uint8_t ieee[8])
{
    for (int i = 0; i < n_sensors; i++) {
        if (!memcmp(sensors_list[i]->ieee, ieee, 8)) {
            return sensors_list[i];
        }
    }
    return NULL;
}

const char *zb_net_command(const zb_target_t *t, const char *name, const uint32_t v[3], int n)
{
    size_t at = strlen(told);
    at += (size_t)snprintf(told + at, sizeof(told) - at, "%s%s@%u", at ? " " : "", name, t->ep);
    for (int i = 0; i < n; i++) {
        at += (size_t)snprintf(told + at, sizeof(told) - at, i ? ",%u" : "=%u", (unsigned)v[i]);
    }
    return answer;
}

// As a server does: an empty one is taken off, and only retained ones are kept.
bool nb_mqtt_publish_raw(const char *topic, const char *payload, bool retain)
{
    if (refuse) {
        refuse--;
        return false;
    }
    sent++;
    const size_t len = strlen(payload);
    longest = len > longest ? len : longest;
    configs += *payload && strstr(topic, "/config") != NULL;
    if (dump && *payload) {
        fprintf(dump, "%s\t%d\t%s\n", topic, retain, payload);
    }
    if (!retain) {
        events++;
        snprintf(last_event, sizeof(last_event), "%s", payload);
        snprintf(last_topic, sizeof(last_topic), "%s", topic);
        return true;
    }
    int i = 0;
    while (i < n_kept && strcmp(kept[i].topic, topic)) {
        i++;
    }
    if (i < n_kept) {
        free(kept[i].topic);
        free(kept[i].text);
        kept[i] = kept[--n_kept];
    }
    if (*payload && n_kept < KEPT) {
        kept[n_kept].topic = strdup(topic);
        kept[n_kept++].text = strdup(payload);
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
    return "nothing";
}

#define OF(d, leaf) (zb_ha_topic(topic_of, "7F3A", d, leaf), at(topic_of))
static char topic_of[ZB_HA_TOPIC];

static void ticks(int n)
{
    while (n--) {
        now += 25;
        ha_tick();
    }
}

static zb_dev_t *device(uint8_t id, const char *name, const char *model)
{
    const uint8_t ieee[8] = {id, 0x20, 0x30, 0x40, 0x50, 0x4B, 0x12, 0x00};
    zb_dev_t *d = zb_dev_new(ieee);
    d->node = (uint16_t)(0x1A00 + id);
    d->ready = true;
    d->type = ZB_TYPE_ROUTER;
    d->name = name ? strdup(name) : NULL;
    snprintf(d->model, sizeof(d->model), "%s", model);
    snprintf(d->manuf, sizeof(d->manuf), "Maker");
    return d;
}

static zb_ep_t *ep(zb_dev_t *d, uint8_t id, uint16_t dev, const char *in, const char *out)
{
    zb_ep_t *e = zb_dev_add_ep(d, id);
    uint16_t list[2][8];
    uint8_t n[2] = {0, 0};
    const char *from[] = {in, out};
    for (int i = 0; i < 2; i++) {
        for (const char *p = from[i]; p && *p; p += strcspn(p, " "), p += strspn(p, " ")) {
            list[i][n[i]++] = (uint16_t)strtoul(p, NULL, 16);
        }
    }
    e->profile = 0x0104;
    e->device = dev;
    zb_ep_set_clusters(e, list[0], n[0], list[1], n[1]);
    return e;
}

static zb_dev_t *in_net(zb_dev_t *d)
{
    d->next = devices_list;
    devices_list = d;
    return d;
}

static void out_of_net(zb_dev_t *d)
{
    zb_dev_t **p = &devices_list;
    while (*p != d) {
        p = &(*p)->next;
    }
    *p = d->next;
    ha_gone(d);
    zb_dev_free(d);
}

static void says(zb_dev_t *d, uint8_t id, const char *json)
{
    cJSON *v = cJSON_Parse(json);
    CHECK(v);
    zb_dev_keep(d, id, v);
    cJSON_Delete(v);
    d->rev++;
}

static cJSON *config(const zb_dev_t *d)
{
    return cJSON_Parse(OF(d, "config"));
}

static const cJSON *in(const cJSON *o, const char *a, const char *b)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(o, "cmps"), a);
    return b ? cJSON_GetObjectItemCaseSensitive(v, b) : v;
}

static const char *text(const cJSON *v)
{
    return cJSON_IsString(v) ? v->valuestring : cJSON_IsNull(v) ? "null" : "nothing";
}

static zb_dev_t *lamp, *gang, *plug, *remote, *blind, *meter, *door, *lock_, *scale, *pad;

static void home(void)
{
    lamp = in_net(device(1, "Kitchen \"lamp\" 燈", "TS0505B"));
    ep(lamp, 1, 269, "0 3 4 5 6 8 300", "19");
    gang = in_net(device(2, "Hall", "TS0003"));
    ep(gang, 1, 256, "0 6", "");
    ep(gang, 2, 256, "6", "")->name = strdup("Porch");
    ep(gang, 3, 256, "6", "");
    ep(gang, 242, 97, "", "21")->profile = 0xA1E0;
    plug = in_net(device(3, NULL, "TS011F"));
    ep(plug, 1, 81, "0 6 702 B04", "");
    remote = in_net(device(4, "Remote", "TS0044"));
    remote->sleepy = true;
    remote->battery = 81;
    for (uint8_t i = 1; i <= 4; i++) {
        ep(remote, i, 0, "1 6", "6 8");
    }
    blind = in_net(device(5, "Blind", "TS130F"));
    ep(blind, 1, 514, "0 102", "");
    meter = in_net(device(6, "Bath", "SNZB-02"));
    meter->sleepy = true;
    ep(meter, 1, 770, "0 1 402 405", "");
    door = in_net(device(7, "Door", "SNZB-04"));
    door->sleepy = true;
    door->zone_type = 21;
    ep(door, 1, 1026, "0 1 500", "");
    lock_ = in_net(device(8, "Lock", "Lock-1"));
    ep(lock_, 1, 10, "0 101", "");
    scale = device(9, "Scale", "XMTZC05HM");
    scale->ble = true;
    scale->node = 0xFFFF;
    ep(scale, 1, 0, "", "")->profile = 0;
    sensors_list[n_sensors++] = scale;
    pad = in_net(device(10, "Desk", "TS1002")); // one endpoint, eight keys
    pad->sleepy = true;
    snprintf(pad->manuf, sizeof(pad->manuf), "_TZ3000_jhqcsfp3");
    ep(pad, 1, 261, "1 3 4 0", "5 6 8 300");
    zb_dev_shape_keys(pad);
    zb_dev_ep(pad, 5)->name = strdup("Reading");
}

static void what_there_is(void)
{
    ticks(60);
    CHECK(n_kept > 20);
    CHECK(longest < 8000);
    cJSON *o = cJSON_Parse(OF(NULL, "config"));
    CHECK_STR(text(in(o, "zigbee", "p")), "binary_sensor");
    CHECK_STR(text(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "dev"), "name")), "Hall");
    CHECK_STR(text(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "dev"), "cu")), "http://Hall.local");
    cJSON_Delete(o);
    CHECK_STR(OF(NULL, "availability"), "online");
    CHECK_STR(OF(lamp, "availability"), "online");

    o = config(lamp);
    CHECK_STR(text(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "dev"), "name")), "Kitchen \"lamp\" 燈");
    CHECK_STR(text(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "dev"), "via_device")), "nami_7F3A");
    CHECK_STR(text(in(o, "1", "p")), "light");
    CHECK_STR(text(in(o, "1", "name")), "null");
    CHECK_STR(text(in(o, "1", "uniq_id")), "nami_7F3A_00124B5040302001_1");
    CHECK_STR(text(in(o, "1", "cmd_t")), "cmnd/nami_7F3A/00124B5040302001_1");
    CHECK(cJSON_GetArraySize(in(o, "1", "sup_clrm")) == 3);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "avty")) == 3);
    cJSON_Delete(o);
    CHECK_STR(OF(lamp, "1"), "{\"state\":null}");

    // Of several keys each has its name or its place.
    o = config(gang);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "cmps")) == 3);
    CHECK_STR(text(in(o, "1", "name")), "Key 1");
    CHECK_STR(text(in(o, "2", "name")), "Porch");
    CHECK_STR(text(in(o, "3", "name")), "Key 3");
    CHECK_STR(text(in(o, "3", "p")), "switch");
    CHECK_STR(text(in(o, "3", "dev_cla")), "nothing");
    CHECK_STR(OF(gang, "242"), "nothing");
    cJSON_Delete(o);

    o = config(plug);
    CHECK_STR(text(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "dev"), "name")), "TS011F 1A03");
    CHECK_STR(text(in(o, "1", "dev_cla")), "outlet");
    CHECK(!in(o, "1_ActivePower", NULL)); // until it says how much
    cJSON_Delete(o);

    o = config(remote);
    CHECK_STR(text(in(o, "4", "p")), "event");
    CHECK_STR(text(in(o, "4", "stat_t")), "homeassistant/device/nami_7F3A_00124B5040302004/4/event");
    CHECK_STR(text(in(o, "1_Battery", "dev_cla")), "battery");
    CHECK(!in(o, "2_Battery", NULL));
    cJSON_Delete(o);
    CHECK_STR(OF(remote, "1"), "{\"Battery\":81}");
    CHECK_STR(OF(remote, "2"), "nothing");

    // So it is with keys that all speak from one endpoint.
    o = config(pad);
    for (int i = 1; i <= 8; i++) {
        const char id[] = {(char)('0' + i), 0};
        char name[20];
        snprintf(name, sizeof(name), "Key %d", i);
        CHECK_STR(text(in(o, id, "p")), "event");
        CHECK_STR(text(in(o, id, "name")), i == 5 ? "Reading" : name);
    }
    CHECK(in(o, "1_Battery", NULL) && !in(o, "2_Battery", NULL) && cJSON_GetArraySize(cJSON_GetObjectItem(o, "cmps")) == 9);
    cJSON_Delete(o);

    // A sensor is there before it has measured anything.
    o = config(meter);
    CHECK_STR(text(in(o, "1_Temperature", "unit_of_meas")), "°C");
    CHECK_STR(text(in(o, "1_Humidity", "name")), "nothing");
    CHECK_STR(text(in(o, "1_Battery", "ent_cat")), "diagnostic");
    cJSON_Delete(o);
    CHECK_STR(OF(meter, "1"), "{}");
    o = config(door);
    CHECK_STR(text(in(o, "1_Contact", "dev_cla")), "door");
    CHECK(!in(o, "1_Occupancy", NULL));
    cJSON_Delete(o);

    // Bluetooth's don't need Zigbee.
    CHECK_STR(OF(scale, "config"), "nothing"); // nor is it anything until it says something
    says(scale, 1, "{\"Weight\":61.35}");
    ticks(5);
    o = config(scale);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "avty")) == 2);
    CHECK_STR(text(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "dev"), "name")), "Scale");
    cJSON_Delete(o);
    CHECK_STR(OF(scale, "1"), "{\"Weight\":61.35}");
}

static void how_it_is(void)
{
    const int before = configs;
    says(lamp, 1, "{\"Power\":1,\"Dimmer\":127,\"ColorMode\":2,\"CT\":250,\"Hue\":127,\"Sat\":254,\"X\":20000,\"Y\":20000}");
    ticks(3);
    CHECK_STR(OF(lamp, "1"), "{\"state\":\"ON\",\"brightness\":127,\"color_mode\":\"color_temp\",\"color_temp\":250}");
    says(lamp, 1, "{\"ColorMode\":0}");
    ticks(3);
    CHECK_STR(OF(lamp, "1"), "{\"state\":\"ON\",\"brightness\":127,\"color_mode\":\"hs\",\"color\":{\"h\":180,\"s\":100}}");
    says(lamp, 1, "{\"ColorMode\":1,\"Power\":0}");
    ticks(3);
    CHECK_STR(OF(lamp, "1"), "{\"state\":\"OFF\",\"brightness\":127,\"color_mode\":\"xy\",\"color\":{\"x\":0.3052,\"y\":0.3052}}");
    says(gang, 2, "{\"Power\":1}");
    says(blind, 1, "{\"CurrentPositionLiftPercentage\":30}");
    says(meter, 1, "{\"Temperature\":21.57,\"Humidity\":60.1}");
    meter->battery = 55;
    says(door, 1, "{\"Contact\":1}");
    says(lock_, 1, "{\"LockState\":2}");
    ticks(8);
    CHECK_STR(OF(gang, "2"), "{\"state\":\"ON\"}");
    CHECK_STR(OF(gang, "1"), "{\"state\":null}");
    CHECK_STR(OF(blind, "1"), "{\"position\":70}");
    CHECK_STR(OF(meter, "1"), "{\"Temperature\":21.57,\"Humidity\":60.1,\"Battery\":55}");
    CHECK_STR(OF(door, "1"), "{\"Contact\":1}");
    CHECK_STR(OF(lock_, "1"), "{\"LockState\":1}");
    says(lock_, 1, "{\"LockState\":1}");
    says(blind, 1, "{\"CurrentPositionLiftPercentage\":255}"); // it doesn't know
    ticks(5);
    CHECK_STR(OF(lock_, "1"), "{\"LockState\":0}");
    CHECK_STR(OF(blind, "1"), "{}");
    CHECK(configs == before);

    // Nothing new isn't told: devices repeat themselves all day.
    const int was = sent;
    says(gang, 2, "{\"Power\":1}");
    gang->rev++;
    ticks(5);
    CHECK(sent == was);
    // More of it than before: it is announced anew, then told.
    says(plug, 1, "{\"Power\":1,\"ActivePower\":12.5,\"RMSVoltage\":111}");
    ticks(3);
    CHECK(configs == before + 1);
    cJSON *o = config(plug);
    CHECK_STR(text(in(o, "1_ActivePower", "stat_cla")), "measurement");
    CHECK_STR(text(in(o, "1_ActivePower", "val_tpl")), "{{ value_json.ActivePower | default('') }}");
    cJSON_Delete(o);
    CHECK_STR(OF(plug, "1"), "{\"state\":\"ON\",\"ActivePower\":12.5,\"RMSVoltage\":111}");
    // Not said yet, not a number, text: nothing of it goes out.
    says(plug, 1, "{\"Power\":\"on\",\"ActivePower\":null}");
    ticks(3);
    CHECK_STR(OF(plug, "1"), "{\"state\":null,\"RMSVoltage\":111}");
}

static void reachable(void)
{
    gang->failed = true;
    gang->rev++;
    remote->failed = true;
    remote->rev++;
    ticks(3);
    CHECK_STR(OF(gang, "availability"), "offline");
    CHECK_STR(OF(remote, "availability"), "online"); // asleep, as ever
    // Its wall switch has cut it off: off, and it can be switched on.
    says(lamp, 1, "{\"Power\":1}");
    lamp->failed = true;
    dark = lamp;
    lamp->rev++;
    ticks(3);
    CHECK_STR(OF(lamp, "availability"), "online");
    CHECK(strstr(OF(lamp, "1"), "\"state\":\"OFF\""));
    dark = NULL;
    lamp->failed = gang->failed = remote->failed = false;
    lamp->rev++, gang->rev++;
    radio = ZB_RADIO_OFF;
    ticks(3);
    CHECK_STR(OF(NULL, "availability"), "offline");
    CHECK_STR(OF(gang, "availability"), "online");
    radio = ZB_RADIO_ONLINE;
    ticks(3);
    CHECK_STR(OF(NULL, "availability"), "online");
}

static void names_change(void)
{
    const int before = configs;
    free(gang->name);
    gang->name = strdup("Stairs");
    gang->rev++;
    ticks(3);
    cJSON *o = config(gang);
    CHECK_STR(text(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "dev"), "name")), "Stairs");
    CHECK_STR(text(in(o, "1", "uniq_id")), "nami_7F3A_00124B5040302002_1"); // the same as ever
    cJSON_Delete(o);
    // A named device's address may change without anybody noticing.
    gang->node = 0x7777;
    gang->rev++;
    ticks(3);
    CHECK(configs == before + 1);
    host = "Attic.local";
    ticks(3);
    CHECK(configs == before + 1);
    now += 6000;
    ticks(3);
    CHECK(configs == before + 2);
    CHECK(strstr(OF(NULL, "config"), "http://Attic.local"));
}

static void presses(void)
{
    events = 0;
    ha_press(remote, 3, "double", -1);
    CHECK_STR(last_topic, "homeassistant/device/nami_7F3A_00124B5040302004/3/event");
    CHECK_STR(last_event, "{\"event_type\":\"double\"}");
    ha_press(remote, 1, "turn_up", 26);
    CHECK_STR(last_event, "{\"event_type\":\"turn_up\",\"amount\":26}");
    CHECK(events == 2);
    ha_press(pad, 8, "single", -1);
    CHECK_STR(last_topic, "homeassistant/device/nami_7F3A_00124B504030200A/8/event");
    events = 2;
    ha_press(remote, 9, "single", -1);      // no such key
    ha_press(remote, 1, "something", -1);   // Home Assistant would refuse it
    ha_press(remote, 1, "sin\"gle", -1);
    ha_press(gang, 1, "on", -1);            // its switch tells
    CHECK(events == 2);
    remote->ready = false; // paired again: known all the same
    ha_press(remote, 1, "single", -1);
    CHECK(events == 3);
    remote->ready = true;
}

static const char *tell_it(const char *command, const char *payload)
{
    const char *why = "not one of ours";
    told[0] = 0;
    ha_command(command, payload, &why);
    return why;
}

#define TOLD(command, payload, want)               \
    do {                                           \
        CHECK(!tell_it(command, payload));         \
        CHECK_STR(told, want);                     \
    } while (0)

static void commands(void)
{
    static const char L[] = "00124B5040302001_1";
    says(lamp, 1, "{\"Power\":0}");
    TOLD("00124B5040302002_2", "ON", "Power@2=1");
    TOLD("00124b5040302002_3", "OFF", "Power@3=0");
    TOLD("00124B5040302005_1", "OPEN", "ShutterOpen@1");
    TOLD("00124B5040302005_1", "CLOSE", "ShutterClose@1");
    TOLD("00124B5040302005_1", "STOP", "ShutterStop@1");
    TOLD("00124B5040302005_1", "30", "ShutterLift@1=70");
    TOLD("00124B5040302005_1", "1e99", "ShutterLift@1=0");
    TOLD(L, "{\"state\":\"ON\"}", "Power@1=1");
    TOLD(L, "{\"state\":\"OFF\"}", "Power@1=0");
    TOLD(L, "{\"state\":\"ON\",\"brightness\":100}", "Dimmer@1=100");
    TOLD(L, "{\"state\":\"ON\",\"brightness\":0}", "Dimmer@1=1"); // on is on
    TOLD(L, "{\"state\":\"ON\",\"color_temp\":300}", "Power@1=1 CT@1=300");
    TOLD(L, "{\"state\":\"ON\",\"color\":{\"h\":180,\"s\":100}}", "Power@1=1 HueSat@1=127,254");
    says(lamp, 1, "{\"Power\":1}");
    TOLD(L, "{\"state\":\"ON\",\"color\":{\"h\":360,\"s\":50}}", "HueSat@1=254,127");
    TOLD(L, "{\"state\":\"ON\",\"color\":{\"x\":0.5,\"y\":0.25}}", "Color@1=32768,16384");
    TOLD(L, "{\"state\":\"ON\",\"brightness\":254,\"color_temp\":153}", "Dimmer@1=254 CT@1=153");
    routed = true; // its last word may be from before its power went
    TOLD(L, "{\"state\":\"ON\",\"color_temp\":300}", "Power@1=1 CT@1=300");
    TOLD(L, "{\"state\":\"ON\",\"brightness\":60,\"color_temp\":300}", "Power@1=1 Dimmer@1=60 CT@1=300");
    routed = false;
    answer = "offline"; // the first one's is enough, and no more is sent
    CHECK_STR(tell_it(L, "{\"state\":\"ON\",\"brightness\":9,\"color_temp\":300}"), "offline");
    CHECK_STR(told, "Dimmer@1=9");
    answer = NULL;
    static const char *const BAD[] = {"", "on", "{", "[]", "{}", "{\"state\":1}", "{\"state\":\"\"}", "null", "\"ON\"", "true"};
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        CHECK_STR(tell_it(L, BAD[i]), "value");
        CHECK_STR(told, "");
    }
    CHECK_STR(tell_it("00124B5040302001_7", "ON"), "no_endpoint");
    CHECK_STR(tell_it("00124B5040302099_1", "ON"), "no_device");
    static const char *const OTHERS[] = {"", "Event", "ZbSend", "00124B5040302001", "00124B5040302001_", "00124B5040302001_0", "00124B5040302001_241",
                                         "00124B5040302001_1x", "00124B5040302001_1234", "0x124B5040302001_1", "00124B504030200Z_1"};
    for (size_t i = 0; i < sizeof(OTHERS) / sizeof(OTHERS[0]); i++) {
        CHECK_STR(tell_it(OTHERS[i], "ON"), "not one of ours");
    }
}

// Everything goes out again for a new connection, but never more than there is
// room for, and nothing twice when it failed.
static void server_goes(void)
{
    const int all = n_kept;
    for (int i = 0; i < n_kept; i++) {
        free(kept[i].topic);
        free(kept[i].text);
    }
    n_kept = 0;
    mqtt = NB_MQTT_CONNECTING;
    says(gang, 1, "{\"Power\":1}");
    ticks(10);
    CHECK(!n_kept);
    mqtt = NB_MQTT_CONNECTED;
    session_no++;
    room = false;
    ticks(10);
    CHECK(!n_kept);
    room = true;
    ticks(1);
    CHECK(n_kept <= PER_TURN);
    refuse = 1;
    ticks(5);
    const int stuck = n_kept;
    ticks(10);
    CHECK(n_kept == stuck); // a second of quiet
    now += 1000;
    ticks(60);
    CHECK(n_kept == all);
    CHECK_STR(OF(gang, "1"), "{\"state\":\"ON\"}");
}

static void no_eps(zb_dev_t *d)
{
    for (int i = d->n_ep - 1; i >= 0; i--) {
        zb_dev_forget_ep(d, i);
    }
}

static void things_go(void)
{
    // One that is paired anew keeps what it was until it has said what it is.
    const char *was = strdup(OF(gang, "config"));
    gang->ready = false;
    no_eps(gang);
    gang->rev++;
    ticks(5);
    CHECK_STR(OF(gang, "config"), was);
    free((char *)was);
    ep(gang, 1, 256, "0 6", "");
    gang->ready = true;
    gang->rev++;
    ticks(8);
    cJSON *o = config(gang);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "cmps")) == 1);
    cJSON_Delete(o);
    CHECK_STR(OF(gang, "3"), "nothing");
    CHECK_STR(OF(gang, "1"), "{\"state\":null}");

    // Removed while the server is away: taken from there when it is back.
    const char *leaves[] = {"config", "availability", "1", "2", "3"};
    mqtt = NB_MQTT_CONNECTING;
    out_of_net(gang);
    uint8_t ieee[8] = {2, 0x20, 0x30, 0x40, 0x50, 0x4B, 0x12, 0x00};
    zb_dev_t *ghost = zb_dev_new(ieee);
    ticks(5);
    CHECK(strcmp(OF(ghost, "config"), "nothing"));
    mqtt = NB_MQTT_CONNECTED;
    session_no++;
    ticks(60);
    for (int i = 0; i < 5; i++) {
        CHECK_STR(OF(ghost, leaves[i]), "nothing");
    }
    zb_dev_free(ghost);
    CHECK(!s.gone);

    // Switched off, all of it goes, and nothing comes after it.
    on = false;
    session_no++;
    ticks(100);
    CHECK(n_kept == 0);
    const int quiet = sent;
    says(lamp, 1, "{\"Dimmer\":50}");
    ha_press(remote, 1, "single", -1);
    ticks(10);
    CHECK(sent == quiet);
    out_of_net(door);
    CHECK(!s.gone);
    on = true;
    session_no++;
    ticks(100);
    CHECK(strcmp(OF(lamp, "config"), "nothing"));
    CHECK(strstr(OF(lamp, "1"), "\"brightness\":50"));
}

static int about(const zb_dev_t *d)
{
    char start[ZB_HA_TOPIC];
    int n = 0;
    zb_ha_topic(start, "7F3A", d, "");
    for (int i = 0; i < n_kept; i++) {
        n += !strncmp(kept[i].topic, start, strlen(start));
    }
    return n;
}

// After the power was cut the file has older values than the server.
static void older_values(void)
{
    says(meter, 1, "{\"Temperature\":21.5,\"Humidity\":50}");
    says(blind, 1, "{\"CurrentPositionLiftPercentage\":30}");
    says(lamp, 1, "{\"Power\":1,\"Dimmer\":70}");
    says(scale, 1, "{\"Weight\":80}");
    ticks(60);
    const int all = n_kept;
    // The bridge starts anew and has these from its file.
    zb_dev_t *const D[] = {meter, blind, lamp, scale};
    says(meter, 1, "{\"Temperature\":19,\"Humidity\":40}");
    says(blind, 1, "{\"CurrentPositionLiftPercentage\":100}");
    says(lamp, 1, "{\"Power\":0,\"Dimmer\":10}");
    says(scale, 1, "{\"Weight\":70}");
    for (int i = 0; i < 4; i++) {
        cJSON *o = zb_dev_json(D[i], true); // a copy still knows
        cJSON_Delete(o);
        zb_ha_stale(D[i]);
    }
    session_no++;
    ticks(100);
    CHECK(n_kept == all);
    CHECK_STR(OF(meter, "1"), "{\"Temperature\":21.5,\"Humidity\":50,\"Battery\":55}");
    CHECK_STR(OF(blind, "1"), "{\"position\":70}");
    CHECK(strstr(OF(lamp, "1"), "\"ON\",\"brightness\":70"));
    CHECK_STR(OF(scale, "1"), "{\"Weight\":80}");
    // Whatever it says from now on counts, and only that.
    says(meter, 1, "{\"Humidity\":41}");
    says(lamp, 1, "{\"Dimmer\":11}");
    ticks(20);
    CHECK_STR(OF(meter, "1"), "{\"Humidity\":41,\"Battery\":55}");
    CHECK(strstr(OF(lamp, "1"), "\"ON\",\"brightness\":70")); // without its power there is nothing to tell
    dark = lamp;
    lamp->rev++;
    ticks(10);
    CHECK_STR(OF(lamp, "1"), "{\"state\":\"OFF\",\"brightness\":11}");
    dark = NULL;
    says(lamp, 1, "{\"Power\":1}");
    says(meter, 1, "{\"Temperature\":22}");
    ticks(20);
    CHECK_STR(OF(lamp, "1"), "{\"state\":\"ON\",\"brightness\":11}");
    CHECK_STR(OF(meter, "1"), "{\"Temperature\":22,\"Humidity\":41,\"Battery\":55}");
}

// One that is too large for the memory there is doesn't keep the others waiting.
static void little_room(void)
{
    on = false;
    ticks(100);
    CHECK(!n_kept);
    on = true;
    space = LITTLE_BYTES + 3 * PART_BYTES;
    CHECK(zb_ha_parts(remote) == 5 && zb_ha_parts(meter) <= 3);
    ticks(100);
    CHECK(about(remote) == 0 && about(meter) == 3 && about(lamp) == 3);
    // Its presses are told all the same: the server may have it from before.
    events = 0;
    ha_press(remote, 1, "single", -1);
    CHECK(events == 1);
    says(meter, 1, "{\"Temperature\":23}");
    ticks(5);
    CHECK(strstr(OF(meter, "1"), ":23,"));
    space = 0; // not even for the bridge itself
    session_no++;
    says(meter, 1, "{\"Temperature\":24}");
    ticks(50);
    CHECK(strstr(OF(meter, "1"), ":23,"));
    space = 100000;
    now += NO_ROOM_MS;
    ticks(100);
    CHECK(about(remote) == 3 && strstr(OF(meter, "1"), ":24,"));
}

static void broken_ones(void)
{
    // Asked anew what it is, it doesn't answer, and somebody removes it.
    zb_dev_t *d = in_net(device(20, "Broken", "TS0002"));
    ep(d, 1, 256, "0 6", "");
    ep(d, 2, 256, "6", "");
    ticks(20);
    CHECK(about(d) == 4);
    const int before = n_kept;
    d->ready = false;
    no_eps(d);
    d->rev++;
    ticks(5);
    CHECK(n_kept == before);
    out_of_net(d);
    ticks(20);
    CHECK(n_kept == before - 4);

    // Nothing is left of what it had.
    d = in_net(device(21, "Odd", "TS0001"));
    ep(d, 1, 256, "0 6", "");
    ticks(20);
    CHECK(n_kept == before - 1);
    no_eps(d);
    ep(d, 1, 256, "0", "");
    d->rev++;
    ticks(20);
    CHECK(n_kept == before - 4);
    out_of_net(d);
    ticks(20);

    // Switched off right after a start, before anything was told.
    const int all = n_kept;
    for (zb_dev_t *x = devices_list; x; x = x->next) {
        memset(&x->ha, 0, sizeof(x->ha));
    }
    memset(&scale->ha, 0, sizeof(scale->ha));
    memset(&s, 0, sizeof(s));
    s.online = s.wanted = -1;
    mqtt = NB_MQTT_CONNECTING;
    ticks(3);
    CHECK(n_kept == all);
    on = false;
    ticks(3);
    mqtt = NB_MQTT_CONNECTED;
    session_no++;
    ticks(100);
    CHECK(!n_kept);
    CHECK(!s.on && !s.gone);
    const int quiet = sent;
    ticks(100);
    CHECK(sent == quiet);
    on = true;
    ticks(100);
    CHECK(n_kept == all);
    // Off and on at once: all of it is there.
    on = false;
    ticks(3);
    on = true;
    ticks(200);
    CHECK(n_kept == all);
    // All settings are erased.
    ha_leave();
    ticks(100);
    CHECK(!n_kept);
    ha_press(remote, 1, "single", -1);
    CHECK(!n_kept);
    s.leaves = false;
    ticks(100);
    CHECK(n_kept == all);
}

// A device may say anything, and whatever becomes of it has to be JSON.
static void anything(void)
{
    static const char *const ATTR[] = {"Power", "Dimmer", "CT", "Hue", "Sat", "X", "Y", "ColorMode", "CurrentPositionLiftPercentage", "LockState", "Contact",
                                       "Temperature", "ActivePower", "Weight"};
    static const double ODD[] = {-1, 0, 1, 2, 254, 255, 65535, 1e300, -1e300, 0.1, 4294967296.0};
    for (int round = 0; round < 3000; round++) {
        zb_dev_t *d = round % 3 ? round % 3 == 1 ? lamp : blind : lock_;
        cJSON *v = cJSON_CreateObject();
        for (int i = 0; i < 4; i++) {
            const char *a = ATTR[(unsigned)rand() % (sizeof(ATTR) / sizeof(ATTR[0]))];
            cJSON_DeleteItemFromObject(v, a);
            switch (rand() % 5) {
            case 0:
                cJSON_AddStringToObject(v, a, "\x01\"}");
                break;
            case 1:
                cJSON_AddBoolToObject(v, a, rand() & 1);
                break;
            default:
                cJSON_AddNumberToObject(v, a, ODD[(unsigned)rand() % (sizeof(ODD) / sizeof(ODD[0]))]);
            }
        }
        zb_dev_keep(d, 1, v);
        cJSON_Delete(v);
        d->rev++;
        ticks(4);
        cJSON *o = cJSON_Parse(OF(d, "1"));
        CHECK(cJSON_IsObject(o));
        cJSON_Delete(o);
    }
    static const char SEED[] = "{\"state\":\"ON\",\"brightness\":100,\"color\":{\"h\":180,\"s\":100,\"x\":0.3},\"color_temp\":300}";
    for (int round = 0; round < 20000; round++) {
        char t[sizeof(SEED)];
        memcpy(t, SEED, sizeof(t));
        for (int i = rand() % 4; i >= 0; i--) {
            t[(unsigned)rand() % (sizeof(t) - 1)] = (char)(1 + rand() % 255);
        }
        tell_it("00124B5040302001_1", t);
    }
}

int main(int argc, char **argv)
{
    dump = argc > 2 && !strcmp(argv[1], "--dump") ? fopen(argv[2], "w") : NULL;
    home();
    what_there_is();
    how_it_is();
    reachable();
    names_change();
    presses();
    commands();
    if (dump) {
        fclose(dump);
        dump = NULL;
    }
    server_goes();
    things_go();
    older_values();
    little_room();
    broken_ones();
    anything();
    return report("ha");
}
