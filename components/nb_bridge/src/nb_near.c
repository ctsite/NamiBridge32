// SPDX-License-Identifier: GPL-3.0-or-later
//
// As a repeater: what the devices of that network are called. Zigbee doesn't
// carry names, they are in the coordinator's software. A NamiBridge32 and
// Tasmota tell them over HTTP (GET /cm), and the first is found by itself: it
// is the one in the home that knows this repeater's address. Nothing is asked
// unless somebody looks at the page, and a password is used once and not kept.

#include "nb_bridge_i.h"

#ifdef USE_ZIGBEE_REPEATER

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nb_board.h"
#include "nb_fs.h"
#include "nb_net.h"
#include "near_names.h"

#define FILE_NAME "near.txt"
#define AGAIN_MS 60000
#define SPARE (64 * 1024)       // an answer of 16 KB, and that taken apart
#define HEARD 48                // neighbors and children
#define FOUND 24                // so many in the home are asked who they are
#define LISTEN_MS 900           // after each of two questions

#if CONFIG_NB_BOARD_EMULATOR    // the test answers, never the home it runs in
#define MDNS_GROUP "10.0.2.2"
#define MDNS_PORT 64673
#else
#define MDNS_GROUP "224.0.0.251"
#define MDNS_PORT 5353
#endif

static const char *TAG = "names";

// Kept under the bridge's lock.
static struct {
    char *text;                 // near_names.h; NULL: none
    near_names_t head;
    uint32_t read_ms;           // when, or 0: before this start
    uint8_t ext[8];             // the network it is in, 0: not known
    bool running, locked;
    const char *error;
    int failed;                 // times in a row
    uint32_t failed_ms;
    bool unsaved, unwritten;
    uint32_t unwritten_ms;
} s;

static uint32_t since(uint32_t ms)
{
    return bridge_ms() - ms;
}

static void drop(void)
{
    s.unsaved |= s.text != NULL;
    free(s.text);
    s.text = NULL;
    memset(&s.head, 0, sizeof(s.head));
    s.locked = false;
    s.error = NULL;
    s.failed = 0;
}

// ---- With the bridge's lock held ------------------------------------------------------

static uint32_t age(void)
{
    const int64_t now = bridge_utc();
    return s.read_ms ? since(s.read_ms) / 1000 : now && s.head.utc && now >= s.head.utc && now - s.head.utc < UINT32_MAX ? (uint32_t)(now - s.head.utc) : UINT32_MAX;
}

bool near_name(uint16_t node, char *out, size_t size)
{
    return near_names_find(s.text, node, out, size);
}

static bool strange(void)
{
    uint16_t node[HEARD];
    char name[2];
    const int n = bridge_neighbors(node, HEARD);
    for (int i = 0; i < n; i++) {
        if (node[i] && !near_name(node[i], name, sizeof(name))) {
            return true;
        }
    }
    return false;
}

void near_json(cJSON *o)
{
    cJSON *n = cJSON_AddObjectToObject(o, "names");
    const uint32_t old = age();
    const near_names_when_t when = {.have = s.text, .locked = s.locked, .strange = s.text && strange(), .age_s = old, .failed = s.failed,
                                    .failed_s = since(s.failed_ms) / 1000, .known = s.head.host[0] || carrier_bridge()};
    cJSON_AddBoolToObject(n, "running", s.running);
    cJSON_AddBoolToObject(n, "due", !s.running && zb_ieee_set(s.ext) && near_names_due(&when));
    cJSON_AddBoolToObject(n, "locked", s.locked);
    if (s.head.host[0]) {
        cJSON_AddStringToObject(n, "host", s.head.host);
    }
    if (s.text) {
        cJSON_AddNumberToObject(n, "count", s.head.count);
        cJSON_AddNumberToObject(n, "named", s.head.named);
        old == UINT32_MAX ? cJSON_AddNullToObject(n, "age") : cJSON_AddNumberToObject(n, "age", old);
    }
    s.error ? cJSON_AddStringToObject(n, "error", s.error) : cJSON_AddNullToObject(n, "error");
}

bool near_due(void)
{
    return s.unsaved && (!s.unwritten || since(s.unwritten_ms) >= AGAIN_MS);
}

// ---- Without it -------------------------------------------------------------------------

void near_save(void)
{
    bridge_lock();
    char *text = s.unsaved && s.text ? strdup(s.text) : NULL;
    const bool gone = s.unsaved && !s.text;
    s.unsaved &= !gone && !text;
    bridge_unlock();
    bool ok = true;
    if (gone) {
        nb_fs_remove(FILE_NAME);
    } else if (text) {
        ok = nb_fs_write(FILE_NAME, text, strlen(text)) == ESP_OK;
    }
    free(text);
    bridge_lock();
    s.unsaved |= !ok;           // or there are newer ones by now
    s.unwritten = !ok;
    s.unwritten_ms = bridge_ms();
    bridge_unlock();
}

void near_start(bool repeater)
{
    char *text = nb_fs_read(FILE_NAME, NEAR_TEXT, NULL);
    bridge_lock();
    if (repeater && near_names_read(text, &s.head)) {
        s.text = text;
        text = NULL;
    }
    s.unsaved = text != NULL;   // back in a network of its own, or it is no such file
    bridge_unlock();
    free(text);
}

// Which network it is in: names of another one say nothing here.
void near_network(const uint8_t ext[8])
{
    bridge_lock();
    if (!ext || (s.text && memcmp(s.head.ext, ext, 8)) || (zb_ieee_set(s.ext) && memcmp(s.ext, ext, 8))) {
        drop();
    }
    memset(s.ext, 0, sizeof(s.ext));
    if (ext) {
        memcpy(s.ext, ext, 8);
    }
    bridge_unlock();
}

// ---- Asking, in a task of its own ---------------------------------------------------------

typedef struct {
    tas_from_t from;            // host: "" to look for it
    uint8_t ieee[8], ext[8];    // this repeater, and the network it was in then
    uint16_t node;
    char was[NEAR_HOST], carrier[16]; // where it may be
    bool have, all;             // names from before; the whole home may be asked
} ask_t;

// Whether this one is the coordinator: it knows who this repeater is.
static bool knows(const tas_from_t *f, const ask_t *a, const char **why)
{
    char cmd[24];
    snprintf(cmd, sizeof(cmd), "ZbStatus2 0x%04X", a->node);
    cJSON *o = tas_ask(f, cmd, why);
    const bool is = near_names_is(o, a->ieee);
    if (o) {
        *why = is ? NULL : "other";
    }
    cJSON_Delete(o);
    return is;
}

// Whether at least one that is heard here is in its list: it may not know this
// repeater yet, or no longer.
static bool hears_the_same(const char *text)
{
    uint16_t node[HEARD];
    char name[2];
    bridge_lock();
    const int n = bridge_neighbors(node, HEARD);
    bridge_unlock();
    for (int i = 0; i < n; i++) {
        if (node[i] && near_names_find(text, node[i], name, sizeof(name))) {
            return true;
        }
    }
    return false;
}

static char *read_from(const tas_from_t *f, const ask_t *a, near_names_t *h, bool sure, const char **why)
{
    cJSON *o = tas_ask(f, "ZbStatus1", why);
    if (!o) {
        return NULL;
    }
    memset(h, 0, sizeof(*h));
    memcpy(h->ext, a->ext, 8);
    h->utc = bridge_utc();
    strlcpy(h->host, f->host, sizeof(h->host));
    char *text = near_names_text(o, h, why);
    cJSON_Delete(o);
    if (text && !sure && !hears_the_same(text)) {
        free(text);
        text = NULL;
        *why = "other";
    }
    return text;
}

// Whoever in the home says that it has a web page. The number of them.
static int find(char host[FOUND][24])
{
    uint8_t p[600];
    char own[16] = "";
    int n = 0;
    nb_net_ip(own, sizeof(own));
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        return 0;
    }
    const struct timeval wait = {.tv_usec = 100000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(MDNS_PORT)};
    inet_aton(MDNS_GROUP, &to.sin_addr);
    for (int turn = 0; turn < 2; turn++) {
        sendto(fd, p, near_names_question(p, sizeof(p)), 0, (const struct sockaddr *)&to, sizeof(to));
        for (const uint32_t t = bridge_ms(); since(t) < LISTEN_MS;) {
            struct sockaddr_in a;
            socklen_t len = sizeof(a);
            const int got = recvfrom(fd, p, sizeof(p), 0, (struct sockaddr *)&a, &len);
            char at[24] = "";
            if (got <= 0 || !near_names_answers(p, (size_t)got)) {
                continue;
            }
            inet_ntoa_r(a.sin_addr, at, 16);
#if CONFIG_NB_BOARD_EMULATOR
            snprintf(at + strlen(at), 8, ":%u", ntohs(a.sin_port)); // several at one address
#endif
            bool seen = !strcmp(at, own);
            for (int i = 0; i < n; i++) {
                seen |= !strcmp(host[i], at);
            }
            if (!seen && n < FOUND) {
                strcpy(host[n++], at);
            }
        }
    }
    close(fd);
    return n;
}

static bool is_nami(const tas_from_t *f)
{
    const char *why;
    char *t = tas_get(f, "/api/reach", &why);
    cJSON *o = t ? cJSON_Parse(t) : NULL;
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(o, "product");
    const bool is = cJSON_IsString(p) && !strcmp(p->valuestring, "NamiBridge32");
    cJSON_Delete(o);
    free(t);
    return is;
}

static char *look_for(ask_t *a, near_names_t *h, const char **why)
{
    const char *const place[] = {a->carrier, a->was};
    *why = "not_found";
    for (int i = 0; i < 2; i++) {
        if (place[i][0] && (!i || strcmp(place[0], place[1]))) {
            strlcpy(a->from.host, place[i], sizeof(a->from.host));
            if (knows(&a->from, a, why)) {
                return read_from(&a->from, a, h, true, why);
            }
            if (*why && !strcmp(*why, "password")) {
                return NULL;
            }
            // Or, as somebody typed it, one that knows the devices here.
            char *text = i && *why && !strcmp(*why, "other") ? read_from(&a->from, a, h, false, why) : NULL;
            if (text) {
                return text;
            }
        }
    }
    if (!a->all) {
        return NULL;
    }
    char (*host)[24] = calloc(FOUND, sizeof(*host)), closed[24] = "";
    const int n = host ? find(host) : 0;
    char *text = NULL;
    bool there = false;
    a->from.ms = 2500;
    for (int i = 0; i < n && !there; i++) {
        strlcpy(a->from.host, host[i], sizeof(a->from.host));
        if (is_nami(&a->from)) {
            there = knows(&a->from, a, why);
            if (!there && *why && !strcmp(*why, "password") && !closed[0]) {
                strcpy(closed, host[i]);
            }
        }
    }
    a->from.ms = 0;
    if (there) {
        text = read_from(&a->from, a, h, true, why);
    } else {
        // One that doesn't answer without a password may be it, but not when
        // the names are from another.
        strlcpy(a->from.host, closed, sizeof(a->from.host));
        *why = !host ? "memory" : closed[0] && !a->have ? "password" : "not_found";
    }
    free(host);
    return text;
}

static void near_task(void *arg)
{
    ask_t *a = arg;
    const char *why = NULL;
    near_names_t h;
    char *text = NULL;
    if (esp_get_free_heap_size() < SPARE) {
        why = "memory";
    } else if (a->from.host[0]) {
        const bool sure = knows(&a->from, a, &why);
        text = sure || (why && !strcmp(why, "other")) ? read_from(&a->from, a, &h, sure, &why) : NULL;
    } else {
        text = look_for(a, &h, &why);
    }
    const bool locked = why && !strcmp(why, "password");
    bridge_lock();
    if (memcmp(s.ext, a->ext, 8)) { // it is in another network by now
        free(text);
        text = NULL;
        why = "offline";
    }
    s.running = false;
    s.error = why;
    s.failed = why ? s.failed + 1 : 0;
    s.failed_ms = bridge_ms();
    if (text) {
        s.locked = a->from.password[0];
    } else if (locked && (!s.text || !strcmp(a->from.host, s.head.host) || !strcmp(a->from.host, a->carrier))) {
        s.locked = true;        // of any other it says nothing about the one the names are from
        if (!s.text) {
            strlcpy(s.head.host, a->from.host, sizeof(s.head.host)); // the page asks for its password
        }
    }
    if (text) {
        free(s.text);
        s.text = text;
        s.head = h;
        s.read_ms = bridge_ms() | 1;
        s.unsaved = true;
        ESP_LOGI(TAG, "The coordinator told %d devices, %d with a name", h.count, h.named);
    } else {
        ESP_LOGI(TAG, "The coordinator's names weren't read: %s", why ? why : "");
    }
    bridge_unlock();
    memset(a, 0, sizeof(*a));
    free(a);
    vTaskDelete(NULL);
}

const char *nb_bridge_near_names(const cJSON *body)
{
    ask_t *a = calloc(1, sizeof(*a));
    if (!a) {
        return "memory";
    }
    if (cJSON_GetObjectItemCaseSensitive(body, "host")) {
        tas_from_t *f;
        const char *why = tas_from(body, &f);
        if (why) {
            free(a);
            return why;
        }
        a->from = *f;
        memset(f, 0, sizeof(*f));
        free(f);
    }
    bridge_lock();
    const char *why = s.running ? "busy" : !bridge_self(a->ieee, &a->node) || !zb_ieee_set(s.ext) ? "offline" : NULL;
    if (!why) {
        s.running = true;
        memcpy(a->ext, s.ext, 8);
        strlcpy(a->was, s.head.host, sizeof(a->was));
        a->have = s.text;
        a->all = s.failed < NEAR_TRIES || !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(body, "auto"));
        const struct in_addr at = {.s_addr = htonl(carrier_bridge())};
        if (at.s_addr) {
            inet_ntoa_r(at, a->carrier, sizeof(a->carrier));
        }
    }
    bridge_unlock();
    if (!why && xTaskCreate(near_task, "near", 5120, a, 3, NULL) != pdPASS) {
        bridge_lock();
        s.running = false;
        bridge_unlock();
        why = "memory";
    }
    if (why) {
        memset(a, 0, sizeof(*a));
        free(a);
    }
    return why;
}

#endif
