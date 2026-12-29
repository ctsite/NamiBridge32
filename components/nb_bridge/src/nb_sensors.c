// SPDX-License-Identifier: GPL-3.0-or-later
//
// Devices that aren't Zigbee's: Bluetooth's sensors and lamps, and lamps on the
// home's network, which need no Bluetooth. Then the sensors themselves. One that
// is kept is a device like those of the Zigbee network, with the clusters a
// Zigbee sensor of its kind would have, so names, triggers, MQTT and the page
// need nothing of their own for it. Its id is its address after four zeros.
// What else is heard waits in a short list for someone to keep it: the
// neighbours' sensors are heard too.

#include "nb_bridge_i.h"
#ifdef USE_OTHERS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "nb_ble.h"
#include "nb_board.h"
#include "nb_net.h"
#include "nb_radios.h"
#include "nb_settings.h"
#include "nb_settings_doc.h"

#define KEPT_MAX 32

#ifdef USE_BLUETOOTH
#define HEARD_MAX 12
#define HEARD_MS 180000         // then it is out of the list
#define TELL_EVERY_MS 30000     // readings that only drift
#define REPEAT_MS 2000          // of a press that has no number
#define VACANT_MS 90000         // after a sensor that never says that nobody is there
#define WEIGH_MS 60000          // the same weight again after this is another weighing
#define LOCKED_MS 600000        // heard, but not in a way it can read
#define SETTLED_MS 30000        // running this long, it didn't crash the bridge
// What must be free before it starts. An estimate: it takes about 25 KB, and
// web pages and TLS need the rest. To be measured on a board.
#define NEEDS_FREE (60 * 1024)
// An update takes some 25 KB for a while. With less than this it gets
// Bluetooth's memory; a restart follows anyway.
#define UPDATE_FREE (40 * 1024)
#define TRY "bt_try"            // set while that isn't known

static const char *TAG = "sensors";
#endif

typedef struct {
    zb_dev_t *d;
#ifdef USE_BLUETOOTH
    int16_t packet;
    const char *press;
    uint32_t press_ms, told_ms, seen_ms, weighed_ms;
    bool told, seen;            // seen: somebody, by one that doesn't say when they left
#ifdef USE_BLUETOOTH_KEYS
    ble_adv_t *locked;          // the last it said, when that can't be read
    uint32_t read_ms;
#endif
#endif
} kept_t;

#ifdef USE_BLUETOOTH
typedef struct {
    ble_adv_t a;                // readings gather: some send them one by one
    uint32_t ms;
} heard_t;
#endif

static struct {
    kept_t kept[KEPT_MAX];
    int n_kept;
#ifdef USE_BLUETOOTH
    heard_t *heard;             // while it listens: 3 KB
    int n_heard;
    QueueHandle_t q;
    bool on, wanted, released, failed, no_memory, settled;
    uint32_t start_ms;
#endif
} s;

// ---- The kept ones ----------------------------------------------------------------

zb_dev_t *sensors_at(int i)
{
    return i >= 0 && i < s.n_kept ? s.kept[i].d : NULL;
}

int sensors_count(void)
{
    return s.n_kept;
}

zb_dev_t *sensors_by_ieee(const uint8_t ieee[8])
{
    for (int i = 0; i < s.n_kept; i++) {
        if (!memcmp(s.kept[i].d->ieee, ieee, 8)) {
            return s.kept[i].d;
        }
    }
    return NULL;
}

zb_dev_t *sensors_find(const char *name, uint8_t *ep)
{
    uint8_t ieee[8];
    for (int i = 0; i < s.n_kept; i++) {
        zb_dev_t *d = s.kept[i].d;
        for (int k = -1; k < d->n_ep; k++) {
            const char *n = k < 0 ? d->name : d->ep[k].name;
            if (n && !strcasecmp(n, name)) {
                *ep = k < 0 ? 0 : d->ep[k].id;
                return d;
            }
        }
    }
    return zb_ieee_parse(ieee, name) ? sensors_by_ieee(ieee) : NULL;
}

bool sensors_add(zb_dev_t *d)
{
    if (s.n_kept == KEPT_MAX || sensors_by_ieee(d->ieee)) {
        return false;
    }
    if ((d->lamp && !lamps_add(d)) || (d->lan && !yeelights_add(d))) {
        return false;
    }
    d->ble = d->ready = true;
    d->sleepy = !d->lamp && !d->lan;
    kept_t *k = &s.kept[s.n_kept++];
    *k = (kept_t){.d = d};
#ifdef USE_BLUETOOTH
    k->packet = -1;
    // Somebody was there before a restart, and this one won't say when they left.
    const cJSON *v = zb_dev_value(d, 1, "Occupancy");
    if (v && v->valuedouble == 1 && !strcmp(d->model, "MUE4094RT")) {
        k->seen = true;
        k->seen_ms = bridge_ms();
    }
#endif
    return true;
}

#ifdef USE_BLUETOOTH_KEYS
static void mac_of(uint8_t mac[6], const uint8_t ieee[8])
{
    for (int i = 0; i < 6; i++) {
        mac[i] = ieee[5 - i];
    }
}
#endif

void sensors_remove(zb_dev_t *d)
{
    for (int i = 0; i < s.n_kept; i++) {
        if (s.kept[i].d == d) {
#ifdef USE_BLUETOOTH_KEYS
            uint8_t mac[6];
            mac_of(mac, d->ieee);
            keys_remove(mac);
            free(s.kept[i].locked);
#endif
            lamps_remove(d);
            yeelights_remove(d);
            zb_dev_free(d);
            s.kept[i] = s.kept[--s.n_kept];
            return;
        }
    }
}

// Never without a name: there is no short address to call it by.
void sensors_name(zb_dev_t *d, const char *name)
{
    char t[ZB_NAME_MAX + 1];
    if (!name || !*name) {
        snprintf(t, sizeof(t), "%s %02X%02X", d->model[0] ? d->model : "Sensor", d->ieee[1], d->ieee[0]);
        name = t;
    }
    zb_name_set(&d->name, name);
}

// tele/<bridge>/<device>/SENSOR, in the form Zigbee devices have there. A lamp
// on Wi-Fi passes for one of those.
void sensors_message(zb_dev_t *d, uint8_t ep, const cJSON *values)
{
    char mac[17];
    zb_ieee_text(mac, d->ieee);
    cJSON *o = cJSON_CreateObject(), *in = cJSON_AddObjectToObject(cJSON_AddObjectToObject(o, d->lan ? "ZbReceived" : "BLEReceived"), d->name);
    cJSON_AddStringToObject(in, "Device", mac + 4);
    cJSON_AddStringToObject(in, "Name", d->name);
    const cJSON *v;
    cJSON_ArrayForEach(v, values)
    {
        cJSON_AddItemToObject(in, v->string, cJSON_Duplicate(v, true));
    }
    cJSON_AddNumberToObject(in, "Endpoint", ep);
    if (!d->lamp && !d->lan) { // those aren't heard on the air
        cJSON_AddNumberToObject(in, "RSSI", d->rssi);
    }
    char *text = cJSON_PrintUnformatted(o);
    if (text) {
        bridge_message(d, ep, text);
    }
    cJSON_free(text);
    cJSON_Delete(o);
}

bool sensors_asked(zb_dev_t *d)
{
    if (d->lan) {
        yeelights_ask(d);
    } else if (d->lamp) {
        sensors_message(d, 1, d->ep[0].values); // it never answers
    }
    return d->lan || d->lamp;
}

#endif // USE_OTHERS

// ---- Bluetooth's sensors -----------------------------------------------------------

#ifdef USE_BLUETOOTH

static uint32_t since(uint32_t t)
{
    return bridge_ms() - t;
}

static void ieee_of(uint8_t ieee[8], const uint8_t mac[6])
{
    ieee[7] = ieee[6] = 0;
    for (int i = 0; i < 6; i++) {
        ieee[5 - i] = mac[i];
    }
}

// The clusters that go with what it says.
static void shape(zb_dev_t *d, const ble_adv_t *a)
{
    static const struct {
        const char *name;
        uint16_t cluster, zone;
    } MEANS[] = {
        {"Temperature", 0x0402, 0xFFFF}, {"Humidity", 0x0405, 0xFFFF}, {"Occupancy", 0x0406, 0xFFFF}, {"Lux", 0x0400, 0xFFFF},
        {"SoilMoisture", 0x0408, 0xFFFF}, {"Contact", 0x0500, 0x0015}, {"Water", 0x0500, 0x002A},     {"Splash", 0x0500, 0x002A}, {"Fire", 0x0500, 0x0028},
        // From ZCL's range for makers, since it has no zones for these.
        {"LockState", 0x0500, 0x8001}, {"Brushing", 0x0500, 0x8002}, {"Active", 0x0500, 0x8003},
    };
    zb_ep_t *e = zb_dev_add_ep(d, 1);
    uint16_t in[8];
    uint8_t n = 0;
    for (size_t i = 0; e && i < sizeof(MEANS) / sizeof(MEANS[0]); i++) {
        const bool says = ble_adv_value(a, MEANS[i].name);
        if ((says || zb_ep_has(e, MEANS[i].cluster, false)) && (!n || in[n - 1] != MEANS[i].cluster)) {
            in[n++] = MEANS[i].cluster;
        }
        if (says && MEANS[i].zone != 0xFFFF && (MEANS[i].zone >= 0x8000 || d->zone_type < 0x8000 || d->zone_type == 0xFFFF)) {
            d->zone_type = MEANS[i].zone;
        }
    }
    static const uint16_t ONOFF = 0x0006;
    const uint8_t buttons = a->buttons < ZB_EP_MAX ? a->buttons : ZB_EP_MAX;
    if (e) {
        const bool button = buttons || zb_ep_has(e, ONOFF, true);
        if (n != e->n_in || button != (e->n_out > 0)) {
            zb_ep_set_clusters(e, in, n, &ONOFF, button);
        }
    }
    for (uint8_t b = 2; b <= buttons; b++) {
        if (!zb_dev_ep(d, b) && (e = zb_dev_add_ep(d, b))) {
            zb_ep_set_clusters(e, NULL, 0, &ONOFF, 1);
        }
    }
}

static void pressed(kept_t *k, const ble_press_t *e)
{
    cJSON *o = cJSON_CreateObject();
    const bool up = !strcmp(e->press, "turn_up"), turn = up || !strcmp(e->press, "turn_down");
    if (turn) {
        // As a Zigbee knob: a tenth of the brightness for each step.
        cJSON_AddNumberToObject(o, up ? "DimmerStepUp" : "DimmerStepDown", e->steps * 25 > 254 ? 254 : e->steps * 25);
    } else {
        cJSON_AddStringToObject(o, "Click", e->press);
    }
    bridge_values(k->d, e->button, o, turn);
    sensors_message(k->d, e->button, o);
    cJSON_Delete(o);
}

// What happens, or is said once only, and mustn't wait like what drifts.
static bool state(const char *name)
{
    static const char *const NAMES[] = {"Contact", "Occupancy", "Water", "Splash", "Fire", "Light", "LockState", "Active", "Brushing", "Score", "Weight", "Impedance"};
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++) {
        if (!strcmp(name, NAMES[i])) {
            return true;
        }
    }
    return false;
}

static void tell(kept_t *k, const cJSON *values)
{
    zb_dev_keep(k->d, 1, values);
    bridge_values(k->d, 1, values, false);
    sensors_message(k->d, 1, values);
}

static void left(kept_t *k)
{
    if (k->seen && since(k->seen_ms) > VACANT_MS) {
        k->seen = false;
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "Occupancy", 0);
        tell(k, o);
        cJSON_Delete(o);
    }
}

static void said(kept_t *k, const ble_adv_t *a)
{
    zb_dev_t *d = k->d;
    const int lqi = (a->rssi + 100) * 11 / 3; // -62 dBm is good, -78 fair, as the page has it
    d->rssi = a->rssi;
    d->lqi = (uint8_t)(lqi < 1 ? 1 : lqi > 255 ? 255 : lqi);
    d->heard = true;
    d->heard_ms = bridge_ms();
    const int64_t t = bridge_utc();
    if (t) {
        d->seen = t;
    }
    if (a->encrypted) {
#ifdef USE_BLUETOOTH_KEYS
        // One that says it both ways has just been read.
        if (a->n_sealed && (k->locked || !k->read_ms || since(k->read_ms) > LOCKED_MS)) {
            if (!k->locked && (k->locked = malloc(sizeof(*a)))) {
                bridge_shown(d);
            }
            if (k->locked) {
                *k->locked = *a;
            }
        }
#endif
        return;
    }
#ifdef USE_BLUETOOTH_KEYS
    k->read_ms = bridge_ms() | 1;
    if (k->locked) {
        free(k->locked);
        k->locked = NULL;
        bridge_shown(d);
    }
#endif
    shape(d, a);
    const bool again = a->packet >= 0 && a->packet == k->packet;
    k->packet = a->packet;
    for (int i = 0; i < a->n_e && !again; i++) {
        if (a->packet >= 0 || k->press != a->e[i].press || since(k->press_ms) > REPEAT_MS) {
            pressed(k, &a->e[i]);
        }
        k->press = a->e[i].press;
        k->press_ms = bridge_ms();
    }
    const bool due = !k->told || since(k->told_ms) >= TELL_EVERY_MS;
    cJSON *o = cJSON_CreateObject();
    for (int i = 0; i < a->n_v; i++) {
        const cJSON *was = zb_dev_value(d, 1, a->v[i].name);
        bool same = was && was->valuedouble == a->v[i].value;
        if (!strcmp(a->v[i].name, "Weight")) {
            same &= since(k->weighed_ms) < WEIGH_MS;
            k->weighed_ms = bridge_ms();
        }
        if (!same && (due || state(a->v[i].name))) {
            cJSON_AddNumberToObject(o, a->v[i].name, a->v[i].value);
        }
    }
    const ble_value_t *b = ble_adv_value(a, "BatteryPercentage");
    const int16_t battery = d->battery;
    if (b && (due || d->battery < 0)) {
        d->battery = (int16_t)b->value;
        d->battery_at = t;
    }
    if (a->no_end) {
        k->seen = true;
        k->seen_ms = bridge_ms();
    }
    if (o->child) {
        tell(k, o);
    }
    if (due) {
        k->told = true;
        k->told_ms = bridge_ms();
    }
    if (d->battery != battery) {
        bridge_shown(d);
    } else if (due) {
        bridge_heard(d);
    }
    cJSON_Delete(o);
}

// ---- The others --------------------------------------------------------------------

static void overheard(const ble_adv_t *a)
{
    heard_t *h = NULL, *weakest = NULL;
    for (int i = 0; i < s.n_heard; i++) {
        if (!memcmp(s.heard[i].a.mac, a->mac, 6)) {
            h = &s.heard[i];
        }
        if (!weakest || s.heard[i].a.rssi < weakest->a.rssi) {
            weakest = &s.heard[i];
        }
    }
    if (!h && s.n_heard < HEARD_MAX) {
        h = &s.heard[s.n_heard++];
        memset(h, 0, sizeof(*h));
    } else if (!h && a->rssi > weakest->a.rssi) {
        h = weakest;
        memset(h, 0, sizeof(*h));
    }
    if (!h) {
        return;
    }
    ble_adv_t was = h->a;
    h->ms = bridge_ms();
    if (a->encrypted && was.model[0] && !was.encrypted) {
        return; // for its maker's app; what it says to all counts
    }
    h->a = *a;
    if (was.model[0]) {
        h->a.rssi = (int8_t)((3 * was.rssi + a->rssi) / 4);
        h->a.buttons = was.buttons > a->buttons ? was.buttons : a->buttons;
        if (!a->name[0]) {
            strcpy(h->a.name, was.name);
        }
        for (int i = 0; i < was.n_v && h->a.n_v < BLE_VALUES; i++) {
            if (!ble_adv_value(&h->a, was.v[i].name)) {
                h->a.v[h->a.n_v++] = was.v[i];
            }
        }
    }
}

static void drop_heard(int i)
{
    s.heard[i] = s.heard[--s.n_heard];
}

// On Bluetooth's task.
static void on_heard(const ble_adv_t *a)
{
    xQueueSend(s.q, a, 0);
}

// ---- Listening, or not --------------------------------------------------------------

static void settings(void)
{
    char t[4] = "";
    cJSON *doc = nb_settings_load("bluetooth");
    s.wanted = nb_json_bool(doc, "on", true);
    cJSON_Delete(doc);
    // Power that was cut meanwhile says nothing against it.
    const char *why = nb_sys_restart_reason();
    s.failed = nb_sys_get_str(TRY, t, sizeof(t)) && !strcmp(t, "1") &&
               (!strcmp(why, "crash") || !strcmp(why, "watchdog") || !strcmp(why, "brownout"));
}

// A board whose PSRAM didn't answer has no more memory than one without.
static bool tight(void)
{
#if CONFIG_SPIRAM
    return NB_BLE_NEEDS_CABLE || !heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
#else
    return NB_BLE_NEEDS_CABLE;
#endif
}

static radios_t radios(void)
{
    return (radios_t){.present = true, .tight = tight(), .zigbee = bridge_zigbee_on(),
                      .cable = nb_net_eth_connected(), .wanted = s.wanted, .on = s.on, .failed = s.failed,
                      .no_memory = s.no_memory};
}

bool nb_bridge_bluetooth_wants_cable(void)
{
    settings();
    const radios_t r = radios();
    return radios_want_cable_alone(&r);
}

static void release(void)
{
    if (!s.released) {
        s.released = true;
        s.on = false;
        nb_ble_release();
    }
}

// Wi-Fi is about to start and needs the memory.
static void before_wifi(void)
{
    if (!radios_bluetooth_fits(tight(), bridge_zigbee_on(), false)) {
        bridge_lock();
        release();
        bridge_unlock();
    }
}

void nb_bridge_bluetooth_make_room(void)
{
    const size_t room = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    bridge_lock();
#ifdef USE_BLUETOOTH_KEYS
    mi_cloud_stop();
#endif
    if (s.on && room < UPDATE_FREE) {
        ESP_LOGW(TAG, "Bluetooth stops for the update: only %u bytes are free", (unsigned)room);
        release();
    }
    bridge_unlock();
}

#ifdef USE_BLUETOOTH_KEYS
static bool known(const uint8_t mac[6])
{
    uint8_t ieee[8];
    ieee_of(ieee, mac);
    return sensors_by_ieee(ieee) != NULL;
}
#endif

void sensors_start(void)
{
#ifdef USE_BLUETOOTH_KEYS
    keys_load(known);
#endif
    settings();
    s.settled = true;
    nb_net_before_wifi(before_wifi);
    if (!s.wanted || s.failed ||
        !radios_bluetooth_fits(tight(), bridge_zigbee_on(), nb_net_cable_only())) {
        if (s.failed) {
            ESP_LOGE(TAG, "Bluetooth stays off: the bridge restarted while it was starting");
        }
        release();
        return;
    }
    const size_t room = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (room < NEEDS_FREE) {
        ESP_LOGW(TAG, "Bluetooth stays off: only %u bytes are free", (unsigned)room);
        s.no_memory = true;
        release();
        return;
    }
    // A board without USB must not be caught in a loop of crashes.
    nb_sys_set_str(TRY, "1");
    s.settled = false;
    s.start_ms = bridge_ms();
    s.q = xQueueCreate(8, sizeof(ble_adv_t));
    s.heard = calloc(HEARD_MAX, sizeof(*s.heard));
    s.on = s.q && s.heard && lamps_start() && nb_ble_start(on_heard, lamps_on_heard) == ESP_OK;
    if (!s.on) {
        s.failed = true;
        release();
    }
}

void sensors_tick(void)
{
    ble_adv_t a;
    for (int i = 0; s.on && i < 8 && xQueueReceive(s.q, &a, 0) == pdTRUE; i++) {
        uint8_t ieee[8];
        ieee_of(ieee, a.mac);
        kept_t *k = NULL;
        for (int j = 0; j < s.n_kept; j++) {
            k = memcmp(s.kept[j].d->ieee, ieee, 8) ? k : &s.kept[j];
        }
#ifdef USE_BLUETOOTH_KEYS
        keys_open(&a, k ? k->d : NULL);
#endif
        if (k) {
            said(k, &a);
        } else {
            overheard(&a);
        }
    }
    for (int i = 0; i < s.n_kept; i++) {
        left(&s.kept[i]);
    }
    for (int i = s.n_heard - 1; i >= 0; i--) {
        if (since(s.heard[i].ms) > HEARD_MS) {
            drop_heard(i);
        }
    }
#ifdef USE_BLUETOOTH_AROUND
    nb_ble_tick();
#endif
#ifdef USE_BLUETOOTH_KEYS
    keys_tick();
#endif
    if (!s.settled && since(s.start_ms) > SETTLED_MS) {
        s.settled = true;
        nb_sys_set_str(TRY, s.failed ? "1" : "0");
    }
}

// ---- Those that can't be read ----------------------------------------------------------

#ifdef USE_BLUETOOTH_KEYS

const char *sensors_locked(const zb_dev_t *d)
{
    for (int i = 0; i < s.n_kept; i++) {
        if (s.kept[i].d == d && s.kept[i].locked) {
            return keys_state(s.kept[i].locked->mac);
        }
    }
    return NULL;
}

bool sensors_unlock(const uint8_t mac[6])
{
    for (int i = 0; i < s.n_kept; i++) {
        const ble_adv_t *l = s.kept[i].locked;
        if (l && !memcmp(l->mac, mac, 6)) {
            zb_dev_t *d = s.kept[i].d;
            ble_adv_t a = *l;
            const int64_t seen = d->seen;
            const uint32_t ms = d->heard_ms;
            const bool open = keys_open(&a, d);
            if (open) {
                a.n_e = 0; // pressed a while ago
                said(&s.kept[i], &a);
                d->seen = seen;
                d->heard_ms = ms;
            }
            return open;
        }
    }
    for (int i = 0; i < s.n_heard; i++) {
        ble_adv_t a = s.heard[i].a;
        if (a.encrypted && !memcmp(a.mac, mac, 6)) {
            const uint32_t ms = s.heard[i].ms;
            const bool open = keys_open(&a, NULL);
            if (open) {
                overheard(&a);
                s.heard[i].ms = ms;
            }
            return open;
        }
    }
    return false;
}

static bool can_unlock(const uint8_t mac[6])
{
    bool can = false;
    for (int i = 0; i < s.n_kept && !can; i++) {
        can = s.kept[i].locked && !memcmp(s.kept[i].locked->mac, mac, 6);
    }
    for (int i = 0; i < s.n_heard && !can; i++) {
        can = s.heard[i].a.encrypted && s.heard[i].a.n_sealed && !memcmp(s.heard[i].a.mac, mac, 6);
    }
    return can;
}

// Typed in. It is tried at once, so that a wrong one is told right there.
const char *nb_bridge_bluetooth_key(const cJSON *body)
{
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(body, "id"), *text = cJSON_GetObjectItemCaseSensitive(body, "key");
    uint8_t ieee[8], mac[6], key[BLE_KEY];
    if (!cJSON_IsString(id) || !zb_ieee_parse(ieee, id->valuestring) || !cJSON_IsString(text)) {
        return "bad_request";
    }
    if (!ble_key_parse(key, text->valuestring)) {
        return "bad_key";
    }
    mac_of(mac, ieee);
    bridge_lock();
    const char *why = !can_unlock(mac) ? "no_device" : !keys_offer(mac, key, "") ? "memory" : !sensors_unlock(mac) ? "wrong_key" : NULL;
    if (why && !strcmp(why, "wrong_key")) {
        keys_withdraw(mac);
    }
    bridge_unlock();
    memset(key, 0, sizeof(key));
    return why;
}

#else

const char *sensors_locked(const zb_dev_t *d)
{
    (void)d;
    return NULL;
}

#endif // USE_BLUETOOTH_KEYS

// ---- For the page ---------------------------------------------------------------------

cJSON *nb_bridge_bluetooth_json(void)
{
    cJSON *o = cJSON_CreateObject();
    bridge_lock();
    const radios_t r = radios();
    cJSON_AddBoolToObject(o, "on", s.wanted);
    cJSON_AddStringToObject(o, "state", radios_bluetooth_state(&r));
    cJSON_AddBoolToObject(o, "one_radio", radios_only_one(&r));
    cJSON_AddNumberToObject(o, "lamp_left", lamps_left());
    cJSON_AddNumberToObject(o, "around", s.on ? nb_ble_around() : 0);
    cJSON *l = cJSON_AddArrayToObject(o, "heard");
    bool done[HEARD_MAX] = {false};
    for (int n = 0; n < s.n_heard; n++) {
        // The closest first.
        int at = -1;
        for (int i = 0; i < s.n_heard; i++) {
            at = !done[i] && (at < 0 || s.heard[i].a.rssi > s.heard[at].a.rssi) ? i : at;
        }
        done[at] = true;
        const ble_adv_t *a = &s.heard[at].a;
        uint8_t ieee[8];
        char id[17];
        ieee_of(ieee, a->mac);
        zb_ieee_text(id, ieee);
        cJSON *j = cJSON_CreateObject(), *v = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "id", id);
        cJSON_AddStringToObject(j, "model", a->model);
        cJSON_AddStringToObject(j, "name", a->name);
        cJSON_AddNumberToObject(j, "rssi", a->rssi);
        cJSON_AddNumberToObject(j, "age", since(s.heard[at].ms) / 1000);
        cJSON_AddBoolToObject(j, "encrypted", a->encrypted);
#ifdef USE_BLUETOOTH_KEYS
        if (a->encrypted && a->n_sealed) {
            cJSON_AddStringToObject(j, "key", keys_state(a->mac));
        }
#endif
        cJSON_AddNumberToObject(j, "buttons", a->buttons);
        for (int i = 0; i < a->n_v; i++) {
            cJSON_AddNumberToObject(v, a->v[i].name, a->v[i].value);
        }
        cJSON_AddItemToObject(j, "values", v);
        cJSON_AddItemToArray(l, j);
    }
    bridge_unlock();
    return o;
}

#ifdef USE_BLUETOOTH_AROUND

static bool listed(const uint8_t mac[6])
{
    uint8_t ieee[8];
    ieee_of(ieee, mac);
    bool is = sensors_by_ieee(ieee) != NULL;
    for (int i = 0; i < s.n_heard && !is; i++) {
        is = !memcmp(s.heard[i].a.mac, mac, 6);
    }
    return is;
}

// In numbers, which the page has names for.
cJSON *nb_bridge_bluetooth_around_json(void)
{
    cJSON *o = cJSON_CreateObject(), *l = cJSON_AddArrayToObject(o, "devices");
    nb_ble_near_t *near = heap_caps_malloc_prefer(NB_BLE_AROUND * sizeof(*near), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    bridge_lock();
    const int n = near && s.on ? nb_ble_look(near, NB_BLE_AROUND) : 0;
    for (int i = 0; i < n; i++) {
        const nb_ble_near_t *x = &near[i];
        if (listed(x->mac)) {
            continue;
        }
        char mac[18];
        snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", x->mac[0], x->mac[1], x->mac[2], x->mac[3], x->mac[4], x->mac[5]);
        const char *model = x->who.product ? ble_adv_xiaomi(x->who.product) : NULL;
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "mac", mac);
        cJSON_AddBoolToObject(j, "fixed", x->fixed);
        cJSON_AddStringToObject(j, "name", x->who.name);
        cJSON_AddStringToObject(j, "model", model ? model : "");
        cJSON_AddNumberToObject(j, "company", x->who.company);
        cJSON_AddNumberToObject(j, "service", x->who.service);
        cJSON_AddNumberToObject(j, "product", x->who.product);
        cJSON_AddNumberToObject(j, "rssi", x->rssi);
        cJSON_AddItemToArray(l, j);
    }
    bridge_unlock();
    free(near);
    return o;
}

#endif // USE_BLUETOOTH_AROUND

bool sensors_listening(void)
{
    return s.on;
}

const char *nb_bridge_bluetooth_set(const cJSON *body)
{
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(body, "on");
    if (!cJSON_IsBool(on)) {
        return "bad_request";
    }
    cJSON *doc = nb_settings_load_obj("bluetooth");
    nb_json_set_bool(doc, "on", cJSON_IsTrue(on));
    const esp_err_t err = nb_settings_save("bluetooth", doc);
    cJSON_Delete(doc);
    if (err != ESP_OK) {
        return "storage";
    }
    bridge_lock();
    s.wanted = cJSON_IsTrue(on);
    if (!s.wanted) {
        s.n_heard = 0;
        release();
    }
    // Turning it on is also how it gets another try after a failure.
    s.failed = false;
    s.settled = true;
    nb_sys_set_str(TRY, "0");
    bridge_unlock();
    return NULL;
}

const char *nb_bridge_bluetooth_keep(const cJSON *body)
{
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(body, "id");
    uint8_t ieee[8], one[8];
    if (!cJSON_IsString(id) || !zb_ieee_parse(ieee, id->valuestring)) {
        return "bad_request";
    }
    const char *why = "no_device";
    bridge_lock();
    for (int i = 0; i < s.n_heard; i++) {
        const ble_adv_t a = s.heard[i].a;
        ieee_of(one, a.mac);
        if (memcmp(one, ieee, 8)) {
            continue;
        }
        zb_dev_t *d = a.encrypted ? NULL : zb_dev_new(ieee);
        why = a.encrypted ? "encrypted" : "memory";
        if (d && !sensors_add(d)) {
            zb_dev_free(d);
            why = "too_many_sensors";
        } else if (d) {
            why = NULL;
            strlcpy(d->model, a.model, sizeof(d->model));
            d->type = ZB_TYPE_END;
            sensors_name(d, bridge_free_name(a.name) ? a.name : NULL);
#ifdef USE_BLUETOOTH_KEYS
            keys_keep(a.mac);
#endif
            drop_heard(i);
            // Its press was the way to find it, not one to act on.
            ble_adv_t quiet = a;
            quiet.n_e = 0;
            said(&s.kept[s.n_kept - 1], &quiet);
            bridge_touch(d);
            ESP_LOGI(TAG, "Kept %s", d->name);
        }
        break;
    }
    bridge_unlock();
    return why;
}

#else // no USE_BLUETOOTH

bool sensors_listening(void)
{
    return false;
}

void sensors_start(void)
{
}

void sensors_tick(void)
{
}

const char *sensors_locked(const zb_dev_t *d)
{
    (void)d;
    return NULL;
}

bool nb_bridge_bluetooth_wants_cable(void)
{
    return false;
}

void nb_bridge_bluetooth_make_room(void)
{
}

cJSON *nb_bridge_bluetooth_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "on", false);
    cJSON_AddStringToObject(o, "state", "none");
    cJSON_AddBoolToObject(o, "one_radio", false);
    cJSON_AddNumberToObject(o, "lamp_left", 0);
    cJSON_AddArrayToObject(o, "heard");
    return o;
}

const char *nb_bridge_bluetooth_set(const cJSON *body)
{
    (void)body;
    return "not_supported";
}

const char *nb_bridge_bluetooth_keep(const cJSON *body)
{
    (void)body;
    return "not_supported";
}

#endif // USE_BLUETOOTH

#ifndef USE_OTHERS

int sensors_count(void)
{
    return 0;
}

zb_dev_t *sensors_at(int i)
{
    (void)i;
    return NULL;
}

zb_dev_t *sensors_by_ieee(const uint8_t ieee[8])
{
    (void)ieee;
    return NULL;
}

zb_dev_t *sensors_find(const char *name, uint8_t *ep)
{
    (void)name;
    (void)ep;
    return NULL;
}

bool sensors_add(zb_dev_t *d)
{
    (void)d;
    return false;
}

void sensors_remove(zb_dev_t *d)
{
    (void)d;
}

void sensors_name(zb_dev_t *d, const char *name)
{
    (void)d;
    (void)name;
}

void sensors_message(zb_dev_t *d, uint8_t ep, const cJSON *values)
{
    (void)d;
    (void)ep;
    (void)values;
}

bool sensors_asked(zb_dev_t *d)
{
    (void)d;
    return false;
}

#endif // no USE_OTHERS
