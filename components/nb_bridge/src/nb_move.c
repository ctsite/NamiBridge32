// SPDX-License-Identifier: GPL-3.0-or-later
//
// Taking the place of a Tasmota Zigbee bridge: its network, the coordinator's
// address and its devices with their names and link keys come here, and no
// device notices more than a short silence.
//
// Reading changes nothing there but the level of its log for a minute. What
// was read waits here in files, also through a restart, until the old bridge
// is off: two coordinators with one address would take each other's messages.
//
// Its answers may come in a file as well, from tools/tasmota_backup.py: for a
// board that ran Tasmota itself until just now, or a bridge that is gone.
//
//   move-file.jsonl      such a file, while it is read
//   move.json            the network, and what there is
//   move-devices.jsonl   becomes devices.jsonl
//   move-links.jsonl     becomes links.jsonl

#include "nb_bridge_i.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nb_fs.h"
#include "nb_net.h"
#include "zb_tasmota.h"

#ifdef USE_ZIGBEE_MOVE

#define NETWORK "move.json"
#define DEVICES "move-devices.jsonl"
#define LINKS_READ "move-links.jsonl"
#define ANSWERS "move-file.jsonl"
#define ANSWERS_MAX (192 * 1024)
#define LINE_MAX_LEN 4096
#define LINKS "links.jsonl"
#define MAX_DEVICES 200
#define MAX_LINKS 300           // entries a radio can have, most of them empty
#define TABLE 200               // and those that one with Tasmota's firmware has
#define COUNTER_UNKNOWN 0x10000000u // far ahead of any radio that ever ran
#define COUNTER_MARGIN 1000000u // what it may still send until it is off

static const char *TAG = "move";

// Kept under the bridge's lock.
static struct {
    bool running;
    const char *step, *error;
    int done, total, found;
    // What waits. devices < 0: nothing does.
    int devices, links;
    bool file; // read from a backup
    uint8_t channel;
    char host[72];
    int64_t at;
} s = {.devices = -1};

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

// ---- Link keys ------------------------------------------------------------------------

static bool links_write(const char *file, const zb_link_key_t *k, int n)
{
    FILE *f = nb_fs_begin(file);
    bool ok = f != NULL;
    for (int i = 0; ok && i < n; i++) {
        char id[17];
        zb_ieee_text(id, k[i].ieee);
        ok = fprintf(f, "{\"ieee\":\"%s\",\"rx\":%u,\"tx\":%u,\"key\":\"", id, (unsigned)k[i].rx, (unsigned)k[i].tx) > 0;
        for (int j = 0; ok && j < ZB_KEY_LEN; j++) {
            ok = fprintf(f, "%02X", k[i].key[j]) > 0;
        }
        ok = ok && fprintf(f, "\"}\n") > 0;
    }
    return f && nb_fs_commit(file, f, ok) == ESP_OK && ok;
}

static void links_drop(zb_link_key_t *k)
{
    if (k) {
        memset(k, 0, MAX_DEVICES * sizeof(*k));
        free(k);
    }
}

static zb_link_key_t *s_links;
static int s_n_links;

void links_done(void)
{
    links_drop(s_links);
    s_links = NULL;
    s_n_links = 0;
}

void links_load(void)
{
    links_done();
    FILE *f = fopen(NB_FS_DIR "/" LINKS, "r");
    s_links = f ? calloc(MAX_DEVICES, sizeof(*s_links)) : NULL;
    char line[160];
    while (s_links && s_n_links < MAX_DEVICES && fgets(line, sizeof(line), f)) {
        cJSON *o = cJSON_Parse(line);
        zb_link_key_t *k = &s_links[s_n_links];
        const cJSON *id = get(o, "ieee"), *rx = get(o, "rx"), *tx = get(o, "tx");
        if (cJSON_IsString(id) && zb_ieee_parse(k->ieee, id->valuestring) && cJSON_IsNumber(rx) && cJSON_IsNumber(tx) &&
            bridge_get_hex(o, "key", k->key, ZB_KEY_LEN)) {
            k->rx = (uint32_t)rx->valuedouble;
            k->tx = (uint32_t)tx->valuedouble;
            s_n_links++;
        }
        cJSON_Delete(o);
    }
    if (f) {
        fclose(f);
    }
}

void links_give(zb_network_t *n)
{
    for (int i = 0; i < s_n_links; i++) {
        const zb_dev_t *d = zb_net_by_ieee(s_links[i].ieee);
        s_links[i].node = d && d->node != 0xFFFF ? d->node : 0xFFFE;
    }
    n->keys = s_links;
    n->n_keys = s_n_links;
}

void links_forget(void)
{
    nb_fs_remove(LINKS);
}

// Read in the radio's task, written in the one that waits for it: -1 while
// there is nothing to write, since what an earlier update kept may still be
// all there is.
static zb_link_key_t *s_own;
static int s_n_own = -1;

void links_read(void)
{
    links_drop(s_own);
    s_own = calloc(MAX_DEVICES, sizeof(*s_own));
    s_n_own = s_own ? zb_net_links(s_own, MAX_DEVICES) : -1;
}

void links_keep(void)
{
    if (s_n_own >= 0) {
        ESP_LOGI(TAG, "%d link keys %s", s_n_own, links_write(LINKS, s_own, s_n_own) ? "kept" : "could not be kept");
    }
    links_drop(s_own);
    s_own = NULL;
    s_n_own = -1;
}

// ---- Reading the other bridge ---------------------------------------------------------

typedef struct {
    tas_from_t *from;
    FILE *file;                 // the answers are in there
    uint32_t log;               // read up to here
    const char *why;
    zb_network_t net;
    bool counter;               // it is known
    zb_link_key_t *k;
    int n_k, n_dev;
} reader_t;

static void progress(const reader_t *r, const char *step, int done, int total)
{
    bridge_lock();
    s.found = r->n_dev;
    s.step = step;
    s.done = done;
    s.total = total;
    bridge_unlock();
}

// A bridge with much to do lets a question pass now and then.
static bool lost(const char *why)
{
    return why && (!strcmp(why, "no_answer") || !strcmp(why, "no_reply"));
}

// The answer to a command in the file: {"cmd","answer"}, one in a line. They
// are in the order in which they are asked for, so each is looked for from
// where the last one was. NULL: it isn't there.
static cJSON *in_file(reader_t *r, const char *command)
{
    char *line = malloc(LINE_MAX_LEN);
    const long start = ftell(r->file);
    cJSON *answer = NULL;
    for (bool again = false; line && !answer;) {
        if (!fgets(line, LINE_MAX_LEN, r->file)) {
            if (again) {
                break;
            }
            again = true;
            rewind(r->file);
            continue;
        }
        if (strstr(line, command)) {
            cJSON *o = cJSON_Parse(line);
            const cJSON *cmd = get(o, "cmd");
            if (cJSON_IsString(cmd) && !strcmp(cmd->valuestring, command)) {
                answer = cJSON_DetachItemFromObjectCaseSensitive(o, "answer");
            }
            cJSON_Delete(o);
        }
        if (again && ftell(r->file) >= start) {
            break;
        }
    }
    if (line) {
        memset(line, 0, LINE_MAX_LEN);
        free(line);
    }
    return answer;
}

static cJSON *ask(reader_t *r, const char *command)
{
    cJSON *o = NULL;
    if (r->file) {
        o = in_file(r, command);
        r->why = o ? NULL : "bad_file";
        return o;
    }
    for (int i = 0; i < 3 && !o && (!i || lost(r->why)); i++) {
        vTaskDelay(pdMS_TO_TICKS(i * 700));
        o = tas_ask(r->from, command, &r->why);
    }
    return o;
}

// A text that may have keys in it.
static void wipe(char *text)
{
    if (text) {
        memset(text, 0, strlen(text));
        free(text);
    }
}

static bool read_network(reader_t *r)
{
    progress(r, "network", 0, 0);
    uint8_t ieee[8];
    cJSON *o = r->file ? ask(r, "ZbConfig") : tas_ask(r->from, "ZbConfig", &r->why); // not again: nobody may be there
    const bool ok = o && zb_tas_network(get(o, "ZbConfig"), &r->net);
    cJSON_Delete(o);
    if (!ok) {
        r->why = r->why ? r->why : "no_zigbee";
        return false;
    }
    o = ask(r, "ZbStatus0");
    if (o && zb_tas_address(get(o, "ZbStatus0"), ieee)) {
        memcpy(r->net.ieee, ieee, 8);
    } else {
        r->why = r->why ? r->why : "no_zigbee"; // Tasmota says none until its radio runs
    }
    cJSON_Delete(o);
    return !r->why;
}

static bool read_devices(reader_t *r)
{
    cJSON *all = ask(r, "ZbStatus1");
    const cJSON *list = get(all, "ZbStatus1"), *x;
    if (all && !cJSON_IsArray(list)) {
        r->why = "not_tasmota";
    }
    const int total = cJSON_GetArraySize(list);
    FILE *f = r->why ? NULL : nb_fs_begin(DEVICES);
    bool ok = f != NULL;
    int at = 0;
    ESP_LOGI(TAG, "Reading %d devices from %s", total, r->from->host);
    cJSON_ArrayForEach(x, list)
    {
        const cJSON *dev = get(x, "Device");
        char cmd[40];
        progress(r, "devices", ++at, total);
        if (!ok || !cJSON_IsString(dev) || strlen(dev->valuestring) > 8 || r->n_dev >= MAX_DEVICES) {
            continue;
        }
        snprintf(cmd, sizeof(cmd), "ZbStatus3 %s", dev->valuestring);
        cJSON *one = ask(r, cmd);
        cJSON *d = zb_tas_device(cJSON_GetArrayItem(get(one, "ZbStatus3"), 0));
        char *text = d ? cJSON_PrintUnformatted(d) : NULL;
        if (text) {
            ok = fprintf(f, "%s\n", text) > 0;
            r->n_dev++;
        } else {
            ok = one != NULL; // one without an address was never seen there
        }
        cJSON_free(text);
        cJSON_Delete(d);
        cJSON_Delete(one);
        vTaskDelay(pdMS_TO_TICKS(r->file ? 1 : 60)); // the other bridge has its own work
    }
    cJSON_Delete(all);
    if (f && (nb_fs_commit(DEVICES, f, ok) != ESP_OK || !ok)) {
        r->why = r->why ? r->why : "storage";
    }
    return !r->why && f;
}

// Has the other bridge ask its radio, and finds the reply in its log. The
// length, 0 when the radio has no such thing, or -1: with why, or without
// when the bridge can't ask its radio (an EFR32).
//
// Nothing in a reply names its question. So a question that was asked twice
// ends only when a second reply would be in the log, too: left there, it
// would be taken for that to the next question.
static int ask_radio(reader_t *r, const char *request, bool entry, uint8_t *out, int max)
{
    char text[48];
    int n = -1, misses = 0;
    if (r->file) {
        snprintf(text, sizeof(text), "ZbZNPSend %s", request);
        cJSON *o = in_file(r, text);
        const size_t len = cJSON_IsString(o) ? strlen(o->valuestring) + 24 : 0;
        char *log = len ? malloc(len) : NULL;
        if (log) {
            snprintf(log, len, "\"ZbZNPReceived\":\"%s\"", o->valuestring);
            n = zb_tas_reply(log, entry, out, max);
        }
        wipe(log);
        cJSON_Delete(o);
        vTaskDelay(1);
        return n;
    }
    for (int try = 0; try < 3 && n < 0; try++) {
        snprintf(text, sizeof(text), "ZbZNPSend %s", request);
        cJSON *o = tas_ask(r->from, text, &r->why);
        const bool taken = cJSON_IsString(get(o, "ZbZNPSend"));
        cJSON_Delete(o);
        if (!taken && (!lost(r->why) || ++misses > 3)) {
            return -1;
        }
        // Without an answer it may have been asked all the same.
        bool looked = false;
        for (int k = 0; k < 7 && (n < 0 || (try && !looked)); k++) {
            vTaskDelay(pdMS_TO_TICKS(!k ? 0 : k < 6 && n < 0 ? 40 : 600));
            snprintf(text, sizeof(text), "/cs?c2=%u", (unsigned)r->log);
            char *log = tas_get(r->from, text, &r->why);
            if (!log && (!lost(r->why) || ++misses > 3)) {
                return -1;
            }
            looked = log && zb_tas_log_next(log, &r->log) && n >= 0;
            if (log && n < 0) {
                n = zb_tas_reply(log, entry, out, max);
            }
            wipe(log);
        }
        if (n >= 0 && try && !looked) {
            break; // whether there was a second one stays open
        }
        if (n >= 0) {
            return n;
        }
    }
    r->why = "no_reply";
    return -1;
}

static int ask_nv(reader_t *r, uint16_t id, uint8_t *out, int max)
{
    char q[ZB_TAS_REQ];
    zb_tas_ask_nv(q, id);
    return ask_radio(r, q, false, out, max);
}

static int ask_entry(reader_t *r, uint16_t table, int entry, uint8_t *out, uint8_t len)
{
    char q[ZB_TAS_REQ];
    zb_tas_ask_entry(q, table, (uint16_t)entry, len);
    return ask_radio(r, q, true, out, len);
}

static void read_radio(reader_t *r, uint8_t *b, int max, uint8_t *seed)
{
    if (!r->file) {
        char *log = tas_get(r->from, "/cs?c2=0", &r->why); // where it is now
        const bool is = log && zb_tas_log_next(log, &r->log);
        wipe(log);
        if (!is) {
            r->why = r->why ? r->why : "no_reply";
            return;
        }
    }
    // The first question tells whether it is a radio that can be asked.
    int n = ask_nv(r, ZB_TAS_NIB, b, max);
    if (n < 0) {
        if (!r->why) {
            ESP_LOGW(TAG, "Its radio can't be asked for link keys");
        }
        return;
    }
    zb_tas_nib(b, n, &r->net);
    n = ask_nv(r, ZB_TAS_KEY, b, 1 + ZB_KEY_LEN);
    if (n == 1 + ZB_KEY_LEN && !memcmp(b + 1, r->net.key, ZB_KEY_LEN)) {
        r->net.key_seq = b[0];
    }
    for (int i = 0; i < ZB_TAS_COUNTER_N && !r->counter && !r->why; i++) {
        r->counter = ask_entry(r, ZB_TAS_COUNTERS, i, b, ZB_TAS_COUNTER_LEN) == ZB_TAS_COUNTER_LEN &&
                     zb_tas_counter(b, r->net.ext_pan, &r->net.frame_counter);
    }
    if (r->why || ask_nv(r, ZB_TAS_SEED, seed, ZB_KEY_LEN) != ZB_KEY_LEN) {
        return;
    }
    memcpy(r->net.tc_key, seed, ZB_KEY_LEN);
    for (int i = 0; i < MAX_LINKS && r->n_k < r->n_dev; i++) {
        progress(r, "keys", i, i < TABLE ? TABLE : MAX_LINKS);
        if (ask_entry(r, ZB_TAS_LINKS, i, b, ZB_TAS_LINK_LEN) != ZB_TAS_LINK_LEN) {
            return; // the table's end, or why has the reason
        }
        r->n_k += zb_tas_link(seed, b, &r->k[r->n_k]);
    }
}

// The radio's replies, keys and all, go to each of its logs that has level 3
// or more: to the one that is read here, and meanwhile to no other.
static const char *const LOGS[] = {"WebLog", "MqttLog", "SysLog", "FileLog"};
#define N_LOGS 4

static bool set_log(reader_t *r, int log, int level)
{
    char cmd[16];
    snprintf(cmd, sizeof(cmd), "%s %d", LOGS[log], level);
    cJSON *o = ask(r, cmd);
    const cJSON *v = get(o, LOGS[log]);
    const bool ok = cJSON_IsNumber(v) && v->valueint == level;
    cJSON_Delete(o);
    return ok;
}

static bool read_keys(reader_t *r)
{
    uint8_t b[128], seed[ZB_KEY_LEN];
    progress(r, "keys", 0, TABLE);
    if (r->file) {
        read_radio(r, b, sizeof(b), seed);
        memset(b, 0, sizeof(b));
        memset(seed, 0, sizeof(seed));
        return !r->why;
    }
    // With this option the replies would go to its MQTT server instead, keys
    // and all.
    cJSON *o = ask(r, "SetOption66");
    const cJSON *v = get(o, "SetOption66");
    const bool off = cJSON_IsString(v) && !strcmp(v->valuestring, "OFF");
    cJSON_Delete(o);
    if (!off) {
        r->why = r->why ? r->why : "option66";
        return false;
    }
    o = ask(r, "Status 3");
    int was[N_LOGS]; // what is to be put back; -1: nothing
    bool ok = true;
    for (int i = 0; i < N_LOGS; i++) {
        v = get(get(o, "StatusLOG"), LOGS[i]);
        const int level = cJSON_IsNumber(v) ? v->valueint : -1;
        ok = ok && (i || level >= 0);
        was[i] = (i == 0) == (level < 3) ? level : -1;
    }
    cJSON_Delete(o);
    if (!ok) {
        r->why = r->why ? r->why : "not_tasmota";
        return false;
    }
    for (int i = N_LOGS - 1; ok && i >= 0; i--) {
        ok = was[i] < 0 || set_log(r, i, i ? 2 : 3);
    }
    if (!ok) {
        r->why = r->why ? r->why : "no_reply";
    } else {
        read_radio(r, b, sizeof(b), seed);
        memset(b, 0, sizeof(b));
        memset(seed, 0, sizeof(seed));
    }
    const char *why = r->why;
    for (int i = 0; i < N_LOGS; i++) {
        if (was[i] >= 0) {
            set_log(r, i, was[i]);
        }
    }
    r->why = why;
    return !why;
}

static bool keep(reader_t *r)
{
    zb_network_t *n = &r->net;
    if (!links_write(LINKS_READ, r->k, r->n_k)) {
        return false;
    }
    n->frame_counter = r->counter ? n->frame_counter + COUNTER_MARGIN : COUNTER_UNKNOWN;
    if (!zb_ieee_set(n->tc_key)) {
        radio_port()->random(NULL, n->tc_key, ZB_KEY_LEN);
    }
    cJSON *doc = cJSON_CreateObject();
    cJSON_AddStringToObject(doc, "host", r->from->host);
    cJSON_AddNumberToObject(doc, "at", (double)bridge_utc());
    cJSON_AddBoolToObject(doc, "file", r->file != NULL);
    cJSON_AddNumberToObject(doc, "devices", r->n_dev);
    cJSON_AddNumberToObject(doc, "links", r->n_k);
    bridge_network_put(cJSON_AddObjectToObject(doc, "network"), n);
    char *text = cJSON_PrintUnformatted(doc);
    cJSON_Delete(doc);
    const bool ok = text && nb_fs_write(NETWORK, text, strlen(text)) == ESP_OK;
    cJSON_free(text);
    return ok;
}

// Without the lock, once nothing says any more that they are there.
static void forget(void)
{
    nb_fs_remove(NETWORK);
    nb_fs_remove(DEVICES);
    nb_fs_remove(LINKS_READ);
}

static cJSON *load(void)
{
    char *text = nb_fs_read(NETWORK, 4096, NULL);
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    free(text);
    return doc;
}

// What waits to be taken over, after the document that load() found.
static void waits(cJSON *doc)
{
    const cJSON *host = get(doc, "host"), *devices = get(doc, "devices"), *links = get(doc, "links"),
                *at = get(doc, "at");
    zb_network_t n;
    s.devices = -1;
    if (cJSON_IsString(host) && cJSON_IsNumber(devices) && bridge_network_get(get(doc, "network"), &n)) {
        strlcpy(s.host, host->valuestring, sizeof(s.host));
        s.devices = devices->valueint;
        s.links = cJSON_IsNumber(links) ? links->valueint : 0;
        s.file = cJSON_IsTrue(get(doc, "file"));
        s.at = cJSON_IsNumber(at) ? (int64_t)at->valuedouble : 0;
        s.channel = n.channel;
    }
    memset(&n, 0, sizeof(n));
    cJSON_Delete(doc);
}

static void read_task(void *arg)
{
    reader_t r = {.from = arg, .k = calloc(MAX_DEVICES, sizeof(zb_link_key_t))};
    if (r.from->file) {
        r.file = fopen(NB_FS_DIR "/" ANSWERS, "r");
    }
    if (!r.k || (r.from->file && !r.file)) {
        r.why = "memory";
    } else if (read_network(&r) && read_devices(&r) && read_keys(&r) && !keep(&r)) {
        r.why = "storage";
    }
    memset(&r.net, 0, sizeof(r.net));
    links_drop(r.k);
    if (r.file) {
        fclose(r.file);
        nb_fs_remove(ANSWERS);
    }
    memset(r.from, 0, sizeof(*r.from));
    free(r.from);
    cJSON *doc = NULL;
    if (r.why) {
        ESP_LOGW(TAG, "Reading the other bridge stopped: %s", r.why);
        forget();
    } else {
        ESP_LOGI(TAG, "%d devices and %d link keys read", r.n_dev, r.n_k);
        doc = load();
    }
    bridge_lock();
    waits(doc);
    s.error = r.why;
    s.running = false;
    bridge_unlock();
    vTaskDelete(NULL);
}

// ---- For the page ---------------------------------------------------------------------

void move_load(void)
{
    waits(load());
}

cJSON *nb_bridge_move_json(void)
{
    cJSON *o = cJSON_CreateObject();
    zb_network_t n;
    cJSON *doc = load(); // small, and only there when something waits
    const bool is = bridge_network_get(get(doc, "network"), &n);
    cJSON_Delete(doc);
    bridge_lock();
    const bool same = is && bridge_is_in(&n);
    memset(&n, 0, sizeof(n));
    cJSON_AddStringToObject(o, "state", s.running ? "reading" : s.devices >= 0 ? "ready" : "none");
    if (s.running) {
        cJSON_AddStringToObject(o, "step", s.step);
        cJSON_AddNumberToObject(o, "done", s.done);
        cJSON_AddNumberToObject(o, "total", s.total);
        cJSON_AddNumberToObject(o, "devices", s.found);
    } else if (s.devices >= 0) {
        cJSON_AddStringToObject(o, "host", s.host);
        cJSON_AddNumberToObject(o, "devices", s.devices);
        cJSON_AddNumberToObject(o, "links", s.links);
        cJSON_AddNumberToObject(o, "channel", s.channel);
        cJSON_AddNumberToObject(o, "at", (double)s.at);
        cJSON_AddBoolToObject(o, "file", s.file);
        cJSON_AddBoolToObject(o, "here", nb_net_own_ip(s.host)); // it was this very board
        cJSON_AddBoolToObject(o, "same", same); // so nothing here has to be paired again
    }
    cJSON_AddNumberToObject(o, "own", bridge_own());
    if (s.error) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    bridge_unlock();
    return o;
}

static const char *begin(tas_from_t *f)
{
    bridge_lock();
    const bool busy = s.running;
    if (!busy) {
        s.running = true;
        s.devices = -1;
        s.step = "network";
        s.done = s.total = s.found = 0;
        s.error = NULL;
    }
    bridge_unlock();
    if (!busy) {
        forget();
    }
    if (busy || xTaskCreate(read_task, "move", 6144, f, 3, NULL) != pdPASS) {
        memset(f, 0, sizeof(*f));
        free(f);
        if (!busy) {
            bridge_lock();
            s.running = false;
            bridge_unlock();
        }
        return busy ? "busy" : "memory";
    }
    return NULL;
}

// Reading only fills files here, so it does while Zigbee is off, too: then a
// bridge can be made ready beside the one that still runs the home.
static const char *cant_read(void)
{
    return bridge_zigbee_on() ? bridge_resting() : NULL;
}

const char *nb_bridge_move_read(const cJSON *body)
{
    const char *why = cant_read();
    tas_from_t *f;
    why = why ? why : tas_from(body, &f);
    return why ? why : begin(f);
}

const char *nb_bridge_move_file(int (*more)(void *ctx, char *buf, size_t max), void *ctx, size_t total)
{
    const char *why = cant_read();
    bridge_lock();
    why = s.running ? "busy" : why;
    bridge_unlock();
    if (why || total > ANSWERS_MAX) {
        return why ? why : "bad_file";
    }
    tas_from_t *f = calloc(1, sizeof(*f));
    char *b = malloc(LINE_MAX_LEN);
    FILE *out = f && b ? nb_fs_begin(ANSWERS) : NULL;
    bool ok = out != NULL;
    why = f && b ? NULL : "memory";
    for (size_t got = 0; ok && !why && got < total;) {
        int n = 0, r = 0;
        do { // the first line at once
            r = more(ctx, b + n, LINE_MAX_LEN - 1 - (size_t)n);
            n += r > 0 ? r : 0;
            b[n] = 0;
        } while (r > 0 && !got && (size_t)n < total && n < 1024 && !strchr(b, '\n'));
        if (r <= 0) {
            why = "upload_failed";
            break;
        }
        if (!got) { // the first line says where it is from
            char *end = strchr(b, '\n');
            const char was = end ? *end : 0;
            if (end) {
                *end = 0;
            }
            cJSON *head = cJSON_Parse(b);
            const cJSON *is = get(head, "namibridge32"), *host = get(head, "host");
            const bool good = end && cJSON_IsString(is) && !strcmp(is->valuestring, "import") && cJSON_IsString(host) &&
                              strlen(host->valuestring) < sizeof(f->host);
            if (good) {
                strcpy(f->host, host->valuestring);
                *end = was;
            } else {
                why = "bad_file";
            }
            cJSON_Delete(head);
        }
        ok = fwrite(b, 1, (size_t)n, out) == (size_t)n;
        got += (size_t)n;
    }
    if (b) {
        memset(b, 0, LINE_MAX_LEN);
        free(b);
    }
    ok = out && nb_fs_commit(ANSWERS, out, ok && !why) == ESP_OK;
    if (!ok || why) {
        free(f);
        return why ? why : "storage";
    }
    f->file = true;
    return begin(f);
}

const char *nb_bridge_move_forget(void)
{
    bridge_lock();
    const bool busy = s.running;
    if (!busy) {
        s.devices = -1;
        s.error = NULL;
    }
    bridge_unlock();
    if (!busy) {
        forget();
    }
    return busy ? "busy" : NULL;
}

// The network is in the settings by now. When the power goes in here, the
// page offers to take over once more, and what was renamed before is skipped.
static bool put_files(void)
{
    struct stat st;
    return (stat(NB_FS_DIR "/" LINKS_READ, &st) || !rename(NB_FS_DIR "/" LINKS_READ, NB_FS_DIR "/" LINKS)) &&
           (stat(NB_FS_DIR "/" DEVICES, &st) || bridge_devices_from(DEVICES));
}

// Two bridges in one network do lasting harm: the devices take the higher frame
// counter and no longer hear the other. Whether the old one is unplugged the page
// asks the person, and nobody else is asked: it may be plugged in again any time
// later. While Zigbee is off here it may go on, and its address is kept for the
// question before Zigbee is switched on.
const char *nb_bridge_move_take(const cJSON *body)
{
    const bool later = !bridge_zigbee_on();
    bridge_lock();
    const bool ready = !s.running && s.devices >= 0, own = bridge_own() > 0;
    char host[sizeof(s.host)];
    strlcpy(host, s.host, sizeof(host));
    bridge_unlock();
    const char *why = cant_read();
    if (why) {
        return why;
    }
    if (!ready) {
        return "not_read";
    }
    if (own && !cJSON_IsTrue(get(body, "replace"))) {
        return "has_devices";
    }
    zb_network_t n;
    cJSON *doc = load();
    const bool ok = bridge_network_get(get(doc, "network"), &n) &&
                    bridge_take_over(&n, put_files, later && !nb_net_own_ip(host) ? host : NULL);
    memset(&n, 0, sizeof(n));
    cJSON_Delete(doc);
    if (!ok) {
        return "storage";
    }
    nb_fs_remove(NETWORK);
    ESP_LOGW(TAG, "This bridge takes the place of %s", host);
    return NULL;
}

#else

void move_load(void)
{
}

void links_load(void)
{
}

void links_give(zb_network_t *n)
{
    (void)n;
}

void links_done(void)
{
}

void links_read(void)
{
}

void links_keep(void)
{
}

void links_forget(void)
{
}

cJSON *nb_bridge_move_json(void)
{
    return NULL;
}

const char *nb_bridge_move_read(const cJSON *body)
{
    (void)body;
    return "not_supported";
}

const char *nb_bridge_move_file(int (*more)(void *ctx, char *buf, size_t max), void *ctx, size_t total)
{
    (void)more;
    (void)ctx;
    (void)total;
    return "not_supported";
}

const char *nb_bridge_move_forget(void)
{
    return "not_supported";
}

const char *nb_bridge_move_take(const cJSON *body)
{
    (void)body;
    return "not_supported";
}
#endif
