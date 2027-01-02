// SPDX-License-Identifier: GPL-3.0-or-later

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nb_board.h"
#include "nb_bridge_i.h"
#include "nb_fs.h"
#include "nb_mqtt.h"
#include "nb_net.h"
#include "nb_rules.h"
#include "nb_settings.h"
#include "zb_cmnd.h"
#include "zb_ha.h"
#include "zb_router.h"
#include "zb_walk.h"

static const char *TAG = "bridge";

#define DEVICES_FILE "devices.jsonl"    // Zigbee's; never written while Zigbee is off
#define SENSORS_FILE "sensors.jsonl"    // Bluetooth's
#define LINE_BYTES 6144                 // the most one device takes there
#define RULES_FILE "rules.json"
#define DRIVERS_DIR "drivers"
#define RULES_MAX_BYTES (32 * 1024)
#define DRIVER_MAX_BYTES (16 * 1024)
#define DRIVERS_MAX 24

#define SAVE_AFTER_MS 5000
#define VALUES_EVERY_MS 3600000
#define AGAIN_MS 60000          // what couldn't be stored is tried again
#define FILES_STACK 5120
#define FORM_AGAIN_MS 20000
#define COUNTER_MARGIN 100000   // frames; how far a restored counter jumps ahead

// Nobody heard for so long, with this many devices about: the radio is stuck.
#define SILENT_MS (30 * 60 * 1000)
#define STUCK_MS (2 * 60 * 1000)
#define SILENT_DEVICES 3
#define ASK_FOR_MS (2 * 60 * 1000)      // before that, one after the other is asked
#define ASK_EVERY_MS 2000

#define PRESSES 12

// While the radio is still in a network that isn't to be kept: "1", it was
// erased here and a new one follows, "2", the settings have the one to follow.
#define LEAVE "zb_leave"
// In the settings: the old bridge whose network was taken over while Zigbee
// was off here. It has to be gone before Zigbee goes on.
#define AFTER "after"

static struct {
    SemaphoreHandle_t lock, save_lock;
    bool off;                   // no network of its own: its devices stay in their file
    int n_off;                  // so many
    cJSON *off_names;           // and what they and their keys are called
    bool repeater;              // because the radio strengthens another network
    bool as_repeater;           // what the settings say, also while Zigbee is off
    zb_router_status_t rp;      // as the page sees it
    zb_neighbor_t *rp_near;     // and whom it hears
    int rp_n_near;
    uint32_t rp_on_ms;          // since when it is on it, 0: it isn't
    uint8_t rp_ieee[8];
    uint16_t rp_node;
    char rp_do;                 // what the page wants of it: 's'earch, 'j'oin, 'l'eave, 't'est
    bool rp_map;                // and to draw the map
    uint16_t rp_pan;
    char leave;                 // LEAVE, or 0
    char after[72];             // AFTER, or ""
    uint32_t rev, full_rev;     // of the device list; everything is sent below full_rev
    uint32_t news, pressed;     // of the last change worth waking somebody for, and the last press
    void (*on_turn)(const nb_bridge_news_t *news);
#ifdef USE_HOME
    const nb_bridge_home_hooks_t *volatile home;
#endif
    struct {
        uint32_t rev;
        char dev[17], press[16];
        uint8_t ep;
    } press[PRESSES];
    uint8_t press_at;

    zb_driver_t *drivers, *own_drivers; // uploaded, built in
    bool dirty;                 // devices to be stored
    uint32_t dirty_ms, values_ms;
    volatile bool writing;      // files_task() runs, and the next five are its own
    bool save, groups, names, relays, carrier;
    char *starts;
    cJSON *kinds;
    uint32_t form_ms;
    uint32_t leave_ms;       // when it was told to leave for a new network again
    bool form_wait;
    bool fresh;                 // form a new network, whatever is kept
    bool making;                // one is being formed: when that fails, not the old one again
    uint32_t kept_ms;
    bool kept_not;              // storing it failed
    zb_network_t kept;          // what the settings have
    volatile uint32_t alive_ms; // when the bridge's task last came round
    uint32_t longest_ms;        // its longest turn
    uint32_t online_ms;
    int said;                   // the radio's state in the log, plus one
    bool radio_restarted;       // and nobody was heard since restarted_ms
    uint32_t restarted_ms, asked_ms;
    int ask_at;
    bool erased;                // nothing is stored or formed any more
    size_t rules_bytes;         // the triggers as text
    uint32_t rules_rev;         // which triggers they are; a page from before a restart has another
    bool counted;               // the network is up and the start trigger ran
    topics_was_t was;           // from ZB_EV_NAMING to the change
    const zb_dev_t *was_of;
} s;

static void lock(void)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s.lock);
}

#ifdef CONFIG_NB_BOARD_EMULATOR
// A file may be kept waiting for seconds by another that is being written, so
// none is opened with the lock held, but at the start, when nobody waits yet.
// Every test looks for this line.
int __real_open(const char *path, int flags, int mode);
int __wrap_open(const char *path, int flags, int mode)
{
    if (s.alive_ms && xSemaphoreGetMutexHolder(s.lock) == xTaskGetCurrentTaskHandle()) {
        ESP_LOGW(TAG, "%s was opened with the lock held", path);
    }
    return __real_open(path, flags, mode);
}
#endif

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// For a due time that is looked at all the while. What may have been long ago
// is asked as t - then: 24.9 days after it, a due time seems to be to come.
static bool after(uint32_t t, uint32_t due)
{
    return (int32_t)(t - due) >= 0;
}

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

static void touch(zb_dev_t *d)
{
    d->rev = s.news = ++s.rev;
    d->told_failed = d->failed;
}

static void store_soon(void)
{
    if (!s.dirty) {
        s.dirty = true;
        s.dirty_ms = now_ms();
    }
}

void bridge_lock(void)
{
    lock();
}

void bridge_unlock(void)
{
    unlock();
}

void bridge_touch(zb_dev_t *d)
{
    touch(d);
    store_soon();
}

void bridge_shown(zb_dev_t *d)
{
    touch(d);
}

// In a large home that is every second: nobody is woken for it, but when the
// device stopped or began to answer.
void bridge_heard(zb_dev_t *d)
{
    if (d->failed != d->told_failed) {
        touch(d);
    } else {
        d->rev = ++s.rev;
    }
}

uint32_t bridge_ms(void)
{
    return now_ms();
}

// ---- Every device: Zigbee's, then Bluetooth's ---------------------------------

static zb_dev_t *dev_at(int i)
{
    zb_dev_t *d = zb_net_devices();
    int k = 0;
    for (; d && k < i; k++) {
        d = d->next;
    }
    return d ? d : sensors_at(i - k);
}

static zb_dev_t *device(const char *ieee)
{
    uint8_t id[8];
    if (!zb_ieee_parse(id, ieee)) {
        return NULL;
    }
    zb_dev_t *d = zb_net_by_ieee(id);
    return d ? d : sensors_by_ieee(id);
}

// Why the network can't do something, NULL when it can.
static const char *resting(void)
{
    return s.repeater ? "repeater" : s.off ? "zigbee_off" : NULL;
}

const char *bridge_resting(void)
{
    return resting();
}

// Why device() finds none.
static const char *missing(void)
{
    const char *why = resting();
    return why ? why : "no_device";
}

// The Zigbee devices of the file, each as its line of JSON, while Zigbee is
// off and they aren't loaded. Nothing writes the file then. Returns how many;
// `each` ends it with false.
static int stored(bool (*each)(void *ctx, const char *line), void *ctx)
{
    FILE *f = fopen(NB_FS_DIR "/" DEVICES_FILE, "r");
    char *line = f ? malloc(LINE_BYTES) : NULL;
    int n = 0;
    while (line && fgets(line, LINE_BYTES, f)) {
        const size_t len = strcspn(line, "\n");
        line[len] = 0;
        // Early versions kept the sensors there, too.
        if (len < 2 || line[len - 1] != '}' || strstr(line, "\"ble\":true")) {
            continue;
        }
        n++;
        if (each && !each(ctx, line)) {
            break;
        }
    }
    free(line);
    if (f) {
        fclose(f);
    }
    return n;
}

// Their names stay in memory: they are asked for with the lock held, and the
// file may be kept waiting by another that is being written.
static bool keep_names(void *ctx, const char *line)
{
    (void)ctx;
    cJSON *o = cJSON_Parse(line);
    const cJSON *n = get(o, "name"), *e;
    if (cJSON_IsString(n)) {
        cJSON_AddItemToArray(s.off_names, cJSON_CreateString(n->valuestring));
    }
    cJSON_ArrayForEach(e, get(o, "eps"))
    {
        n = get(e, "name");
        if (cJSON_IsString(n)) {
            cJSON_AddItemToArray(s.off_names, cJSON_CreateString(n->valuestring));
        }
    }
    cJSON_Delete(o);
    return true;
}

// The endpoint of o whose name is in the way of one for endpoint ep of d, 0 for
// o itself, -1 without any. Keys of two remotes may share one, since they may
// well switch the same lamps.
static int in_the_way(const zb_dev_t *o, const char *name, const zb_dev_t *d, int ep)
{
    const bool key = ep && zb_dev_only_tells(d, (uint8_t)ep);
    for (int i = -1; i < o->n_ep; i++) {
        const char *n = i < 0 ? o->name : o->ep[i].name;
        const int e = i < 0 ? 0 : o->ep[i].id;
        if (n && !strcasecmp(n, name) && !(key && e && zb_dev_only_tells(o, (uint8_t)e))) {
            return e;
        }
    }
    return -1;
}

// Somebody other than d already has it: commands by name need them apart. *who
// and *at say which one, as far as that is known.
static bool taken(const char *name, const zb_dev_t *d, int ep, const zb_dev_t **who, int *at)
{
    *who = NULL;
    *at = 0;
    if (!name || !*name) {
        return false;
    }
    for (const zb_dev_t *o = zb_net_devices(); o; o = o->next) {
        if (o != d && (*at = in_the_way(o, name, d, ep)) >= 0) {
            *who = o;
            return true;
        }
    }
    for (int i = 0; i < sensors_count(); i++) {
        const zb_dev_t *o = sensors_at(i);
        if (o != d && (*at = in_the_way(o, name, d, ep)) >= 0) {
            *who = o;
            return true;
        }
    }
    *at = 0;
    const cJSON *n;
    cJSON_ArrayForEach(n, s.off_names)
    {
        if (!strcasecmp(n->valuestring, name)) {
            return true;
        }
    }
    // What is an address means the one that has it, unless it is called so.
    uint8_t e = 0;
    const zb_dev_t *o = zb_net_find(name, &e);
    o = o ? o : sensors_find(name, &e);
    if (o && (o != d || ep) && !e && (!o->name || strcasecmp(o->name, name))) {
        *who = o;
        return true;
    }
    return false;
}

bool bridge_free_name(const char *name)
{
    const zb_dev_t *who;
    int at;
    return name && *name && zb_name_valid(name) && !taken(name, NULL, 0, &who, &at);
}

// ---- The network's keys -------------------------------------------------------

static void put_hex(cJSON *o, const char *key, const uint8_t *p, size_t n)
{
    char t[2 * ZB_KEY_LEN + 1];
    for (size_t i = 0; i < n; i++) {
        snprintf(t + 2 * i, 3, "%02X", p[i]);
    }
    cJSON_AddStringToObject(o, key, t);
}

bool bridge_get_hex(const cJSON *o, const char *key, uint8_t *p, size_t n)
{
    const cJSON *v = get(o, key);
    if (!cJSON_IsString(v) || strlen(v->valuestring) != 2 * n ||
        strspn(v->valuestring, "0123456789abcdefABCDEF") != 2 * n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned x;
        sscanf(v->valuestring + 2 * i, "%2x", &x);
        p[i] = (uint8_t)x;
    }
    return true;
}

void bridge_network_put(cJSON *o, const zb_network_t *n)
{
    static const char *const KEYS[] = {"pan", "ext_pan", "channel", "key", "key_seq", "counter", "update", "tc_key", "ieee"};
    for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) {
        cJSON_DeleteItemFromObjectCaseSensitive(o, KEYS[i]);
    }
    cJSON_AddNumberToObject(o, "pan", n->pan);
    put_hex(o, "ext_pan", n->ext_pan, 8);
    cJSON_AddNumberToObject(o, "channel", n->channel);
    put_hex(o, "key", n->key, ZB_KEY_LEN);
    cJSON_AddNumberToObject(o, "key_seq", n->key_seq);
    cJSON_AddNumberToObject(o, "counter", n->frame_counter);
    cJSON_AddNumberToObject(o, "update", n->update_id);
    put_hex(o, "tc_key", n->tc_key, ZB_KEY_LEN);
    if (zb_ieee_set(n->ieee)) {
        put_hex(o, "ieee", n->ieee, 8);
    }
}

static uint32_t number(const cJSON *o, const char *key, uint32_t none)
{
    const cJSON *v = get(o, key);
    return cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= UINT32_MAX ? (uint32_t)v->valuedouble : none;
}

bool bridge_network_get(const cJSON *o, zb_network_t *n)
{
    memset(n, 0, sizeof(*n));
    uint32_t pan = number(o, "pan", 0), channel = number(o, "channel", 0);
    n->pan = (uint16_t)pan;
    n->channel = (uint8_t)channel;
    n->key_seq = (uint8_t)number(o, "key_seq", 0);
    n->frame_counter = number(o, "counter", 0);
    n->update_id = (uint8_t)number(o, "update", 0);
    if (!bridge_get_hex(o, "ieee", n->ieee, 8)) {
        memset(n->ieee, 0, 8); // from before it was kept: the radio's own
    }
    if (!bridge_get_hex(o, "tc_key", n->tc_key, ZB_KEY_LEN)) {
        // From a coordinator that has none (Tasmota on a CC2652): devices
        // get link keys of ours as they join.
        radio_port()->random(NULL, n->tc_key, ZB_KEY_LEN);
    }
    return pan && pan < 0xFFFF && channel >= 11 && channel <= 26 && bridge_get_hex(o, "ext_pan", n->ext_pan, 8) &&
           bridge_get_hex(o, "key", n->key, ZB_KEY_LEN);
}

// What the radio didn't tell is as the settings have it.
static void network_fill(zb_network_t *n, const cJSON *doc)
{
    zb_network_t was;
    if (doc && bridge_network_get(doc, &was)) {
        if (!get(doc, "tc_key")) {
            memset(was.tc_key, 0, ZB_KEY_LEN); // made up just now
        }
        zb_net_fill(n, &was);
    }
}

// A board may come with its maker's test network in the radio, whose key is in
// every manual. A bridge that never had a network or a device doesn't begin
// with that one. Any other it goes on with, as its devices need no pairing then:
// one that has sent more than a test does (the radio counts in steps of 4096),
// and on a board that ran Tasmota, whose own default is such a key, each.
// A radio that hasn't told how many yet is asked again within a minute, and its
// network isn't kept before: one in the settings is never looked at again.
#define TESTED_FRAMES 0x3000
typedef enum { NOT_MAKERS, MAKERS, MAYBE_MAKERS } maker_t;
static maker_t from_the_maker(const zb_network_t *n)
{
#ifdef USE_TASMOTA
    (void)n;
    return NOT_MAKERS;
#else
    zb_network_t was;
    if (s.kept.pan || zb_net_devices() || n->frame_counter > TESTED_FRAMES || !zb_net_key_public(n->key)) {
        return NOT_MAKERS;
    }
    cJSON *doc = nb_settings_load("zigbee");
    const bool had = doc && bridge_network_get(doc, &was);
    cJSON_Delete(doc);
    return had ? NOT_MAKERS : n->frame_counter ? MAKERS : MAYBE_MAKERS;
#endif
}

// With the lock held.
static void keep_network(void)
{
    zb_network_t n;
    if (s.erased || s.leave || s.fresh || !zb_net_network(&n)) {
        return;
    }
    const maker_t maker = from_the_maker(&n);
    if (maker == MAYBE_MAKERS) {
        return;
    }
    if (maker == MAKERS) {
        ESP_LOGW(TAG, "The radio came with a network whose key everybody knows: making one of our own");
        s.fresh = true; // leave_tick() and form_tick() do the rest
        s.form_wait = false;
        s.leave_ms = now_ms();
        zb_net_leave();
        return;
    }
    zb_net_fill(&n, &s.kept);
    uint32_t t = now_ms();
    bool same = n.pan == s.kept.pan && n.channel == s.kept.channel && !memcmp(n.key, s.kept.key, ZB_KEY_LEN) &&
                !memcmp(n.tc_key, s.kept.tc_key, ZB_KEY_LEN) &&
                !memcmp(n.ext_pan, s.kept.ext_pan, 8) && !memcmp(n.ieee, s.kept.ieee, 8);
    if (t - s.kept_ms < (s.kept_not ? AGAIN_MS : same ? 6u * VALUES_EVERY_MS : 0)) {
        return;
    }
    cJSON *doc = nb_settings_load_obj("zigbee");
    s.kept_not = true;
    if (doc) {
        network_fill(&n, doc);
        bridge_network_put(doc, &n);
        if (nb_settings_save("zigbee", doc) == ESP_OK) {
            s.kept = n;
            s.kept_not = false;
        }
    }
    cJSON_Delete(doc);
    s.kept_ms = t;
}

// The radio is on no network: bring back the one we had, or make one.
static void form_tick(void)
{
    lock();
    const uint32_t t = now_ms();
    const bool due = !s.erased && zb_net_state() == ZB_RADIO_NO_NETWORK && !(s.form_wait && t - s.form_ms < FORM_AGAIN_MS);
    const bool fresh = s.fresh || s.making;
    if (due) {
        s.form_wait = true;
        s.form_ms = t;
        s.fresh = false;
    }
    unlock();
    if (!due) {
        return;
    }
    zb_network_t n;
    cJSON *doc = nb_settings_load("zigbee");
    const bool back = !fresh && doc && bridge_network_get(doc, &n);
    cJSON_Delete(doc);
    if (back) {
        links_load();
    } else {
        links_forget();
    }
    lock();
    if (back) {
        ESP_LOGI(TAG, "Bringing the Zigbee network back from the settings");
        n.frame_counter += COUNTER_MARGIN;
        links_give(&n);
        zb_net_form(&n, true);
    } else {
        s.making = true;
        zb_net_form_new();
    }
    unlock();
}

// ---- Files ------------------------------------------------------------------------

static zb_dev_t *zigbee_at(int i)
{
    zb_dev_t *d = zb_net_devices();
    for (; d && i; i--) {
        d = d->next;
    }
    return d;
}

static bool save_list(const char *file, zb_dev_t *(*at)(int))
{
    FILE *f = s.erased ? NULL : nb_fs_begin(file);
    if (!f) {
        return s.erased;
    }
    bool ok = true;
    const uint32_t rev = s.full_rev;
    for (int i = 0; ok; i++) {
        // One at a time: writing takes long, and presses must not wait.
        lock();
        zb_dev_t *d = at(i);
        cJSON *o = d ? zb_dev_json(d, true) : NULL;
        ok = rev == s.full_rev; // one was removed: the next would be left out
        unlock();
        if (!d) {
            break;
        }
        char *text = o ? cJSON_PrintUnformatted(o) : NULL;
        if (text && strlen(text) > LINE_BYTES - 2) {
            // It couldn't be read back. What it reported comes again, its
            // name and the rest wouldn't.
            cJSON *e;
            cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(o, "eps"))
            {
                cJSON_DeleteItemFromObjectCaseSensitive(e, "values");
            }
            cJSON_free(text);
            text = cJSON_PrintUnformatted(o);
        }
        ok = ok && text && fprintf(f, "%s\n", text) > 0;
        cJSON_free(text);
        cJSON_Delete(o);
    }
    return nb_fs_commit(file, f, ok) == ESP_OK;
}

static void save_devices(void)
{
    // The bridge's task and a restart may both want to.
    xSemaphoreTake(s.save_lock, portMAX_DELAY);
#if CONFIG_NB_BOARD_EMULATOR
    const UBaseType_t own = uxTaskPriorityGet(NULL);
#endif
#ifdef USE_BLUETOOTH_KEYS
    if (!s.erased) {
        keys_save();
    }
#endif
    if (!s.erased) {
        names_save();
        relays_save();
        carrier_save();
#ifdef USE_ZIGBEE_REPEATER
        near_save();
#endif
    }
    // The sensors first: once they have a file, those in the other don't count.
    bool ok = save_list(SENSORS_FILE, sensors_at);
    if (!s.off) {
        ok = save_list(DEVICES_FILE, zigbee_at) && ok;
    }
#if CONFIG_NB_BOARD_EMULATOR
    if (uxTaskPriorityGet(NULL) != own) { // the tests look for this
        ESP_LOGW(TAG, "The files went on at priority %u", (unsigned)uxTaskPriorityGet(NULL));
    }
#endif
    xSemaphoreGive(s.save_lock);
    if (!ok) {
        lock();
        if (!s.dirty) { // or something changed since, and it is tried soon
            s.dirty = true;
            s.dirty_ms = now_ms() + AGAIN_MS;
        }
        unlock();
    }
}

static const char *save_groups(void)
{
    xSemaphoreTake(s.save_lock, portMAX_DELAY);
    const char *why = s.erased ? "storage" : groups_save();
    xSemaphoreGive(s.save_lock);
    return why;
}

// Never with the lock: the bridge's task would wait for the flash.
static bool write_text(const char *file, const char *text, size_t len)
{
    xSemaphoreTake(s.save_lock, portMAX_DELAY);
    const bool ok = !s.erased && nb_fs_write(file, text, len) == ESP_OK;
    xSemaphoreGive(s.save_lock);
    return ok;
}

#ifdef USE_TUYA_SETTINGS
static void save_kinds(cJSON *news)
{
    xSemaphoreTake(s.save_lock, portMAX_DELAY);
    s.erased ? cJSON_Delete(news) : kinds_put(news);
    xSemaphoreGive(s.save_lock);
}
#endif

// Writing takes seconds in a large home, and keys, lamps and messages mustn't
// wait for it: a task of its own, for as long as it takes.
static void write_files(void)
{
    if (s.starts) {
        xSemaphoreTake(s.save_lock, portMAX_DELAY);
        s.erased ? cJSON_free(s.starts) : restarts_write(s.starts);
        s.starts = NULL;
        xSemaphoreGive(s.save_lock);
    }
    if (s.save) {
        s.save = false;
        save_devices();
    }
#ifdef USE_TUYA_SETTINGS
    if (s.kinds) {
        save_kinds(s.kinds);
        s.kinds = NULL;
    }
#endif
    if (s.groups) {
        s.groups = false;
        save_groups();
    }
    if (s.names) {
        s.names = false;
        xSemaphoreTake(s.save_lock, portMAX_DELAY);
        if (!s.erased) {
            names_save();
        }
        xSemaphoreGive(s.save_lock);
    }
    if (s.relays) {
        s.relays = false;
        xSemaphoreTake(s.save_lock, portMAX_DELAY);
        if (!s.erased) {
            relays_save();
        }
        xSemaphoreGive(s.save_lock);
    }
    if (s.carrier) {
        s.carrier = false;
        xSemaphoreTake(s.save_lock, portMAX_DELAY);
        if (!s.erased) {
            carrier_save();
#ifdef USE_ZIGBEE_REPEATER
            near_save();
#endif
        }
        xSemaphoreGive(s.save_lock);
    }
    s.writing = false;
}

static void files_task(void *arg)
{
    (void)arg;
    write_files();
    vTaskDelete(NULL);
}

// Which kinds to take from it. False when there is no such file.
static bool load_list(const char *path, bool zigbee, bool ble)
{
    FILE *f = fopen(path, "r");
    char *line = f ? malloc(LINE_BYTES) : NULL;
    int bad = 0;
#ifdef USE_HA_DISCOVERY
    // Values are stored before a restart that was meant, and else once an hour.
    const char *why = nb_sys_recorded_restart_reason();
    const bool saved = *why && strcmp(why, "zigbee_silent") && strcmp(why, "rollback") && strcmp(why, "wifi_needed") &&
                       strcmp(why, "no_network");
#endif
    while (line && fgets(line, LINE_BYTES, f)) {
        cJSON *o = cJSON_Parse(line);
        if (o && !(cJSON_IsTrue(get(o, "ble")) || get(o, "lan") ? ble : zigbee)) {
            cJSON_Delete(o);
            continue;
        }
        zb_dev_t *d = o ? zb_dev_from_json(o) : NULL;
        if (!d || !(d->ble ? sensors_add(d) : zb_net_add(d))) {
            zb_dev_free(d);
            bad++;
        } else {
#ifdef USE_HA_DISCOVERY
            if (!saved) {
                zb_ha_stale(d);
            }
#endif
            touch(d);
        }
        cJSON_Delete(o);
    }
    free(line);
    if (f) {
        fclose(f);
    }
    if (bad) {
        ESP_LOGE(TAG, "%d devices in %s could not be read", bad, path);
    }
    return f != NULL;
}

static void load_devices(void)
{
    const bool own = load_list(NB_FS_DIR "/" SENSORS_FILE, false, true);
    if (!own || !s.off) {
        load_list(NB_FS_DIR "/" DEVICES_FILE, !s.off, !own);
    }
    if (s.off) {
        s.off_names = cJSON_CreateArray();
        s.n_off = stored(keep_names, NULL);
    }
    ESP_LOGI(TAG, "%d Zigbee devices%s and %d others known", s.off ? s.n_off : zb_net_count(),
             s.off ? ", at rest," : "", sensors_count());
}

static void load_rules(void)
{
    char where[48];
    char *text = nb_fs_read(RULES_FILE, RULES_MAX_BYTES, NULL);
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    const char *why = doc ? nb_rules_set(doc, where, sizeof(where)) : text ? "not JSON" : NULL;
    if (why) {
        ESP_LOGE(TAG, "The stored triggers can't be used: %s at %s", why, doc ? where : "-");
        cJSON_Delete(doc);
    }
    s.rules_bytes = nb_rules_doc() ? strlen(text) : 0;
    s.rules_rev = esp_random() >> 8;
    if (!nb_rules_doc()) {
        cJSON *none = cJSON_Parse("{\"rules\":[],\"links\":[]}");
        nb_rules_set(none, where, sizeof(where));
    }
    free(text);
}

static void load_driver(const char *file, size_t size, void *ctx)
{
    (void)size;
    int *n = ctx;
    char path[64];
    int line;
    const char *why = "file";
    size_t len = 0;
    if (++*n > DRIVERS_MAX || snprintf(path, sizeof(path), DRIVERS_DIR "/%s", file) >= (int)sizeof(path)) {
        return;
    }
    char *text = nb_fs_read(path, DRIVER_MAX_BYTES, &len);
    zb_driver_t *d = text ? zb_driver_parse(file, text, len, &line, &why) : NULL;
    if (d) {
        zb_driver_add(&s.drivers, d);
    } else {
        ESP_LOGW(TAG, "Driver %s can't be used: %s", file, why);
    }
    free(text);
}

void nb_bridge_save(void)
{
    if (s.save_lock && zb_net_count() + sensors_count()) {
        save_devices();
    }
}

static void remove_driver(const char *file, size_t size, void *ctx)
{
    (void)size;
    (void)ctx;
    char path[64];
    if (snprintf(path, sizeof(path), DRIVERS_DIR "/%s", file) < (int)sizeof(path)) {
        nb_fs_remove(path);
    }
}

static void remove_file(const char *file, size_t size, void *ctx)
{
    (void)size;
    *(bool *)ctx |= nb_fs_remove(file) == ESP_OK;
}

bool nb_bridge_erase(void)
{
    lock();
    s.erased = true;
    ha_leave();
    zb_net_leave();
    unlock();
    vTaskDelay(pdMS_TO_TICKS(2000)); // the radio leaves
    // Or it couldn't: asleep, starting, or without an answer.
    const bool later = s.off || zb_net_state() != ZB_RADIO_NO_NETWORK;
    xSemaphoreTake(s.save_lock, portMAX_DELAY); // and a save under way ends
    // All there is, also what other versions keep, and what was read of
    // another bridge and never used: its network's key.
    nb_fs_list(DRIVERS_DIR, remove_driver, NULL);
    for (bool some = true; some;) { // a list may miss one while others go
        some = false;
        nb_fs_list("", remove_file, &some);
    }
    xSemaphoreGive(s.save_lock);
    return later;
}

void nb_bridge_erased(void)
{
    nb_sys_set_str(LEAVE, "1");
}

// ---- What the Zigbee network tells ---------------------------------------------------

static void h_lock(void *c)
{
    (void)c;
    lock();
}

static void h_unlock(void *c)
{
    (void)c;
    unlock();
}

static int64_t h_utc(void *c)
{
    (void)c;
    return nb_net_time_synced() ? (int64_t)time(NULL) : 0;
}

static int32_t h_offset(void *c)
{
    (void)c;
    return nb_net_tz_offset_now() * 60;
}

static uint32_t h_now(void *c)
{
    (void)c;
    return now_ms();
}

#ifdef USE_HOME
static void home_press(const char *ieee, uint8_t ep, const char *press)
{
    const int is = s.home ? zb_home_press(press) : -1;
    if (is >= 0) {
        s.home->press(ieee, ep, is);
    }
}

static void home_gone(const zb_dev_t *d)
{
    char ieee[17];
    zb_ieee_text(ieee, d->ieee);
    if (s.home) {
        s.home->gone(ieee);
    }
}
#else
#define home_press(ieee, ep, press) ((void)0)
#define home_gone(d) ((void)0)
#endif

// tele/<bridge>/<device>/<attribute>, as the old bridge's zb_sensor.be.
static void h_values(void *c, zb_dev_t *d, uint8_t ep, uint16_t group, const cJSON *values, bool command)
{
    (void)c;
    (void)group;
    char ieee[17];
    zb_ieee_text(ieee, d->ieee);
    touch(d);
    const cJSON *v;
    cJSON_ArrayForEach(v, values)
    {
        double amount;
        const char *p = command || !strcmp(v->string, "Click") ? nb_rules_press(v->string, v, &amount) : NULL;
        if (p) {
            // The page shows it: "this is the button you just pressed".
            s.press[s.press_at].rev = s.pressed = s.rev;
            s.press[s.press_at].ep = ep;
            strlcpy(s.press[s.press_at].dev, ieee, sizeof(s.press[0].dev));
            strlcpy(s.press[s.press_at].press, p, sizeof(s.press[0].press));
            s.press_at = (uint8_t)((s.press_at + 1) % PRESSES);
            ha_press(d, ep, p, amount);
            home_press(ieee, ep, p);
        }
    }
    topics_alone(d, values);
    // Before the triggers, so that what one of them does to a lamp because its
    // key was pressed meets it as it is now.
    const uint8_t hops = command ? 0 : nb_rules_answers(ieee, ep, values);
    if (!command) {
        circuits_values(d, ep, values, hops);
    }
    nb_rules_values(ieee, ep, values, command, hops);
}

static void h_message(void *c, zb_dev_t *d, uint8_t ep, const char *json)
{
    (void)c;
    topics_message(d, ep, json);
}

int64_t bridge_utc(void)
{
    return h_utc(NULL);
}

void bridge_values(zb_dev_t *d, uint8_t ep, const cJSON *values, bool command)
{
    h_values(NULL, d, ep, 0, values, command);
}

void bridge_message(zb_dev_t *d, uint8_t ep, const char *json)
{
    h_message(NULL, d, ep, json);
}

static void h_event(void *c, zb_event_t ev, zb_dev_t *d)
{
    (void)c;
    switch (ev) {
    case ZB_EV_STATE:
        // Told once more when it is known which network it is.
        if (s.said != (int)zb_net_state() + 1) {
            s.said = (int)zb_net_state() + 1;
            ESP_LOGI(TAG, "Zigbee: %s", zb_radio_state_name(zb_net_state()));
        }
        s.news = ++s.rev;
        if (zb_net_state() == ZB_RADIO_ONLINE) {
            s.online_ms = now_ms();
            s.form_wait = false;
            links_done();
        }
        break;
    case ZB_EV_READY:
        names_device_ready(d);
        groups_device_ready(d);
        touch(d);
        store_soon();
        break;
    case ZB_EV_NAMING:
        topics_drop(&s.was);
        s.was = topics_was(d);
        s.was_of = d;
        break;
    case ZB_EV_JOINED:
    case ZB_EV_CHANGED:
    case ZB_EV_LEFT:
        if (s.was_of == d) {
            s.was_of = NULL;
            topics_now(&s.was, d);
        }
        touch(d);
        store_soon();
        break;
    case ZB_EV_HEARD:
        bridge_heard(d);
        break;
    case ZB_EV_PERMIT:
        s.news = ++s.rev;
        break;
    case ZB_EV_REMOVED:
        s.was_of = NULL;
        topics_drop(&s.was);
        s.was = topics_was(d);
        topics_now(&s.was, NULL);
        ha_gone(d);
        home_gone(d);
        relays_gone(d);
        s.full_rev = ++s.rev;
        store_soon();
        break;
    default:
        s.rev++;
        break;
    }
}

// ---- What triggers do ------------------------------------------------------------------

static bool r_command(void *c, const char *dev, uint8_t ep, uint16_t group, const char *cmd, const uint32_t v[3], int n)
{
    (void)c;
    zb_target_t t = {.ep = ep, .group = group};
    if (dev && !(t.dev = device(dev))) {
        ESP_LOGW(TAG, "Not sent: %s", s.off ? "its device rests with the Zigbee network" : "a trigger is about a device that isn't here any more");
        return false;
    }
    const char *why = zb_net_command(&t, cmd, v, n);
    if (why) {
        ESP_LOGW(TAG, "Not sent: %s: %s", cmd, why);
    }
    return !why;
}

static void r_web(void *c, const char *url, bool any)
{
    (void)c;
    out_web(url, any);
}

static void r_mqtt(void *c, const char *topic, const char *payload, bool retain)
{
    (void)c;
    nb_mqtt_publish_raw(topic, payload, retain);
}

// One that is among the devices is told as a device: it is asked again without an
// answer, and what it says is known.
static void yeelight(const char *host, const char *what, int bright)
{
    bool taken;
    yeelights_host(host, what, bright, &taken);
    if (!taken) {
        out_yeelight(host, what, bright);
    }
}

static void r_yeelight(void *c, const char *host, const char *what, int bright)
{
    (void)c;
    yeelight(host, what, bright);
}

static const cJSON *r_value(void *c, const char *dev, uint8_t ep, const char *attr)
{
    (void)c;
    const zb_dev_t *d = device(dev);
    if (!d) {
        return NULL;
    }
    const cJSON *v = NULL;
    for (int i = 0; i < d->n_ep && !v; i++) {
        if (!ep || d->ep[i].id == ep) {
            v = get(d->ep[i].values, attr);
        }
    }
    return v;
}

static void r_ran(void *c, const char *id, const char *name)
{
    (void)c;
    ESP_LOGI(TAG, "Trigger: %s", *name ? name : id);
    s.rev++;
}

// ---- MQTT commands -------------------------------------------------------------------------

static cJSON *done(const char *command)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, command, "Done");
    return o;
}

#ifdef USE_YEELIGHT
// A Yeelight's address by the name it has in the triggers' document,
// "yeelights":[{"name","host"}], or among the devices; an address works as it is.
static const char *yeelight_host(const char *name)
{
    const cJSON *y;
    cJSON_ArrayForEach(y, get(nb_rules_doc(), "yeelights"))
    {
        const cJSON *n = get(y, "name"), *h = get(y, "host");
        if (cJSON_IsString(n) && cJSON_IsString(h) && !strcmp(n->valuestring, name)) {
            return h->valuestring;
        }
    }
    uint8_t ep;
    const zb_dev_t *d = sensors_find(name, &ep);
    return d && d->lan ? d->lan : name;
}

static uint32_t yeelight_power(const cJSON *v)
{
    return cJSON_IsNumber(v) ? (uint32_t)v->valuedouble : cJSON_IsString(v) ? zb_cmnd_number(v->valuestring) : 2;
}

// {"device":"<name>","power":1}, as the old bridge's script took it, and like
// there "on" is at full brightness; or {"<name>":0|1|2}.
static cJSON *cmnd_yeelight(const char *payload)
{
    static const char *const WHAT[] = {"off", "on", "toggle"};
    cJSON *in = cJSON_Parse(payload), *o = cJSON_CreateObject();
    const cJSON *v, *name = get(in, "device");
    if (cJSON_IsString(name)) {
        const char *host = yeelight_host(name->valuestring);
        const uint32_t n = yeelight_power(get(in, "power"));
        cJSON *r = cJSON_AddObjectToObject(o, "YeeLight");
        cJSON_AddStringToObject(r, "name", name->valuestring);
        cJSON_AddStringToObject(r, "ip", host);
        cJSON_AddStringToObject(r, "method", n < 2 ? "setPower" : "toggle");
        cJSON_AddNumberToObject(r, "power", n < 2 ? n : 2);
        yeelight(host, WHAT[n < 3 ? n : 2], 100);
    } else {
        cJSON_AddStringToObject(o, "YeeLight", in && in->child ? "Done" : "Error");
        cJSON_ArrayForEach(v, in)
        {
            const uint32_t n = yeelight_power(v);
            if (v->string) {
                yeelight(yeelight_host(v->string), WHAT[n < 3 ? n : 2], 0);
            }
        }
    }
    cJSON_Delete(in);
    return o;
}
#endif

static cJSON *on_command(const char *command, const char *payload)
{
    lock();
    const char *why;
    cJSON *o = zb_cmnd(command, payload);
    if (!o && ha_command(command, payload, &why)) {
        o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, command, why ? why : "Done");
    } else if (!o && !strcasecmp(command, "Event")) {
        char name[64];
        const char *eq = strchr(payload, '=');
        snprintf(name, sizeof(name), "%.*s", (int)(eq ? eq - payload : (int)strlen(payload)), payload);
        nb_rules_event(name, eq ? eq + 1 : "");
        o = done("Event");
#ifdef USE_YEELIGHT
    } else if (!o && !strcasecmp(command, "YeeLight")) {
        o = cmnd_yeelight(payload);
#endif
    }
    unlock();
    return o;
}

cJSON *nb_bridge_ask(const char *command, const char *payload)
{
    return s.off || strncasecmp(command, "ZbStatus", 8) ? NULL : on_command(command, payload);
}

// ---- The task ----------------------------------------------------------------------------------

static void watchdog_tick(uint32_t t)
{
    if (zb_net_state() != ZB_RADIO_ONLINE) {
        return;
    }
    uint32_t quiet = t - s.online_ms, ago = UINT32_MAX;
    int n = 0; // of those that answer when they are asked
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (d->heard) {
            n += !d->sleepy;
            ago = t - d->heard_ms < ago ? t - d->heard_ms : ago;
        }
    }
    // The radio being online anew is no sign that it hears anybody.
    if (s.radio_restarted && ago < t - s.restarted_ms) {
        s.radio_restarted = false;
    }
    quiet = ago < quiet ? ago : quiet;
    if (n < SILENT_DEVICES || quiet < SILENT_MS - ASK_FOR_MS) {
        return;
    }
    if (quiet < SILENT_MS) {
        // A home where nothing happens isn't a radio that is deaf.
        if (t - s.asked_ms >= ASK_EVERY_MS) {
            s.asked_ms = t;
            zb_dev_t *d = zigbee_at(s.ask_at++);
            s.ask_at = d ? s.ask_at : 0;
            if (d && !d->sleepy && d->node != 0xFFFF) {
                zb_net_ping(d);
            }
        }
    } else if (!s.radio_restarted) {
        ESP_LOGW(TAG, "No Zigbee device heard for 30 minutes; restarting the radio");
        s.radio_restarted = true;
        s.restarted_ms = t;
        zb_net_restart_radio();
    } else {
        ESP_LOGE(TAG, "Still no Zigbee device heard; restarting the bridge");
        nb_sys_set_restart_reason("zigbee_silent");
        esp_restart();
    }
}

// In place of the radio while Zigbee is off. The chip is held in reset, so
// that it doesn't keep up a network nobody listens to.
static void off_start(const zb_port_t *port, const zb_radio_events_t *ev)
{
    (void)port;
    radio_sleep();
    ev->state(ev->ctx, ZB_RADIO_OFF);
}

static void off_stop(void)
{
}

static void off_poll(uint32_t wait_ms)
{
    vTaskDelay(pdMS_TO_TICKS(wait_ms));
}

// Nothing else is called but online or without a network.
static const zb_radio_t RADIO_OFF = {.name = "off", .start = off_start, .stop = off_stop, .poll = off_poll};

// The state in words; "disabled" is the switch, "off" a radio that failed.
static const char *state_name(void)
{
    const zb_radio_state_t st = zb_net_state();
    return !s.off || st != ZB_RADIO_OFF ? zb_radio_state_name(st) : s.repeater ? s.rp.state : "disabled";
}

#ifdef USE_ZIGBEE_REPEATER
int bridge_neighbors(uint16_t *node, int max)
{
    int n = 0;
    for (; n < s.rp_n_near && n < max; n++) {
        node[n] = s.rp_near[n].node;
    }
    return n;
}

bool bridge_self(uint8_t ieee[8], uint16_t *node)
{
    memcpy(ieee, s.rp_ieee, 8);
    *node = s.rp_node;
    return s.repeater && !strcmp(state_name(), "online");
}
#endif

// Between the page and the driver, which only this task may call.
static void repeater_tick(void)
{
#ifdef USE_ZIGBEE_REPEATER
    lock();
    const char what = s.rp_do;
    const uint16_t pan = s.rp_pan;
    const bool map = s.rp_map;
    s.rp_do = 0;
    unlock();
    if (what == 's') {
        zb_router_search();
    } else if (what == 'j') {
        zb_router_join(pan);
    } else if (what == 'l') {
        zb_router_leave();
    } else if (what == 't') {
        zb_router_test();
    }
    if (map) {
        zb_router_map();
    }
    const zb_router_status_t *st = zb_router_status();
    const zb_neighbor_t *near;
    const int n = st->looked != s.rp.looked ? zb_router_near(&near, false) : -1; // that task's own until here
    lock();
    if (strcmp(st->state, "online")) {
        s.rp_on_ms = 0;
    } else if (!s.rp_on_ms) {
        s.rp_on_ms = now_ms() | 1;
    }
    s.rp = *st;
    s.rp.test.running |= s.rp_do == 't'; // asked for meanwhile
    s.rp_map &= !map;
    if (n >= 0) {
        free(s.rp_near);
        s.rp_near = n ? malloc((size_t)n * sizeof(*near)) : NULL;
        s.rp_n_near = s.rp_near ? n : 0;
        if (s.rp_near) {
            memcpy(s.rp_near, near, (size_t)n * sizeof(*near));
        }
    }
    zb_router_self_t me;
    zb_router_self(&me);
    memcpy(s.rp_ieee, me.ieee, 8);
    s.rp_node = me.node;
    unlock();
    carrier_tick();
#endif
}

static zb_dev_t *h_find(void *c, const char *name, uint8_t *ep)
{
    (void)c;
    return sensors_find(name, ep);
}

static const char *h_command(void *c, zb_dev_t *d, const char *name, const uint32_t v[3], int n)
{
    (void)c;
    return d->lan ? yeelights_command(d, name, v, n) : lamps_command(d, name, v, n);
}

static bool h_unheard(void *c, zb_dev_t *d, bool power)
{
#ifdef USE_CIRCUITS
    if (circuits_unheard(c, d, power)) {
        return true;
    }
#endif
    (void)c;
    (void)power;
    return sensors_asked(d);
}

#ifdef USE_GROUPS_FOUND
static void h_groups(void *c, zb_dev_t *d, uint8_t ep, const uint16_t *ids, int n)
{
    (void)c;
    groups_found(d, ep, ids, n);
}
#else
#define h_groups NULL
#endif

static void leave_tick(void)
{
    const zb_radio_state_t st = zb_net_state();
    s.making &= st != ZB_RADIO_ONLINE;
    if (s.leave && st == ZB_RADIO_ONLINE) {
        zb_net_leave();
    } else if (s.leave && st == ZB_RADIO_NO_NETWORK) {
        ESP_LOGI(TAG, "The radio is out of its network of before");
        s.fresh = s.leave == '1';
        s.making = false;
        s.form_wait = false;
        s.leave = 0;
        nb_sys_set_str(LEAVE, "0");
    } else if (s.fresh && st == ZB_RADIO_ONLINE && now_ms() - s.leave_ms >= 2000) {
        // A new network was asked for, but leaving failed, or the old one was
        // just being brought back. Left standing, the wish would be carried
        // out whenever the radio loses its network, with every device paired.
        s.leave_ms = now_ms();
        zb_net_leave();
    }
}

static void bridge_task(void *arg)
{
    (void)arg;
    static const zb_host_t HOST = {.lock = h_lock, .unlock = h_unlock, .utc = h_utc, .utc_offset = h_offset,
                                   .values = h_values, .message = h_message, .event = h_event,
                                   .find = h_find, .command = h_command, .route = circuits_route,
                                   .unheard = h_unheard, .groups = h_groups,
#ifdef USE_WIFI_BACKUP
                                   .relayed = relays_there, .relay = relays_send, .router = relays_told,
#endif
    };
#ifdef USE_ZIGBEE_ZNP
    const zb_radio_t *radio = &zb_radio_znp;
#else
    const zb_radio_t *radio = &zb_radio_ezsp;
#endif
#ifdef USE_ZIGBEE_REPEATER
    if (s.repeater) {
        radio = &zb_radio_router;
    }
    carrier_start(s.repeater);
    near_start(s.repeater);
    zb_walk_host(lock, unlock, bridge_utc);
#endif
    zb_net_start(s.off && !s.repeater ? &RADIO_OFF : radio, radio_port(), &HOST);
    s.values_ms = now_ms() + VALUES_EVERY_MS;
    uint32_t polled = 0, locked = 0;
    bool up = false;
    for (;;) {
        // The radio's own start takes some seconds, in which it says nothing.
        const uint32_t ended = now_ms(), turn = s.alive_ms && up ? ended - s.alive_ms : 0;
        s.longest_ms = turn > s.longest_ms ? turn : s.longest_ms;
        if (turn > 2000) {
            ESP_LOGW(TAG, "Nothing went on for %u ms: %u with the radio, %u waiting for others", (unsigned)turn,
                     (unsigned)(polled - s.alive_ms), (unsigned)(locked - polled));
        }
        up = s.off || zb_net_state() == ZB_RADIO_ONLINE;
        s.alive_ms = now_ms();
        zb_net_poll(20);
        polled = now_ms();
        if (zb_net_held()) {
            vTaskDelay(pdMS_TO_TICKS(20)); // it didn't wait for the radio
        } else if (s.repeater) {
            repeater_tick();
        }
        lock();
        const uint32_t t = locked = now_ms();
        zb_network_t n;
        if (!s.counted && (s.off || (zb_net_state() == ZB_RADIO_ONLINE && zb_net_network(&n)))) {
            s.counted = true;
            nb_rules_online();
        }
        nb_rules_tick();
        if (!s.erased) {
            groups_tick();
        }
        circuits_tick();
        topics_tick();
        ha_tick();
        sensors_tick();
        lamps_tick();
        yeelights_tick();
        relays_tick();
        leave_tick();
        keep_network();
        watchdog_tick(t);
        if (!s.writing) {
            s.starts = restarts_due();
            s.save = (s.dirty && after(t, s.dirty_ms + SAVE_AFTER_MS)) || after(t, s.values_ms);
            if (s.save) {
                s.dirty = false;
                s.values_ms = t + VALUES_EVERY_MS;
            }
            s.groups = groups_due();
            s.names = names_due();
            s.relays = relays_due();
            s.carrier = carrier_due();
#ifdef USE_ZIGBEE_REPEATER
            s.carrier |= near_due();
#endif
#ifdef USE_TUYA_SETTINGS
            s.kinds = zb_net_settings_learned();
#endif
            s.writing = s.starts || s.save || s.groups || s.names || s.relays || s.carrier || s.kinds;
            if (s.writing && xTaskCreate(files_task, "files", FILES_STACK, NULL, 3, NULL) != pdPASS) {
                unlock();
                write_files(); // without the room for it, here
                lock();
            }
        }
        const nb_bridge_news_t news = {.rev = s.rev, .full = s.full_rev, .news = s.news, .press = s.pressed};
        unlock();
        if (s.on_turn) {
            s.on_turn(&news);
        }
#ifdef USE_HOME
        if (s.home) {
            s.home->turn(news.rev);
        }
#endif
        form_tick();
        yeelights_poll();
        relays_poll();
    }
}

void nb_bridge_on_turn(void (*f)(const nb_bridge_news_t *news))
{
    s.on_turn = f;
}

uint32_t nb_bridge_longest_ms(void)
{
    return s.longest_ms;
}

bool nb_bridge_idle(void)
{
    lock();
    bool busy = zb_net_permit_left() || zb_net_map()->running || zb_net_held();
#ifdef USE_ZIGBEE_REPEATER
    busy = busy || s.rp_map || zb_walk(true);
#endif
#ifdef USE_DEVICE_UPDATES
    busy = busy || zb_net_ota_busy(); // a restart would end it
#endif
    unlock();
    return !busy;
}

bool nb_bridge_stuck(void)
{
    // Read before the clock: another core sets it, and it must never be the later one.
    const uint32_t was = s.alive_ms;
    return was && now_ms() - was > STUCK_MS;
}

// Every board has the switch: a bridge that hands its home to another one goes
// off first.
static bool zigbee_wanted(const cJSON *doc)
{
    return nb_json_bool(doc, "on", true);
}

bool bridge_zigbee_on(void)
{
    static int8_t on = -1; // as it was at the start: a change restarts the bridge
    if (on < 0) {
        cJSON *doc = nb_settings_load("zigbee");
        // Never into a network whose old bridge may still run (AFTER).
        strlcpy(s.after, nb_json_str(doc, AFTER, ""), sizeof(s.after));
        on = zigbee_wanted(doc) && !s.after[0];
#ifdef USE_ZIGBEE_REPEATER
        s.as_repeater = nb_json_bool(doc, "repeater", false);
        s.repeater = on && s.as_repeater;
#endif
        cJSON_Delete(doc);
    }
    return on;
}

esp_err_t nb_bridge_start(void)
{
    // Not a mutex: whoever writes takes the lock as well, inherits this task's
    // priority there, and would keep it until everything is written.
    s.save_lock = xSemaphoreCreateBinary();
    if (s.save_lock) {
        xSemaphoreGive(s.save_lock);
    }
    s.lock = xSemaphoreCreateMutex();
    if (!s.lock || !s.save_lock) {
        return ESP_ERR_NO_MEM;
    }
    s.off = !bridge_zigbee_on() || s.repeater;
    s.rp.state = "starting";
    s.rp.error = "";
    char left[4] = "";
    s.leave = nb_sys_get_str(LEAVE, left, sizeof(left)) && (left[0] == '1' || left[0] == '2') ? left[0] : 0;
    // Revisions start anywhere, so that a page left open notices the restart.
    uint32_t r;
    radio_port()->random(NULL, (uint8_t *)&r, sizeof(r));
    s.rev = s.full_rev = (r & 0x3FFFFFFF) + 1;
    out_start();
    static const nb_rules_host_t RULES = {.command = r_command, .web = r_web, .mqtt = r_mqtt, .yeelight = r_yeelight,
                                          .value = r_value, .utc = h_utc, .utc_offset = h_offset, .now_ms = h_now,
                                          .ran = r_ran};
    lock();
    int n = 0;
    nb_fs_list(DRIVERS_DIR, load_driver, &n);
    s.own_drivers = zb_driver_own();
    zb_net_drivers(s.drivers, s.own_drivers);
    load_devices();
    if (!s.off) {
        relays_load();
    }
    groups_load();
    names_load();
    move_load();
    nb_rules_start(&RULES);
    load_rules();
    s.full_rev = s.rev;
    sensors_start();
    restarts_note();
    unlock();
    nb_mqtt_set_command_handler(on_command);
    return xTaskCreatePinnedToCore(bridge_task, "zigbee", 10240, NULL, 10, NULL, 1) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

// ---- For the page --------------------------------------------------------------------------------

static void put_open(cJSON *o, uint16_t pan, uint8_t channel, uint8_t lqi)
{
    char t[8];
    snprintf(t, sizeof(t), "0x%04X", pan);
    cJSON_AddStringToObject(o, "pan", t);
    cJSON_AddNumberToObject(o, "channel", channel);
    cJSON_AddNumberToObject(o, "lqi", lqi);
}

static void repeater_json(cJSON *o)
{
    cJSON_AddStringToObject(o, "error", s.rp.error);
    cJSON_AddNumberToObject(o, "left", s.rp.left);
    if (!strcmp(s.rp.state, "choosing")) {
        cJSON *a = cJSON_AddArrayToObject(o, "networks");
        for (int i = 0; i < s.rp.n_open; i++) {
            cJSON *n = cJSON_CreateObject();
            put_open(n, s.rp.open[i].pan, s.rp.open[i].channel, s.rp.open[i].lqi);
            cJSON_AddItemToArray(a, n);
        }
    } else if (s.rp.channel) {
        char t[20];
        put_open(o, s.rp.pan, s.rp.channel, s.rp.lqi);
        cJSON_AddBoolToObject(o, "direct", s.rp.direct);
        cJSON_AddNumberToObject(o, "children", s.rp.children);
        cJSON_AddNumberToObject(o, "near", s.rp.n_near);
        snprintf(t, sizeof(t), "0x%04X", s.rp_node);
        cJSON_AddStringToObject(o, "node", t);
        zb_ieee_text(t, s.rp_ieee);
        cJSON_AddStringToObject(o, "ieee", t);
        snprintf(t, sizeof(t), "0x%04X", s.rp.hop);
        s.rp.hop == 0xFFFF ? cJSON_AddNullToObject(o, "via") : cJSON_AddStringToObject(o, "via", t);
        s.rp.rssi ? cJSON_AddNumberToObject(o, "rssi", s.rp.rssi) : cJSON_AddNullToObject(o, "rssi");
        s.rp.silent_s == UINT32_MAX ? cJSON_AddNullToObject(o, "silent_s") : cJSON_AddNumberToObject(o, "silent_s", s.rp.silent_s);
        cJSON_AddNumberToObject(o, "power", s.rp.power);
#ifdef USE_ZIGBEE_REPEATER
        char name[ZB_NAME_MAX + 1];
        if (s.rp.hop != 0xFFFF && near_name(s.rp.hop, name, sizeof(name)) && name[0]) {
            cJSON_AddStringToObject(o, "via_name", name);
        }
        if (s.rp_on_ms) {
            cJSON_AddNumberToObject(o, "online_s", (now_ms() - s.rp_on_ms) / 1000);
        }
        near_json(o);
#endif
        const zb_router_test_t *q = &s.rp.test;
        if (q->running || q->sent) {
            cJSON *a = cJSON_AddObjectToObject(o, "test");
            cJSON_AddBoolToObject(a, "running", q->running);
            cJSON_AddNumberToObject(a, "sent", q->sent);
            cJSON_AddNumberToObject(a, "answered", q->answered);
            if (q->answered) {
                cJSON_AddNumberToObject(a, "avg", q->avg);
                cJSON_AddNumberToObject(a, "min", q->min);
                cJSON_AddNumberToObject(a, "max", q->max);
            }
        }
    }
    carrier_json(o);
}

cJSON *nb_bridge_zigbee_json(void)
{
    cJSON *o = cJSON_CreateObject();
    lock();
    cJSON_AddBoolToObject(o, "on", bridge_zigbee_on());
    cJSON_AddBoolToObject(o, "repeater", s.repeater);
    cJSON_AddStringToObject(o, "role", nb_bridge_role());
    cJSON_AddStringToObject(o, "state", state_name());
    cJSON_AddStringToObject(o, "firmware", s.repeater && s.rp.version ? s.rp.version : zb_net_version());
    cJSON_AddStringToObject(o, "firmware_file", nb_bridge_radio_format());
    cJSON_AddNumberToObject(o, "devices", s.off ? s.n_off : zb_net_count());
    if (s.after[0]) {
        cJSON_AddStringToObject(o, "after", s.after);
    }
    cJSON_AddNumberToObject(o, "permit", zb_net_permit_left());
    zb_network_t n;
    if (zb_net_network(&n)) {
        char t[20];
        cJSON_AddNumberToObject(o, "channel", n.channel);
        snprintf(t, sizeof(t), "0x%04X", n.pan);
        cJSON_AddStringToObject(o, "pan", t);
        zb_ieee_text(t, zb_net_ieee());
        cJSON_AddStringToObject(o, "ieee", t);
    }
    if (s.repeater) {
        repeater_json(o);
    }
    unlock();
    return o;
}

static void census_of(const zb_dev_t *d, nb_census_t *out, nb_census_cb each, void *ctx)
{
#ifdef USE_CIRCUITS
    out->circuits += d->fed != NULL;
#endif
    each(ctx, d->lan ? "wifi" : d->ble ? "bluetooth" : "zigbee", zb_dev_kind(d), d->manuf, d->model);
}

void nb_bridge_census(nb_census_t *out, nb_census_cb each, void *ctx)
{
    memset(out, 0, sizeof(*out));
    lock();
    out->zigbee = s.repeater ? "repeater" : s.off ? "off" : zb_net_state() == ZB_RADIO_ONLINE ? "online" : "offline";
    strlcpy(out->radio, s.repeater && s.rp.version ? s.rp.version : zb_net_version(), sizeof(out->radio));
    out->bluetooth = sensors_listening();
    out->triggers = cJSON_GetArraySize(get(nb_rules_doc(), "rules"));
    out->links = cJSON_GetArraySize(get(nb_rules_doc(), "links"));
    out->groups = groups_count();
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        census_of(d, out, each, ctx);
    }
    for (int i = 0; i < sensors_count(); i++) {
        census_of(sensors_at(i), out, each, ctx);
    }
    unlock();
}

#ifdef USE_HOME

static void home_copy(const zb_dev_t *d, zb_home_app_t app, bool rests, nb_bridge_home_t *out)
{
    zb_home_part_t parts[ZB_HOME_PARTS];
    const int64_t utc = h_utc(NULL);
    const bool dark = !rests && circuits_dark(d);
    memset(out, 0, sizeof(*out));
    zb_ieee_text(out->ieee, d->ieee);
    strlcpy(out->name, d->name ? d->name : "", sizeof(out->name));
    strlcpy(out->model, d->model, sizeof(out->model));
    strlcpy(out->manuf, d->manuf, sizeof(out->manuf));
    const bool known = d->ready || d->known; // one that is read anew stays what it was
    out->ready = known;
    out->zigbee = !d->ble;
    // As for Home Assistant: one that sleeps isn't away, nor a lamp without power.
    out->there = !rests && (!d->failed || d->sleepy || dark);
    out->battery = (int8_t)zb_home_battery(d);
    const int64_t quiet = utc && d->seen ? (utc - d->seen) / 86400 : -1;
    out->quiet = (int16_t)(quiet > INT16_MAX ? INT16_MAX : quiet < -1 ? 0 : dark ? 0 : quiet);
    out->n = known ? (uint8_t)zb_home_parts(d, app, parts) : 0;
    out->no = known && !out->n ? zb_home_why_not(d) : NULL;
    for (int i = 0; i < out->n; i++) {
        const zb_ep_t *e = zb_dev_ep((zb_dev_t *)d, parts[i].ep);
        out->part[i].is = parts[i];
        zb_home_state(d, &parts[i], dark, &out->part[i].state);
        strlcpy(out->part[i].name, e && e->name ? e->name : "", sizeof(out->part[i].name));
        out->part[i].both = zb_key_both(d, parts[i].ep);
    }
}

typedef struct {
    zb_home_app_t app;
    nb_bridge_home_t *d;
    void (*each)(void *ctx, const nb_bridge_home_t *d);
    void *ctx;
} home_walk_t;

static bool home_stored(void *ctx, const char *line)
{
    const home_walk_t *w = ctx;
    cJSON *o = cJSON_Parse(line);
    zb_dev_t *d = o ? zb_dev_from_json(o) : NULL;
    cJSON_Delete(o);
    if (d) {
        home_copy(d, w->app, true, w->d);
        zb_dev_free(d);
        w->each(w->ctx, w->d);
    }
    return true;
}

bool nb_bridge_home(zb_home_app_t app, uint32_t since, uint32_t *now, void (*each)(void *ctx, const nb_bridge_home_t *d), void *ctx)
{
    const home_walk_t w = {.app = app, .d = malloc(sizeof(*w.d)), .each = each, .ctx = ctx};
    lock();
    const uint32_t full = s.full_rev;
    const bool all = since < full || since > s.rev || !since;
    *now = s.rev;
    unlock();
    if (!w.d) {
        *now = since;
        return false;
    }
    for (int i = 0;; i++) {
        lock();
        const zb_dev_t *d = dev_at(i);
        const bool tell = d && (all || d->rev > since);
        if (tell) {
            home_copy(d, app, false, w.d);
        }
        unlock();
        if (!d) {
            break;
        }
        if (tell) {
            each(ctx, w.d);
        }
    }
    if (all && s.off) {
        stored(home_stored, (void *)&w);
    }
    free(w.d);
    // One that went meanwhile moved the others up by a place.
    lock();
    const bool whole = s.full_rev == full;
    unlock();
    return whole;
}

bool nb_bridge_home_online(void)
{
    return !resting() && zb_net_state() == ZB_RADIO_ONLINE;
}

static zb_dev_t *home_device(const char *ieee, uint8_t ep, const char **why)
{
    zb_dev_t *d = device(ieee);
    *why = !d ? missing() : !zb_dev_ep(d, ep) ? "no_endpoint" : NULL;
    return *why ? NULL : d;
}

const char *nb_bridge_home_light(const char *ieee, uint8_t ep, const zb_light_t *want)
{
    const char *why;
    lock();
    const zb_target_t t = {.dev = home_device(ieee, ep, &why), .ep = ep};
    why = t.dev ? zb_light_tell(&t, want) : why;
    unlock();
    return why;
}

const char *nb_bridge_home_cover(const char *ieee, uint8_t ep, int open)
{
    const char *why;
    lock();
    const zb_target_t t = {.dev = home_device(ieee, ep, &why), .ep = ep};
    why = t.dev ? zb_home_cover(&t, open) : why;
    unlock();
    return why;
}

void nb_bridge_home_hook(const nb_bridge_home_hooks_t *hooks)
{
    s.home = hooks;
}

#endif

// Whether the settings have the bridge's own network, as it is now. Joining
// another one overwrites it in the radio.
static bool network_safe(cJSON *doc)
{
    zb_network_t n;
    if (zb_net_network(&n)) {
        network_fill(&n, doc);
        bridge_network_put(doc, &n);
    }
    static const uint8_t NONE[ZB_KEY_LEN];
    return bridge_network_get(doc, &n) && memcmp(n.key, NONE, ZB_KEY_LEN);
}

const char *nb_bridge_zigbee_set(const cJSON *body, bool *restart)
{
    const cJSON *on = get(body, "on"), *rp = get(body, "repeater");
    if ((on && !cJSON_IsBool(on)) || (rp && !cJSON_IsBool(rp)) || (!on && !rp)) {
        return "bad_request";
    }
    const char *why = NULL;
    lock(); // keep_network() writes the same document
    cJSON *doc = nb_settings_load_obj("zigbee");
    if (!doc) {
        why = "storage";
    } else if (cJSON_IsTrue(on) && strcmp(nb_json_str(doc, AFTER, ""), nb_json_str(body, AFTER, ""))) {
        why = "changed"; // nobody has said yet that this old bridge is unplugged
#ifndef USE_ZIGBEE_REPEATER
    } else if (cJSON_IsTrue(rp)) {
        why = "not_supported";
#endif
    } else if (cJSON_IsTrue(rp) && !s.repeater && !network_safe(doc)) {
        why = "offline";
    } else {
        if (rp) {
            nb_json_set_bool(doc, "repeater", cJSON_IsTrue(rp));
        }
        if (on) {
            nb_json_set_bool(doc, "on", cJSON_IsTrue(on));
            if (cJSON_IsTrue(on)) {
                cJSON_DeleteItemFromObjectCaseSensitive(doc, AFTER);
            }
        }
    }
    const bool now_on = zigbee_wanted(doc);
    *restart = !why && (now_on != bridge_zigbee_on() || (now_on && nb_json_bool(doc, "repeater", false) != s.repeater));
    if (!why && nb_settings_save("zigbee", doc) != ESP_OK) {
        why = "storage";
    }
    if (!why && !*restart) { // with one, it changes with everything else
        s.as_repeater = nb_json_bool(doc, "repeater", false);
    }
    cJSON_Delete(doc);
    unlock();
    return why;
}

const char *nb_bridge_role(void)
{
    return s.as_repeater ? "repeater" : "coordinator";
}

const char *nb_bridge_repeater(const cJSON *body)
{
    const cJSON *what = get(body, "do"), *pan = get(body, "pan");
    const char *why = NULL;
    lock();
    const char *st = state_name();
    const cJSON *on = get(body, "on");
    if (cJSON_IsString(what) && !strcmp(what->valuestring, "carry")) {
#ifdef USE_WIFI_CARRIER
        why = !cJSON_IsBool(on) ? "bad_request" : NULL;
        if (!why) {
            carrier_set(cJSON_IsTrue(on));
        }
#else
        (void)on;
        why = "not_supported";
#endif
    } else if (!cJSON_IsString(what) || !what->valuestring[0] || !strchr("sjlt", what->valuestring[0])) {
        why = "bad_request";
    } else if (!s.repeater || (what->valuestring[0] == 't'   ? strcmp(st, "online") || s.rp.hop == 0xFFFF
                               : what->valuestring[0] == 'l' ? strcmp(st, "online") && strcmp(st, "resuming")
                                                             : strcmp(st, "no_network") && strcmp(st, "choosing"))) {
        why = "offline";
    } else {
        s.rp_do = what->valuestring[0];
        if (s.rp_do == 't' && !s.rp.test.running) {
            s.rp.test = (zb_router_test_t){.running = true}; // not the last one's result until it begins
        }
        s.rp_pan = cJSON_IsString(pan) ? (uint16_t)strtoul(pan->valuestring, NULL, 0) : 0;
    }
    unlock();
    return why;
}

static bool send_json(nb_sink_t out, void *ctx, const char *before, cJSON *o)
{
    char *text = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    bool ok = text && (!*before || out(ctx, before, strlen(before))) && out(ctx, text, strlen(text));
    cJSON_free(text);
    return ok;
}

#ifdef USE_ZIGBEE_REPEATER
// Whom it hears in that network. False: it is on none.
bool nb_bridge_near(nb_sink_t out, void *ctx)
{
    static const char *const TYPE[] = {"coordinator", "router", "end"};
    lock();
    const bool there = s.repeater && !strcmp(state_name(), "online");
    const int n = there ? s.rp_n_near : 0;
    zb_neighbor_t *near = n ? malloc((size_t)n * sizeof(*near)) : NULL;
    if (near) {
        memcpy(near, s.rp_near, (size_t)n * sizeof(*near));
    }
    unlock();
    if (!there) {
        return false;
    }
    bool ok = out(ctx, "{\"devices\":[", 12);
    for (int i = 0; ok && near && i < n; i++) {
        char t[112], ieee[20], name[ZB_NAME_MAX + 1];
        zb_ieee_text(ieee, near[i].ieee);
        const int type = !near[i].node ? 0 : near[i].type < 3 ? near[i].type : 1; // an EFR32 takes the coordinator for a router
        const int k = snprintf(t, sizeof(t), "%s{\"node\":\"0x%04X\",\"type\":\"%s\",\"lqi\":%u,\"ieee\":\"%s\"", i ? "," : "",
                               near[i].node, TYPE[type], near[i].lqi, ieee);
        ok = out(ctx, t, (size_t)k);
        lock();
        const bool named = near_name(near[i].node, name, sizeof(name)) && name[0];
        unlock();
        cJSON *j = named ? cJSON_CreateString(name) : NULL;
        ok = ok && (!j || send_json(out, ctx, ",\"name\":", j)) && out(ctx, "}", 1);
    }
    if (ok) {
        out(ctx, "]}", 2);
    }
    free(near);
    return true;
}
#endif

typedef struct {
    nb_sink_t out;
    void *ctx;
    bool first, ok;
} lines_t;

static bool send_line(void *ctx, const char *line)
{
    lines_t *l = ctx;
    l->ok = (l->first || l->out(l->ctx, ",", 1)) && l->out(l->ctx, line, strlen(line));
    l->first = false;
    return l->ok;
}

void nb_bridge_devices(uint32_t since, nb_bridge_asked_t how, nb_sink_t out, void *ctx)
{
    char head[160];
    lock();
    bool all = since < s.full_rev || since > s.rev;
    cJSON *presses = cJSON_CreateArray();
    for (int i = 0; i < PRESSES && since; i++) {
        int k = (s.press_at + i) % PRESSES;
        if (s.press[k].rev > since && s.press[k].dev[0]) {
            cJSON *p = cJSON_CreateObject();
            cJSON_AddStringToObject(p, "dev", s.press[k].dev);
            cJSON_AddNumberToObject(p, "ep", s.press[k].ep);
            cJSON_AddStringToObject(p, "press", s.press[k].press);
            cJSON_AddItemToArray(presses, p);
        }
    }
    if (how == NB_LOOKS) {
        yeelights_looked();
    }
    snprintf(head, sizeof(head), "{\"rev\":%u,\"all\":%s,%s\"state\":\"%s\",\"permit\":%d,\"presses\":", (unsigned)s.rev,
             all ? "true" : "false", how == NB_NOT_WAITED ? "\"waited\":false," : "", s.repeater ? "repeater" : state_name(),
             zb_net_permit_left());
    unlock();
    bool ok = send_json(out, ctx, head, presses) && out(ctx, ",\"devices\":[", 12);
    bool first = true;
    for (int i = 0; ok; i++) {
        lock();
        zb_dev_t *d = dev_at(i);
        cJSON *o = NULL;
        if (d && (all || d->rev > since)) {
            o = zb_dev_json(d, true);
            cJSON_AddBoolToObject(o, "failed", d->failed);
#ifdef USE_READ_LATER
            const char *reads = zb_net_later_state(d);
            if (reads) {
                cJSON_AddStringToObject(o, "reads", reads);
            }
#endif
            if (d->paired_again) {
                cJSON_AddNumberToObject(o, "paired_again", d->paired_again);
            }
#ifdef USE_DEVICE_UPDATES
            if (zb_net_ota_can(d)) {
                cJSON_AddTrueToObject(o, "firmware");
            }
#endif
#ifdef USE_TUYA_SETTINGS
            if (zb_net_settings_can(d)) {
                cJSON_AddTrueToObject(o, "settings");
            }
#endif
            if (d->lamp) {
                // Whoever knows its senders controls it: the page gets the count.
                cJSON_ReplaceItemInObjectCaseSensitive(o, "lamp", cJSON_CreateNumber(lamps_follows(d)));
            }
            circuits_json(d, o);
            relays_json(d, o);
            const char *locked = d->ble ? sensors_locked(d) : NULL;
            if (locked) {
                cJSON_AddStringToObject(o, "key", locked);
            }
            if (!d->ready) {
                cJSON_AddNumberToObject(o, "step", d->iv.stage);
                cJSON_AddBoolToObject(o, "asleep", d->iv.stalled);
            }
        }
        unlock();
        if (!d) {
            break;
        }
        if (o) {
            ok = send_json(out, ctx, first ? "" : ",", o);
            first = false;
        }
    }
    if (ok && all && s.off) {
        // What they are called, for the page's triggers and groups.
        lines_t l = {.out = out, .ctx = ctx, .first = first, .ok = true};
        stored(send_line, &l);
        ok = l.ok;
    }
    if (ok) {
        out(ctx, "]}", 2);
    }
}

const char *nb_bridge_map_scan(void)
{
    lock();
    bool ok;
#ifdef USE_ZIGBEE_REPEATER
    if (s.repeater) {
        ok = !strcmp(state_name(), "online");
        s.rp_map |= ok && !zb_walk(true); // the radio's task draws it
    } else
#endif
    {
        ok = zb_net_map_scan() || zb_net_map()->running;
    }
    unlock();
    return ok ? NULL : "offline";
}

#ifdef USE_ZIGBEE_REPEATER
// Who is in the other network: [address, kind, name], the name as far as it was read
// from the coordinator.
static bool send_nodes(nb_sink_t out, void *ctx, const zb_walk_node_t *nodes, int n, uint16_t self)
{
    static const char *const TYPE[] = {"coordinator", "router", "end", "unknown"};
    char t[64], name[ZB_NAME_MAX + 1];
    int k = snprintf(t, sizeof(t), ",\"self\":%u,\"nodes\":[", self);
    bool ok = out(ctx, t, (size_t)k);
    for (int i = 0; ok && i < n; i++) {
        k = snprintf(t, sizeof(t), "%s[%u,\"%s\"", i ? "," : "", nodes[i].node, TYPE[nodes[i].type & 3]);
        ok = out(ctx, t, (size_t)k);
        lock();
        const bool named = near_name(nodes[i].node, name, sizeof(name)) && name[0];
        unlock();
        cJSON *j = named ? cJSON_CreateString(name) : NULL;
        ok = ok && (!j || send_json(out, ctx, ",", j)) && out(ctx, "]", 1);
    }
    return ok && out(ctx, "]", 1);
}
#endif

void nb_bridge_map(nb_sink_t out, void *ctx, bool live)
{
    // Copied out: it is some kilobytes, and sending takes a while.
    lock();
    const zb_map_t *all = zb_net_map(), *next = live ? zb_net_map_next() : NULL;
    bool running = all->running;
    int asked = all->asked, total = all->total;
#ifdef USE_ZIGBEE_REPEATER
    const zb_walk_t *walk = NULL;
    if (s.repeater) {
        const zb_walk_t *now = zb_walk(true);
        walk = now && live ? now : zb_walk(false);
        all = &zb_walk(false)->map;
        next = now && live ? &now->map : NULL;
        running = now || s.rp_map;
        asked = now ? now->map.asked : s.rp_map ? 0 : all->asked;
        total = now ? now->map.total : s.rp_map ? 0 : all->total;
    }
    const int nn = walk ? walk->n_nodes : 0;
    const uint16_t self = nn ? walk->nodes[0].node : 0;
    zb_walk_node_t *nodes = nn ? malloc((size_t)nn * sizeof(*nodes)) : NULL;
    if (nodes) {
        memcpy(nodes, walk->nodes, (size_t)nn * sizeof(*nodes));
    }
#endif
    const zb_map_t *m = next ? next : all;
    int nl = m->n_links, nr = m->n_routes, ns = m->n_silent;
    zb_link_t *links = nl ? malloc((size_t)nl * sizeof(*links)) : NULL;
    zb_route_t *routes = nr ? malloc((size_t)nr * sizeof(*routes)) : NULL;
    uint16_t *silent = ns ? malloc((size_t)ns * sizeof(*silent)) : NULL;
    if (links) {
        memcpy(links, m->links, (size_t)nl * sizeof(*links));
    }
    if (routes) {
        memcpy(routes, m->routes, (size_t)nr * sizeof(*routes));
    }
    if (silent) {
        memcpy(silent, m->silent, (size_t)ns * sizeof(*silent));
    }
    const int64_t at = all->at;
    unlock();
    char t[128];
    int n = snprintf(t, sizeof(t), "{\"running\":%s,\"live\":%s,\"asked\":%d,\"total\":%d,\"at\":%lld,\"silent\":[",
                     running ? "true" : "false", next ? "true" : "false", asked, total, (long long)at);
    bool ok = out(ctx, t, (size_t)n);
    for (int i = 0; ok && silent && i < ns; i++) {
        n = snprintf(t, sizeof(t), "%s%u", i ? "," : "", silent[i]);
        ok = out(ctx, t, (size_t)n);
    }
    free(silent);
    ok = ok && out(ctx, "]", 1);
#ifdef USE_ZIGBEE_REPEATER
    if (s.repeater) {
        ok = ok && send_nodes(out, ctx, nodes, nodes ? nn : 0, self);
    }
    free(nodes);
#endif
    // [from, to, lqi, relation]
    char *buf = malloc(1024);
    size_t k = 0;
    if (ok && buf) {
        k = (size_t)snprintf(buf, 1024, ",\"links\":[");
        for (int i = 0; ok && links && i < nl; i++) {
            k += (size_t)snprintf(buf + k, 1024 - k, "%s[%u,%u,%u,%u]", i ? "," : "", links[i].from, links[i].to,
                                  links[i].lqi, links[i].rel);
            if (k > 960) {
                ok = out(ctx, buf, k);
                k = 0;
            }
        }
        k += (size_t)snprintf(buf + k, 1024 - k, "],\"routes\":[");
        for (int i = 0; ok && routes && i < nr; i++) {
            k += (size_t)snprintf(buf + k, 1024 - k, "%s[%u,%u,%u]", i ? "," : "", routes[i].from, routes[i].to,
                                  routes[i].via);
            if (k > 960) {
                ok = out(ctx, buf, k);
                k = 0;
            }
        }
        k += (size_t)snprintf(buf + k, 1024 - k, "]}");
        if (ok) {
            out(ctx, buf, k);
        }
    }
    free(buf);
    free(links);
    free(routes);
}

const char *nb_bridge_permit(int seconds)
{
    lock();
    const char *why = zb_net_state() == ZB_RADIO_ONLINE ? NULL : "offline";
    if (!why) {
        zb_net_permit((uint8_t)(seconds < 0 ? 0 : seconds > 254 ? 254 : seconds));
    }
    unlock();
    return why;
}

// What a change says of the name of an endpoint, 0 for the device; NULL: nothing.
static const cJSON *wanted(int ep, const cJSON *name, const cJSON *eps)
{
    const cJSON *e;
    cJSON_ArrayForEach(e, eps)
    {
        if (ep && atoi(e->string ? e->string : "") == ep) {
            return e;
        }
    }
    return ep ? NULL : name;
}

static void complain(cJSON *wrong, int ep, const zb_dev_t *who, int at)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "ep", ep);
    if (who) {
        char ieee[20];
        zb_ieee_text(ieee, who->ieee);
        cJSON_AddStringToObject(o, "dev", ieee);
        cJSON_AddNumberToObject(o, "at", at);
    }
    cJSON_AddItemToArray(wrong, o);
}

// Each name that can't be goes into wrong, and who has it. Those of the device
// itself count as they will be afterwards, so that two keys can change theirs;
// one that stays as it is is never in the way of the others being stored.
static const char *names_check(const zb_dev_t *d, const cJSON *name, const cJSON *eps, cJSON *wrong)
{
    const cJSON *e;
    bool strange = false;
    if (name && (!cJSON_IsString(name) || !zb_name_valid(name->valuestring))) {
        complain(wrong, 0, NULL, 0);
    }
    cJSON_ArrayForEach(e, eps)
    {
        const int id = atoi(e->string ? e->string : "");
        if (id < 1 || id > 255 || !zb_dev_ep((zb_dev_t *)d, (uint8_t)id)) {
            strange = true;
        } else if (!cJSON_IsString(e) || !zb_name_valid(e->valuestring)) {
            complain(wrong, id, NULL, 0);
        }
    }
    if (strange || cJSON_GetArraySize(wrong)) {
        return cJSON_GetArraySize(wrong) ? "name" : "no_endpoint";
    }
    bool fresh[ZB_EP_MAX + 1];
    const char *after[ZB_EP_MAX + 1];
    for (int i = 0; i <= d->n_ep; i++) {
        const char *was = i ? d->ep[i - 1].name : d->name;
        e = wanted(i ? d->ep[i - 1].id : 0, name, eps);
        after[i] = e ? e->valuestring : was ? was : "";
        fresh[i] = e && *e->valuestring && strcasecmp(e->valuestring, was ? was : "");
    }
    for (int i = 0; i <= d->n_ep; i++) {
        const int ep = i ? d->ep[i - 1].id : 0;
        const zb_dev_t *who = NULL;
        int at = 0;
        bool no = fresh[i] && taken(after[i], d, ep, &who, &at);
        for (int k = 0; k <= d->n_ep && fresh[i] && !no; k++) {
            no = k != i && (!fresh[k] || k < i) && !strcasecmp(after[i], after[k]);
            who = no ? d : NULL;
            at = no && k ? d->ep[k - 1].id : 0;
        }
        if (no) {
            complain(wrong, ep, who, at);
        }
    }
    return cJSON_GetArraySize(wrong) ? "name_taken" : NULL;
}

const char *nb_bridge_device_edit(const char *ieee, const cJSON *body, cJSON *wrong)
{
    const char *why = NULL;
    lock();
    zb_dev_t *d = device(ieee);
    const cJSON *name = get(body, "name"), *eps = get(body, "eps"), *mqtt = get(body, "mqtt"), *e;
    const cJSON *fed = get(body, "fed"), *others = get(body, "others"), *relay = get(body, "relay");
    why = d ? names_check(d, name, eps, wrong) : missing();
    if (!why && mqtt) {
        why = topics_check(mqtt);
    }
    if (!why) {
        why = circuits_check(d, fed, others);
    }
    if (!why) {
        why = relays_check(d, relay);
    }
    if (!why) {
        topics_was_t was = topics_was(d);
        if (mqtt) {
            topics_set(d, mqtt);
        }
        if (name) {
            if (d->ble) {
                sensors_name(d, name->valuestring);
            } else {
                zb_name_set(&d->name, name->valuestring);
            }
        }
        cJSON_ArrayForEach(e, eps)
        {
            zb_name_set(&zb_dev_ep(d, (uint8_t)atoi(e->string))->name, e->valuestring);
        }
        topics_now(&was, d);
        circuits_set(d, fed, others);
        relays_set(d, relay);
        touch(d);
        store_soon();
    }
    unlock();
    return why;
}

const char *nb_bridge_device_remove(const char *ieee)
{
    lock();
    zb_dev_t *d = device(ieee);
    const bool here = d;
    if (d && d->ble) {
        ESP_LOGI(TAG, "Removing %s", d->name);
        topics_was_t was = topics_was(d);
        ha_gone(d);
        home_gone(d);
        sensors_remove(d);
        topics_now(&was, NULL);
        s.full_rev = ++s.rev;
        store_soon();
    } else if (d) {
        ESP_LOGI(TAG, "Removing 0x%04X", d->node);
        zb_net_remove(d);
    }
    unlock();
    return here ? NULL : missing();
}

const char *nb_bridge_device_interview(const char *ieee)
{
    lock();
    zb_dev_t *d = device(ieee);
    const bool ble = d && d->ble;
#ifdef USE_TUYA_SETTINGS
    char kind[80] = "";
#endif
    if (d && !ble) {
#ifdef USE_TUYA_SETTINGS
        zb_net_settings_kind(d, kind, sizeof(kind));
#endif
        zb_net_interview(d);
        touch(d);
    }
    unlock();
#ifdef USE_TUYA_SETTINGS
    cJSON *forget = *kind ? cJSON_CreateObject() : NULL;
    cJSON_AddNullToObject(forget, kind);
    save_kinds(forget);
#endif
    return ble ? "receive_only" : d ? NULL : missing();
}

static int command_values(const cJSON *body, uint32_t v[3])
{
    const cJSON *x;
    int n = 0;
    memset(v, 0, 3 * sizeof(v[0]));
    cJSON_ArrayForEach(x, get(body, "v"))
    {
        if (n < 3 && cJSON_IsNumber(x) && x->valuedouble >= 0 && x->valuedouble <= UINT32_MAX) {
            v[n++] = (uint32_t)x->valuedouble;
        }
    }
    return n;
}

const char *nb_bridge_group_command(const cJSON *body)
{
    const cJSON *cmd = get(body, "cmd");
    const double id = number(body, "id", 0);
    if (!cJSON_IsString(cmd) || id < 1 || id > 65527) {
        return "bad_request";
    }
    uint32_t v[3];
    const int n = command_values(body, v);
    const zb_target_t t = {.group = (uint16_t)id};
    lock();
    const char *why = s.off ? resting() : groups_known(t.group) ? zb_net_command(&t, cmd->valuestring, v, n) : "group";
    unlock();
    return why;
}

#ifdef USE_TUYA_SETTINGS

cJSON *nb_bridge_device_settings_json(const char *ieee)
{
    lock();
    const zb_dev_t *d = device(ieee);
    cJSON *o = d ? zb_net_settings_json(d) : NULL;
    unlock();
    return o;
}

const char *nb_bridge_device_settings_ask(const char *ieee, bool anew)
{
    char kind[80] = "";
    lock();
    zb_dev_t *d = device(ieee);
    if (d) {
        zb_net_settings_kind(d, kind, sizeof(kind));
    }
    unlock();
    char *known = d && !anew ? kinds_find(kind) : NULL;
    lock();
    d = device(ieee);
    const char *why = d ? zb_net_settings_ask(d, known) : missing();
    unlock();
    free(known);
    return why;
}

const char *nb_bridge_device_settings_set(const char *ieee, const cJSON *body)
{
    const cJSON *key = get(body, "key"), *value = get(body, "value");
    if (!cJSON_IsString(key) || !cJSON_IsNumber(value) || value->valuedouble < 0 || value->valuedouble > 255) {
        return "bad_request";
    }
    lock();
    zb_dev_t *d = device(ieee);
    const char *why = d ? zb_net_settings_set(d, key->valuestring, (uint8_t)number(body, "ep", 0),
                                              (uint32_t)value->valuedouble)
                        : missing();
    unlock();
    return why;
}

#endif

#ifdef USE_READ_LATER

cJSON *nb_bridge_device_reads_json(const char *ieee)
{
    lock();
    const zb_dev_t *d = device(ieee);
    cJSON *o = d ? zb_net_later_json(d) : NULL;
    unlock();
    return o;
}


const char *nb_bridge_device_reads_begin(const char *ieee, const cJSON *body)
{
    zb_later_t what[ZB_LATER_MAX];
    int n = 0;
    const cJSON *x;
    cJSON_ArrayForEach(x, get(body, "read"))
    {
        const cJSON *name = cJSON_IsObject(x) ? get(x, "name") : x;
        if (!cJSON_IsString(name) || n == ZB_LATER_MAX) {
            return "bad_request";
        }
        what[n++] = (zb_later_t){.name = name->valuestring, .ep = (uint8_t)number(x, "ep", 0)};
    }
    lock();
    zb_dev_t *d = device(ieee);
    const char *why = d ? zb_net_later_begin(d, what, n, cJSON_IsTrue(get(body, "often")))
                        : missing();
    if (d && !why) {
        bridge_heard(d);
    }
    unlock();
    return why;
}

const char *nb_bridge_device_reads_often(const char *ieee, bool on)
{
    lock();
    const zb_dev_t *d = device(ieee);
    const char *why = d ? zb_net_later_often(d, on) : missing();
    unlock();
    return why;
}

const char *nb_bridge_device_reads_end(const char *ieee)
{
    lock();
    zb_dev_t *d = device(ieee);
    const char *why = d ? NULL : missing();
    if (d) {
        zb_net_later_end(d);
        bridge_heard(d);
    }
    unlock();
    return why;
}

#endif

#ifdef USE_DEVICE_UPDATES

cJSON *nb_bridge_device_fw_json(const char *ieee)
{
    lock();
    const zb_dev_t *d = device(ieee);
    cJSON *o = d ? zb_net_ota_json(d) : NULL;
    unlock();
    return o;
}

const char *nb_bridge_device_fw_ask(const char *ieee)
{
    lock();
    zb_dev_t *d = device(ieee);
    const char *why = d ? zb_net_ota_ask(d) : missing();
    unlock();
    return why;
}

const char *nb_bridge_device_fw_check(const char *ieee)
{
    lock();
    const zb_dev_t *d = device(ieee);
    const char *why = d ? zb_net_ota_check(d) : missing();
    unlock();
    return why;
}

const char *nb_bridge_device_fw_begin(const char *ieee, const uint8_t *image, size_t len, void (*drop)(void *image))
{
    lock();
    zb_dev_t *d = device(ieee);
    const char *why = d ? zb_net_ota_begin(d, image, (uint32_t)len, drop) : missing();
    if (!d) {
        drop((void *)(uintptr_t)image);
    } else if (!why) {
        ESP_LOGI(TAG, "new firmware for %s, %u bytes", d->name ? d->name : ieee, (unsigned)len);
    }
    unlock();
    return why;
}

const char *nb_bridge_device_fw_stop(const char *ieee)
{
    lock();
    zb_dev_t *d = device(ieee);
    const char *why = d ? zb_net_ota_stop(d) : missing();
    unlock();
    return why;
}

void nb_bridge_device_fw_drop(void)
{
    lock();
    zb_net_ota_drop();
    unlock();
}

#else

void nb_bridge_device_fw_drop(void)
{
}

#endif

const char *nb_bridge_device_command(const char *ieee, const cJSON *body)
{
    lock();
    zb_target_t t = {.dev = device(ieee), .ep = (uint8_t)number(body, "ep", 0)};
    const cJSON *cmd = get(body, "cmd"), *read = get(body, "read"), *x;
    const char *why = NULL;
    if (!t.dev) {
        why = missing();
    } else if (t.dev->ble && !t.dev->lamp && !t.dev->lan && !cJSON_IsString(cmd)) {
        why = "receive_only";
    } else if (cJSON_IsString(cmd)) {
        uint32_t v[3];
        const int n = command_values(body, v);
        why = zb_net_command(&t, cmd->valuestring, v, n);
    } else if (cJSON_IsArray(read)) {
        const char *names[8];
        int n = 0;
        cJSON_ArrayForEach(x, read)
        {
            if (n < 8 && cJSON_IsString(x)) {
                names[n++] = x->valuestring;
            }
        }
        why = zb_net_read(&t, names, n);
    } else {
        why = "bad_request";
    }
    unlock();
    return why;
}

cJSON *nb_bridge_backup_json(void)
{
    cJSON *o = NULL, *doc = nb_settings_load("zigbee");
    zb_network_t n;
    lock();
    if (zb_net_network(&n)) {
        network_fill(&n, doc);
        o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "type", "namibridge32-zigbee");
        bridge_network_put(o, &n);
    }
    unlock();
    cJSON_Delete(doc);
    return o;
}

// The settings get the network; the radio leaves its own first, and form_tick()
// then brings this one up.
static bool to_follow(const zb_network_t *n, const char *after)
{
    cJSON *doc = nb_settings_load_obj("zigbee");
    if (doc) {
        bridge_network_put(doc, n);
        cJSON_DeleteItemFromObjectCaseSensitive(doc, AFTER);
        if (after) {
            cJSON_AddStringToObject(doc, AFTER, after);
        }
    }
    // The mark first: with it alone, the radio only leaves and comes back.
    const bool ok = doc && nb_sys_set_str(LEAVE, "2") == ESP_OK && nb_settings_save("zigbee", doc) == ESP_OK;
    if (ok) {
        memset(&s.kept, 0, sizeof(s.kept));
        s.leave = '2';
        strlcpy(s.after, after ? after : "", sizeof(s.after));
    }
    cJSON_Delete(doc);
    return ok;
}

bool bridge_is_in(const zb_network_t *n)
{
    zb_network_t now;
    bool have = zb_net_network(&now);
    if (!have && s.off) { // while Zigbee is off, ours is what the settings have
        cJSON *doc = nb_settings_load("zigbee");
        have = doc && bridge_network_get(doc, &now);
        cJSON_Delete(doc);
    }
    const bool is = have && now.pan == n->pan && now.channel == n->channel && !memcmp(now.key, n->key, ZB_KEY_LEN) &&
                    !memcmp(now.ext_pan, n->ext_pan, 8);
    memset(&now, 0, sizeof(now));
    return is;
}

int bridge_own(void)
{
    return s.off ? s.n_off : zb_net_count();
}

bool bridge_take_over(const zb_network_t *n, bool (*files)(void), const char *after)
{
    lock();
    const bool was = s.erased;
    s.erased = true; // of ours nothing is stored any more
    unlock();
    xSemaphoreTake(s.save_lock, portMAX_DELAY); // a save under way ends
    lock();
    cJSON *ours = nb_settings_load_obj("zigbee");
    const char mark = s.leave, text[2] = {mark, 0};
    // On a board that ran Tasmota itself the radio has it already.
    zb_network_t now;
    const bool same = bridge_is_in(n) && zb_net_network(&now) && !memcmp(now.ieee, n->ieee, 8);
    memset(&now, 0, sizeof(now));
    const bool ok = (same || to_follow(n, after)) && files();
    if (!ok && !same) { // ours goes on
        nb_settings_save("zigbee", ours);
        nb_sys_set_str(LEAVE, mark ? text : NULL);
        s.leave = mark;
        strlcpy(s.after, nb_json_str(ours, AFTER, ""), sizeof(s.after));
    }
    cJSON_Delete(ours);
    s.erased = ok || was;
    unlock();
    xSemaphoreGive(s.save_lock);
    return ok;
}

bool bridge_devices_from(const char *file)
{
    char from[48];
    snprintf(from, sizeof(from), NB_FS_DIR "/%s", file);
    return rename(from, NB_FS_DIR "/" DEVICES_FILE) == 0;
}

const char *nb_bridge_restore(const cJSON *body)
{
    zb_network_t n;
    if (s.off) {
        return resting(); // the radio must leave its own first
    }
    if (!bridge_network_get(body, &n)) {
        return "bad_backup";
    }
    links_forget(); // the devices of another network
    lock();
    const bool ok = to_follow(&n, NULL);
    unlock();
    return ok ? NULL : "storage";
}

#ifdef USE_THREAD
int nb_bridge_zigbee_channel(void)
{
    zb_network_t n;
    lock();
    const int ch = !s.off && zb_net_network(&n) ? n.channel : 0;
    unlock();
    return ch;
}
#endif

const char *nb_bridge_new_network(void)
{
    if (s.off) {
        return resting();
    }
    lock();
    const bool online = zb_net_state() == ZB_RADIO_ONLINE;
    if (online || zb_net_state() == ZB_RADIO_NO_NETWORK) {
        s.fresh = true;
        s.form_wait = false;
        if (online) {
            zb_net_leave();
        }
    }
    bool ok = s.fresh;
    unlock();
    return ok ? NULL : "offline";
}

char *nb_bridge_rules_text(void)
{
    char rev[24];
    lock();
    char *text = cJSON_PrintUnformatted(nb_rules_doc());
    size_t n = (size_t)snprintf(rev, sizeof(rev), "{\"rev\":%u", (unsigned)s.rules_rev);
    unlock();
    // In front of what is in it, and not into the document, which stays as it is.
    size_t len = text ? strlen(text) : 0;
    char *more = len > 1 ? realloc(text, len + n + 1) : NULL;
    if (!more) {
        cJSON_free(text);
        return NULL;
    }
    const bool none = more[1] == '}';
    memmove(more + n + !none, more + 1, len);
    memcpy(more, rev, n);
    if (!none) {
        more[n] = ',';
    }
    return more;
}

// Measured with 52 triggers: parsed they take six times their text, and to
// store them again takes eight times on top, as the old ones stay until the
// new ones are in. What went in once and couldn't be changed any more, not
// even to remove one, is refused from the start. With PSRAM this never counts.
const char *nb_bridge_rules_room(size_t bytes)
{
    const size_t free = heap_caps_get_free_size(MALLOC_CAP_8BIT), old = s.rules_bytes;
    const bool now = free > 8 * bytes + 8 * 1024;
    const bool again = bytes <= old || free + 6 * old > 14 * bytes + 16 * 1024;
    return now && again ? NULL : "memory";
}

const char *nb_bridge_rules_put(cJSON *doc, char *where, size_t where_len)
{
    // Only the web server's task changes the document, so nothing comes between.
    cJSON *rev = cJSON_DetachItemFromObjectCaseSensitive(doc, "rev");
    lock();
    const bool old = cJSON_IsNumber(rev) && rev->valuedouble != s.rules_rev;
    unlock();
    cJSON_Delete(rev);
    if (old) {
        cJSON_Delete(doc);
        return "changed";
    }
    char *text = cJSON_PrintUnformatted(doc);
    if (!text || strlen(text) > RULES_MAX_BYTES) {
        const char *no = text ? "too_large" : "memory";
        cJSON_free(text);
        cJSON_Delete(doc);
        return no;
    }
    lock();
    const char *why = nb_rules_set(doc, where, where_len);
    if (why) {
        cJSON_Delete(doc);
    } else {
        s.rules_bytes = strlen(text);
        s.rules_rev++;
    }
    unlock();
    if (!why && !write_text(RULES_FILE, text, strlen(text))) {
        why = "storage"; // in use, but gone after a restart
    }
    cJSON_free(text);
    return why;
}

const char *nb_bridge_place_put(const cJSON *place)
{
    char where[24] = "";
    if (!cJSON_IsObject(place)) {
        return "place";
    }
    if (nb_bridge_rules_room(s.rules_bytes)) {
        return "memory";
    }
    // Only the web server's task changes the document, so nothing comes between.
    lock();
    cJSON *doc = cJSON_Duplicate(nb_rules_doc(), true);
    unlock();
    if (!doc) {
        return "memory";
    }
    cJSON_DeleteItemFromObjectCaseSensitive(doc, "place");
    cJSON_AddItemToObject(doc, "place", cJSON_Duplicate(place, true));
    return nb_bridge_rules_put(doc, where, sizeof(where));
}

void nb_bridge_sun_json(cJSON *o)
{
    lock();
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(nb_rules_doc(), "place");
    if (p) {
        cJSON_AddItemToObject(o, "place", cJSON_Duplicate(p, true));
    }
    int rise, set;
    if (nb_rules_sun(&rise, &set)) {
        cJSON_AddNumberToObject(o, "sunrise", rise);
        cJSON_AddNumberToObject(o, "sunset", set);
    }
    unlock();
}

cJSON *nb_bridge_rules_status(void)
{
    lock();
    cJSON *o = nb_rules_status();
    unlock();
    return o;
}

const char *nb_bridge_rule_run(const char *id)
{
    lock();
    bool ok = nb_rules_run(id);
    unlock();
    return ok ? NULL : "no_rule";
}

cJSON *nb_bridge_groups_json(void)
{
    lock();
    cJSON *o = groups_json();
    unlock();
    return o;
}

const char *nb_bridge_groups_put(const cJSON *doc)
{
    lock();
    const char *why = groups_put(doc, s.off ? resting() : NULL);
    unlock();
    return why ? why : save_groups();
}

cJSON *nb_bridge_drivers_json(void)
{
    cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "drivers");
    lock();
    for (const zb_driver_t *d = s.drivers; d; d = zb_driver_next(d)) {
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "name", zb_driver_name(d));
        cJSON_AddNumberToObject(j, "rules", zb_driver_rules(d));
        int used = 0;
        for (zb_dev_t *z = zb_net_devices(); z; z = z->next) {
            used += z->model[0] && zb_driver_matches(d, z->model, z->manuf);
        }
        // While Zigbee rests its devices aren't there to be counted.
        if (!s.off) {
            cJSON_AddNumberToObject(j, "devices", used);
        }
        if (zb_driver_covered(d, s.own_drivers)) {
            cJSON_AddStringToObject(j, "builtin", "same");
        } else if (zb_driver_meets(d, s.own_drivers)) {
            cJSON_AddStringToObject(j, "builtin", "other");
        }
        cJSON_AddItemToArray(a, j);
    }
    a = s.own_drivers ? cJSON_AddArrayToObject(o, "builtin") : NULL;
    const char *model, *manuf;
    for (int i = 0; zb_driver_model(s.own_drivers, i, &model, &manuf); i++) {
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "model", model);
        cJSON_AddStringToObject(j, "manuf", manuf);
        int used = 0;
        for (zb_dev_t *z = zb_net_devices(); z; z = z->next) {
            used += z->model[0] && zb_driver_model_is(s.own_drivers, i, z->model, z->manuf);
        }
        if (!s.off) {
            cJSON_AddNumberToObject(j, "devices", used);
        }
        cJSON_AddItemToArray(a, j);
    }
    unlock();
    return o;
}

const char *nb_bridge_driver_put(const char *name, const char *text, size_t len, int *line)
{
    size_t n = strlen(name);
    char path[64];
    *line = 0;
    if (n < 4 || n > 40 || strcmp(name + n - 3, ".zb") || name[0] == '.' ||
        strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-.") != n) {
        return "file_name";
    }
    if (len > DRIVER_MAX_BYTES) {
        return "too_large";
    }
    const char *why = NULL;
    zb_driver_t *d = zb_driver_parse(name, text, len, line, &why);
    if (!d) {
        return why;
    }
    lock();
    int count = 0;
    bool there = false;
    for (const zb_driver_t *o = s.drivers; o; o = zb_driver_next(o)) {
        count++;
        there |= !strcmp(zb_driver_name(o), name);
    }
    unlock();
    // Only the web server's task changes them, so nothing comes between.
    snprintf(path, sizeof(path), DRIVERS_DIR "/%s", name);
    if (!there && count >= DRIVERS_MAX) {
        why = "too_many";
    } else if (!write_text(path, text, len)) {
        why = "storage";
    }
    if (why) {
        zb_driver_free(d);
        return why;
    }
    lock();
    ESP_LOGI(TAG, "Driver %s: %d rules", name, zb_driver_rules(d));
    zb_driver_add(&s.drivers, d);
    zb_net_drivers(s.drivers, s.own_drivers);
    unlock();
    return NULL;
}

const char *nb_bridge_driver_remove(const char *name)
{
    char path[64];
    lock();
    bool ok = zb_driver_remove(&s.drivers, name);
    zb_net_drivers(s.drivers, s.own_drivers);
    unlock();
    if (ok) {
        snprintf(path, sizeof(path), DRIVERS_DIR "/%s", name);
        nb_fs_remove(path);
    }
    return ok ? NULL : "no_driver";
}
