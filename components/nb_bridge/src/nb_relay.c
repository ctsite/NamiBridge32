// SPDX-License-Identifier: GPL-3.0-or-later
//
// The way over Wi-Fi: ZigRouters of the bridge's own network that carry messages
// to and from devices Zigbee doesn't reach (docs/wifi-backup.md). Which way a
// message goes is decided in zb_net.c, and what the packets look like in relay.c;
// this has the keys, the addresses, the links and what is under way.
//
// All of it is in the bridge's task, which never waits here: packets come from
// one socket and go out of it without the bridge's lock, and what they mean is
// worked out with it. Whatever got lost is sent again with the same number, which
// is how a router knows that it is the same.
//
// The keys are in here and in their file, never in a device, a log or an answer.

#include "nb_bridge_i.h"
#ifdef USE_WIFI_BACKUP

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_random.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nb_fs.h"
#include "nb_net.h"
#include "psa/crypto.h"
#include "relay.h"

#define RELAYS_MAX 8
#define JOBS 6                  // messages under way, at all routers together
#define JOBS_EACH 4             // and at one, which takes no more
#define GOT_MAX 8
#define MDNS_PORT 5353
#define MDNS_GROUP 0xE00000FB   // 224.0.0.251
#define MDNS_ID 0x4E42          // not how a router's packet begins
#define IN_SIZE 512             // of an mDNS answer; a router's packets are smaller
#define AGAIN_MS 60000          // for a file that couldn't be written, and what is asked over Zigbee
#define SELDOM_MS 600000        // the same, when it doesn't answer
#define TRIES 4                 // of a hello or a ping, until RELAY_SILENT_MS
#define SEEKS 3                 // questions for an address
#define LOST_LOOK_MS 10000      // one that was linked until now is looked for after this first: it may only have been busy
#define WAIT_MS 15000           // a message waits so long at most until it goes out
#define JUST_NOW_MS 1000
#define LAST 128                // counters of a router that are told apart: one message may get lost while many others come
#define TOLD 16                 // of its messages that are known by what is in them, too,
#define TOLD_MS 120000          // for so long: it keeps none for more than a minute
#define SAME_MS 5000            // the same message, by the two times it was told: each may have been on its way for seconds
#define TIDY_MS 1000
#define LEAVING_MS 86400000     // one that nobody chose any more has bindings undone for so long

// zb_net gives a message up after ZB_RELAY_END_MS, and by then it has to be known what came of it.
_Static_assert(WAIT_MS + RELAY_TTL_MS + RELAY_AFTER_MS < ZB_RELAY_END_MS, "a message may still go out when it was given up");

static const char *TAG = "relay";

// How a router was found last. The page has a sentence for each.
typedef enum { AT_UNKNOWN, AT_READY, AT_OFF, AT_OLD, AT_NO_WIFI, AT_AWAY, AT_OFFLINE, AT_NO_KEY } at_t;
static const char *const AT[] = {"unknown", "ready", "off", "old", "no_wifi", "away", "offline", "no_key"};

// What went out and came back to begin a link, copies too. With what the router
// counts they tell which way packets get lost.
typedef struct {
    uint32_t hellos, unsent, no_arp, welcomes; // the network refused it; it had no hardware address to send it to
    int err;                    // why it did last
} count_t;

typedef struct {
    uint8_t ieee[8], key[RELAY_KEY];
    char host[RELAY_HOST];
    uint32_t ip;                // a.b.c.d is a << 24 | …; 0: not known
    bool given;                 // it has the key

    // Not stored:
    at_t at;
    bool ask;                   // where it is, over Zigbee, as soon as possible
    bool off;                   // it says over Zigbee that it doesn't do this, so it gets no key
    bool anew;                  // somebody says in its name that it has another key, or none
    uint8_t why;                // the same on this look: nobody signs that, so it is only for the page
    bool leaving;               // nobody chose it any more, but there are bindings to it
    uint32_t leaving_ms;
    uint8_t keys;               // times it was given the key in a row
    uint32_t asked_ms, key_ms;

    enum { L_DOWN, L_HELLO, L_SEEK, L_OPEN, L_ASK } link; // the last: still open, but it says nothing and is asked
    uint32_t to;                // where it is tried, which becomes ip when it is there
    bool sought;                // the network was asked where it is, on this look
    uint8_t misses, tries;      // looks without a link; times the same packet went out
    uint32_t step_ms, wait_ms;  // the next one is due so long after that
    uint8_t mine[RELAY_NONCE], its[RELAY_NONCE]; // nonces
    uint8_t session;            // counted, for the messages of an older one
    uint8_t forgot[RELAY_NONCE], forgot_session; // the last one that it said it doesn't know
    uint32_t out, in;           // counters
    uint32_t seen[LAST / 32];   // which of the last it handed over came
    uint32_t ping;              // the counter of the one under way, 0: none
    uint32_t heard_ms, used_ms; // when it said something, and when it carried something
    bool used;
    int8_t dbm;
    uint32_t got[GOT_MAX];      // what it is to be told that it came
    uint8_t n_got;
    // What it handed over last. In a new session the same comes with a new
    // number, when it didn't hear that the bridge has it.
    struct {
        bool is;
        uint8_t session;
        uint32_t hash, at_ms;
    } told[TOLD];
    uint8_t next_told;
    count_t count, before;      // since the start, and when the link was lost
    uint32_t hello_ms, welcome_ms, lost_ms;
    bool gone;                  // since lost_ms
} relay_t;

// A message at a router.
typedef struct {
    enum { J_FREE, J_SEND, J_TEST } is;
    uint16_t id;                // zb_net's
    uint8_t relay[8], session;
    uint32_t counter;           // 0: it hasn't gone out yet
    uint8_t times;              // that it went out
    bool known;                 // the router says that it has it
    uint32_t begun_ms, left_ms; // it may go out for so long after that
    uint32_t first_ms, ttl_ms, last_ms, wait_ms;
    uint8_t dev[8], ep, len, data[ZB_RELAY_MAX];
    uint16_t profile, cluster;
    bool tried;                 // over Zigbee, just before
} job_t;

static struct {
    relay_t *relay[RELAYS_MAX]; // on the heap, like all that isn't needed in a home without one
    int n;
    job_t *job;                 // JOBS of them, once there is a relay
    uint8_t *packet;
    bool unsaved, failed, online;
    uint32_t failed_ms, tidy_ms, begun_ms;
    bool up;                    // for longer than a router keeps a message
    int fd;                     // 0: none. Of the bridge's task alone
    uint32_t fd_ms;
    // What the page wanted to know: whether a router reaches a device.
    struct {
        enum { T_NONE, T_WANTED, T_LOOKING, T_RUNNING, T_DONE } is;
        uint8_t dev[8];
        const char *came;
        uint32_t ms;
    } test;
} s;

static uint32_t since(uint32_t ms)
{
    return bridge_ms() - ms;
}

bool relays_hmac(const uint8_t key[RELAY_KEY], const void *text, size_t len, uint8_t mac[RELAY_MAC])
{
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&a, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_key_id_t id = PSA_KEY_ID_NULL;
    size_t n = 0;
    const bool ok = psa_crypto_init() == PSA_SUCCESS && psa_import_key(&a, key, RELAY_KEY, &id) == PSA_SUCCESS &&
                    psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), text, len, mac, RELAY_MAC, &n) == PSA_SUCCESS;
    psa_destroy_key(id);
    return ok && n == RELAY_MAC;
}

static relay_t *relay_of(const uint8_t ieee[8])
{
    for (int i = 0; i < s.n; i++) {
        if (!memcmp(s.relay[i]->ieee, ieee, 8)) {
            return s.relay[i];
        }
    }
    return NULL;
}

static const char *name_of(const relay_t *r)
{
    return r && r->host[0] ? r->host : "A router";
}

static bool host_ok(uint32_t ip)
{
    return ip >> 24 && ip >> 24 != 127 && ip >> 24 < 224;
}

static void show_all(const relay_t *r)
{
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (d->way && !memcmp(d->way->by, r->ieee, 8)) {
            bridge_shown(d);
        }
    }
}

static void is_at(relay_t *r, at_t at)
{
    if (r->at != at) {
        if (at > AT_READY && r->at <= AT_READY) { // after a start, too
            ESP_LOGW(TAG, "%s can't be reached over Wi-Fi: %s", name_of(r), AT[at]);
        }
        r->at = at;
        show_all(r);
    }
}

// ---- A link --------------------------------------------------------------------------

static void step(relay_t *r, uint32_t wait_ms)
{
    r->step_ms = bridge_ms();
    r->wait_ms = wait_ms;
}

static uint32_t again_ms(uint8_t times)
{
    const uint32_t ms = (uint32_t)RELAY_AGAIN_MS << (times > 4 ? 4 : times);
    return ms < RELAY_AGAIN_MAX_MS ? ms : RELAY_AGAIN_MAX_MS;
}

static bool is_open(const relay_t *r)
{
    return r->link == L_OPEN || r->link == L_ASK;
}

static void hello(relay_t *r, uint32_t ip)
{
    r->link = L_HELLO;
    r->to = ip;
    r->tries = r->why = 0;
    r->n_got = 0;
    r->ping = 0;
    esp_fill_random(r->mine, RELAY_NONCE);
    r->mine[0] |= 1; // not the one that means none
    step(r, 0);
}

static void look(relay_t *r)
{
    r->sought = false;
    hello(r, r->ip);
}

// As soon as it may be there, or whether it still is. That question gets a new
// number: it answers to where the last new packet came from.
static void look_now(relay_t *r)
{
    if (r->link == L_DOWN || is_open(r)) {
        r->misses = r->tries = 0;
        r->ping = 0;
        step(r, 0);
    }
}

// It says nothing. What came of the messages under way is in this session, so it
// is asked in this one before another begins, which would end it.
static void ask_it(relay_t *r)
{
    r->link = L_ASK;
    r->tries = 0;
    r->ping = 0;
    step(r, 0);
}

// Nobody there, for now. What it said of itself over Zigbee says more than that.
static void look_failed(relay_t *r, at_t at)
{
    const uint32_t wait = r->misses ? (uint32_t)RELAY_LOOK_MS << (r->misses > 6 ? 5 : r->misses - 1) : LOST_LOOK_MS;
    r->link = L_DOWN;
    if (at != AT_AWAY || (r->at != AT_NO_WIFI && r->at != AT_OLD && r->at != AT_OFF)) {
        is_at(r, at);
    }
    r->ask |= at == AT_AWAY && !r->misses;
    r->misses += r->misses < 10;
    step(r, wait < RELAY_LOOK_MAX_MS ? wait : RELAY_LOOK_MAX_MS);
}

static void told_state(relay_t *r, const relay_state_t *st)
{
    r->dbm = st->dbm;
    is_at(r, st->online ? AT_READY : AT_OFFLINE);
}

// ---- What is under way -----------------------------------------------------------------

static void end(job_t *j, zb_relay_came_t came, const char *word)
{
    const job_t was = {.is = j->is, .id = j->id};
    if (j->is == J_TEST) {
        ESP_LOGI(TAG, "%s, asked to try the way to a device: %s", name_of(relay_of(j->relay)), word);
    } else {
        const zb_dev_t *d = zb_net_by_ieee(j->dev);
        ESP_LOGI(TAG, "%s: 0x%04X by way of %s, since Zigbee %s: %s after %u ms", d && d->name ? d->name : "A device", j->cluster,
                 name_of(relay_of(j->relay)), j->tried ? "didn't deliver it" : "doesn't get there now", word, (unsigned)since(j->begun_ms));
    }
    j->is = J_FREE;
    if (was.is == J_TEST) {
        s.test.is = T_DONE;
        s.test.came = word;
    }
    if (was.is == J_SEND) {
        zb_net_relayed(was.id, came);
    }
}

// Nobody can say any more what became of them.
static void end_all(const relay_t *r)
{
    for (int i = 0; s.job && i < JOBS; i++) {
        if (s.job[i].is && !memcmp(s.job[i].relay, r->ieee, 8)) {
            end(&s.job[i], s.job[i].times ? ZB_RELAY_LOST : ZB_RELAY_UNSENT, AT[AT_AWAY]);
        }
    }
}

static void lost(relay_t *r)
{
    r->gone = true;
    r->lost_ms = bridge_ms();
    r->before = r->count;
    ESP_LOGI(TAG, "%s doesn't answer", name_of(r));
    look(r);
}

// Only asks: it may come late, or twice.
static bool harmless(const job_t *j)
{
    return j->is == J_TEST || (j->profile && j->len > 2 && !(j->data[0] & 0x07) && !j->data[2]);
}

static job_t *new_job(const relay_t *r)
{
    int out = 0;
    job_t *free_one = NULL;
    for (int i = 0; s.job && i < JOBS; i++) {
        out += s.job[i].is && !memcmp(s.job[i].relay, r->ieee, 8);
        free_one = s.job[i].is ? free_one : &s.job[i];
    }
    if (!free_one || out >= JOBS_EACH) {
        return NULL;
    }
    memset(free_one, 0, sizeof(*free_one));
    memcpy(free_one->relay, r->ieee, 8);
    free_one->begun_ms = bridge_ms();
    return free_one;
}

// ---- What zb_net asks ---------------------------------------------------------------------

bool relays_there(void *ctx, const uint8_t by[8])
{
    (void)ctx;
    const relay_t *r = relay_of(by);
    return r && s.online && r->link == L_OPEN && r->at == AT_READY;
}

bool relays_send(void *ctx, const zb_relay_ask_t *a)
{
    const relay_t *r = a->by && relays_there(ctx, a->by) && a->len && a->len <= ZB_RELAY_MAX ? relay_of(a->by) : NULL;
    job_t *j = r ? new_job(r) : NULL;
    if (!j) {
        return false;
    }
    j->is = J_SEND;
    j->id = a->id;
    j->left_ms = a->left_ms < WAIT_MS ? a->left_ms : WAIT_MS;
    memcpy(j->dev, a->dev->ieee, 8);
    j->ep = a->ep;
    j->profile = a->profile;
    j->cluster = a->cluster;
    j->tried = a->tried;
    j->len = a->len;
    memcpy(j->data, a->data, a->len);
    return true;
}

// What a router tells of itself over Zigbee.
void relays_told(void *ctx, zb_dev_t *d, const zb_router_told_t *t)
{
    (void)ctx;
    relay_t *r = relay_of(d->ieee);
    if (!r) {
        return;
    }
    if (t->host && relay_host_valid(t->host) && strcmp(r->host, t->host)) {
        strlcpy(r->host, t->host, sizeof(r->host));
        s.unsaved = true;
    }
    if (t->has_ip && !t->ip && !is_open(r)) {
        is_at(r, AT_NO_WIFI); // where it was is kept, for when it is back there
    } else if (t->has_ip && host_ok(t->ip)) {
        // Just missed there, it says that it is there all the same: that look
        // was a moment ago, and the next one is due soon anyway.
        if (r->ip != t->ip || r->at == AT_NO_WIFI || (r->at == AT_AWAY && r->misses > 1)) {
            look_now(r);
        }
        s.unsaved |= r->ip != t->ip;
        r->ip = t->ip;
        r->to = is_open(r) ? t->ip : r->to; // the link goes along with it
    }
    r->off = t->has_version ? !t->version : r->off;
    if (t->has_version && !t->version) {
        if (is_open(r)) {
            look(r);
            end_all(r);
        }
        look_failed(r, t->old ? AT_OLD : AT_OFF);
    } else if (t->has_version && (r->at == AT_OLD || r->at == AT_OFF)) {
        is_at(r, AT_UNKNOWN);
        look_now(r);
    }
    if (t->has_key && !t->key) {
        ESP_LOGI(TAG, "%s has its key", name_of(r));
        r->given = true;
        r->anew = false;
        r->keys = 0;
        s.unsaved = true;
        look_now(r);
    } else if (t->has_key) {
        ESP_LOGW(TAG, "%s didn't take its key: 0x%02X", name_of(r), t->key);
    }
}

// ---- Which routers there are ---------------------------------------------------------------

static bool chosen(const uint8_t ieee[8])
{
    for (const zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (d->way && !memcmp(d->way->by, ieee, 8)) {
            return true;
        }
    }
    return false;
}

// Bindings to it may be left: where Zigbee doesn't reach the device, only it can
// have them undone.
static bool tied(const uint8_t ieee[8])
{
    for (const zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (zb_dev_tied(d, ieee)) {
            return true;
        }
    }
    return false;
}

static void drop(int i)
{
    relay_t *r = s.relay[i];
    r->link = L_DOWN; // or what ends comes back to it
    end_all(r);
    s.relay[i] = s.relay[--s.n];
    memset(r, 0, sizeof(*r));
    cJSON_free(r);
    s.unsaved = true;
}

static relay_t *add(const uint8_t ieee[8])
{
    if (!s.job) {
        s.job = cJSON_malloc(JOBS * sizeof(job_t));
        if (s.job) {
            memset(s.job, 0, JOBS * sizeof(job_t));
        }
    }
    s.packet = s.packet ? s.packet : cJSON_malloc(IN_SIZE);
    relay_t *r = s.n < RELAYS_MAX && s.job && s.packet ? cJSON_malloc(sizeof(*r)) : NULL;
    if (!r) {
        return NULL;
    }
    memset(r, 0, sizeof(*r));
    memcpy(r->ieee, ieee, 8);
    r->ask = true;
    s.relay[s.n++] = r;
    return r;
}

// It forgets its key, too, if it hears that.
static void let_go(int i)
{
    zb_dev_t *d = zb_net_by_ieee(s.relay[i]->ieee);
    if (d && s.relay[i]->keys + s.relay[i]->given) {
        zb_net_router_key(d, NULL);
    }
    drop(i);
}

// Those no device needs any more. One with bindings left to undo has a day for
// that, and then the devices keep them until Zigbee reaches them.
static void tidy(void)
{
    for (int i = s.n - 1; i >= 0; i--) {
        relay_t *r = s.relay[i];
        for (int k = 0; k < TOLD; k++) {
            r->told[k].is &= since(r->told[k].at_ms) < TOLD_MS;
        }
        if (chosen(r->ieee)) {
            r->leaving = false;
        } else if (!tied(r->ieee) || !zb_net_by_ieee(r->ieee) || (r->leaving && since(r->leaving_ms) >= LEAVING_MS)) {
            let_go(i);
        } else if (!r->leaving) {
            r->leaving = true;
            r->leaving_ms = bridge_ms();
        }
    }
}

// The one that nobody chose any more for the longest time, or -1.
static int left_first(void)
{
    int first = -1;
    uint32_t longest = 0;
    for (int i = 0; i < s.n; i++) {
        const uint32_t ms = s.relay[i]->leaving ? since(s.relay[i]->leaving_ms) : 0;
        if (!chosen(s.relay[i]->ieee) && (first < 0 || ms > longest)) {
            first = i;
            longest = ms;
        }
    }
    return first;
}

const char *relays_check(const zb_dev_t *d, const cJSON *relay)
{
    uint8_t ieee[8];
    if (!relay || cJSON_IsNull(relay)) {
        return NULL;
    }
    const cJSON *by = cJSON_GetObjectItemCaseSensitive(relay, "by");
    const cJSON *reports = cJSON_GetObjectItemCaseSensitive(relay, "reports");
    if (!cJSON_IsString(by) || !zb_ieee_parse(ieee, by->valuestring) || (reports && !cJSON_IsBool(reports))) {
        return "bad_request";
    }
    const zb_dev_t *r = zb_net_by_ieee(ieee);
    // One that sleeps would fetch it too late, so no router takes a message for it.
    if (d->ble || d->sleepy || !r || r == d || !zb_net_router_is(r)) {
        return "relay";
    }
    return relay_of(ieee) || s.n < RELAYS_MAX || left_first() >= 0 ? NULL : "too_many";
}

void relays_set(zb_dev_t *d, const cJSON *relay)
{
    uint8_t ieee[8];
    if (!relay) {
        return;
    }
    const cJSON *by = cJSON_GetObjectItemCaseSensitive(relay, "by");
    if (!cJSON_IsString(by) || !zb_ieee_parse(ieee, by->valuestring)) {
        zb_dev_way(d, NULL);
    } else if (!d->way || memcmp(d->way->by, ieee, 8)) {
        const bool set = zb_dev_way(d, ieee);
        tidy(); // the one it had until now may make room
        if (set && !relay_of(ieee)) {
            const int left = s.n == RELAYS_MAX ? left_first() : -1;
            if (left >= 0) {
                let_go(left);
            }
            relay_t *r = add(ieee);
            if (r) {
                esp_fill_random(r->key, sizeof(r->key));
                s.unsaved = true;
            }
        }
    }
    if (d->way) {
        d->way->no_reports = cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(relay, "reports"));
    }
#ifdef USE_WIFI_BACKUP_FIRST
    if (d->way) {
        d->way->first = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(relay, "first"));
    }
#endif
    tidy();
}

void relays_gone(const zb_dev_t *gone)
{
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (d != gone && d->way && !memcmp(d->way->by, gone->ieee, 8)) {
            zb_dev_way(d, NULL);
            bridge_touch(d);
        }
    }
    for (int i = s.n - 1; i >= 0; i--) {
        if (!memcmp(s.relay[i]->ieee, gone->ieee, 8)) {
            drop(i);
        }
    }
    if (gone->way) { // it is still among the devices
        zb_dev_way((zb_dev_t *)(uintptr_t)gone, NULL);
        tidy();
    }
}

// ---- Their file -----------------------------------------------------------------------------

void relays_load(void)
{
    s.begun_ms = bridge_ms();
    char *text = nb_fs_read(RELAYS_FILE, 4096, NULL);
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    const cJSON *j;
    cJSON_ArrayForEach(j, doc)
    {
        uint8_t ieee[8], key[RELAY_KEY];
        const cJSON *host = cJSON_GetObjectItemCaseSensitive(j, "host"), *ip = cJSON_GetObjectItemCaseSensitive(j, "ip");
        const cJSON *id = cJSON_GetObjectItemCaseSensitive(j, "ieee");
        if (!cJSON_IsString(id) || !zb_ieee_parse(ieee, id->valuestring) || !bridge_get_hex(j, "key", key, sizeof(key))) {
            ESP_LOGE(TAG, "A stored key can't be read");
            continue;
        }
        relay_t *r = (chosen(ieee) || tied(ieee)) && !relay_of(ieee) ? add(ieee) : NULL;
        if (r) {
            memcpy(r->key, key, sizeof(key));
            r->given = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "given"));
            r->ip = cJSON_IsNumber(ip) && ip->valuedouble > 0 && ip->valuedouble < 4294967296.0 ? (uint32_t)ip->valuedouble : 0;
            r->ip = host_ok(r->ip) ? r->ip : 0;
            if (cJSON_IsString(host) && relay_host_valid(host->valuestring)) {
                strlcpy(r->host, host->valuestring, sizeof(r->host));
            }
            r->ask = !r->ip;
        }
        memset(key, 0, sizeof(key));
    }
    cJSON_Delete(doc);
    if (text) {
        memset(text, 0, strlen(text));
    }
    free(text);
    // Devices whose router has no key here, after a file that was lost.
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        relay_t *r = d->way && !relay_of(d->way->by) ? add(d->way->by) : NULL;
        if (r) {
            esp_fill_random(r->key, sizeof(r->key));
            s.unsaved = true;
        }
    }
}

bool relays_due(void)
{
    return s.unsaved && (!s.failed || since(s.failed_ms) >= AGAIN_MS);
}

void relays_save(void)
{
    char t[2 * RELAY_KEY + 1];
    bridge_lock();
    if (!s.unsaved) {
        bridge_unlock();
        return;
    }
    s.unsaved = false;
    cJSON *doc = cJSON_CreateArray();
    for (int i = 0; i < s.n; i++) {
        const relay_t *r = s.relay[i];
        cJSON *o = cJSON_CreateObject();
        zb_ieee_text(t, r->ieee);
        cJSON_AddStringToObject(o, "ieee", t);
        for (int k = 0; k < RELAY_KEY; k++) {
            snprintf(t + 2 * k, 3, "%02X", r->key[k]);
        }
        cJSON_AddStringToObject(o, "key", t);
        cJSON_AddBoolToObject(o, "given", r->given);
        cJSON_AddStringToObject(o, "host", r->host);
        cJSON_AddNumberToObject(o, "ip", r->ip);
        cJSON_AddItemToArray(doc, o);
    }
    bridge_unlock();
    memset(t, 0, sizeof(t));
    char *text = cJSON_PrintUnformatted(doc);
    cJSON_Delete(doc);
    const bool ok = text && nb_fs_write(RELAYS_FILE, text, strlen(text)) == ESP_OK;
    if (text) {
        memset(text, 0, strlen(text));
    }
    cJSON_free(text);
    bridge_lock();
    s.failed = !ok;
    if (!ok) {
        ESP_LOGE(TAG, "The keys couldn't be stored");
        s.unsaved = true;
        s.failed_ms = bridge_ms();
    }
    bridge_unlock();
}

// ---- The tick, with the lock held ---------------------------------------------------------------

static at_t how(const relay_t *r)
{
    return !r ? AT_UNKNOWN : r->given || r->at == AT_OLD || r->at == AT_OFF || r->at == AT_NO_WIFI ? r->at : AT_NO_KEY;
}

// The test for the page: a question to the device, which switches nothing. A
// router that wasn't there a while ago gets another chance first.
static void test_tick(void)
{
    zb_dev_t *d = s.test.is == T_WANTED || s.test.is == T_LOOKING ? zb_net_by_ieee(s.test.dev) : NULL;
    if (s.test.is != T_WANTED && s.test.is != T_LOOKING) {
        return;
    }
    relay_t *r = d && d->way ? relay_of(d->way->by) : NULL;
    const bool open = r && is_open(r);
    if (!r || !r->ip || !r->given || (open && r->at != AT_READY) || (s.test.is == T_LOOKING && r->link == L_DOWN)) {
        s.test.is = T_DONE;
        s.test.came = AT[how(r)];
    } else if (open) {
        job_t *j = new_job(r);
        if (j) {
            const uint8_t ep = zb_net_ep_for(d, 0x0006);
            j->is = J_TEST;
            j->left_ms = RELAY_TTL_MS;
            memcpy(j->dev, d->ieee, 8);
            j->ep = ep ? ep : d->n_ep ? d->ep[0].id : 1;
            j->profile = 0x0104;
            j->cluster = ep ? 0x0006 : 0x0000;
            j->len = 5;
            memcpy(j->data, (uint8_t[]){0x10, (uint8_t)esp_random(), 0x00, 0x00, 0x00}, 5); // read attribute 0
            s.test.is = T_RUNNING;
        }
    } else if (s.test.is == T_WANTED) {
        s.test.is = T_LOOKING;
        if (r->link == L_DOWN) {
            look(r);
        }
    }
}

void relays_tick(void)
{
    const bool online = nb_net_connected();
    for (int i = 0; i < s.n; i++) {
        relay_t *r = s.relay[i];
        zb_dev_t *d = zb_net_by_ieee(r->ieee);
        if (online && !s.online) {
            look_now(r);
        }
        // Over Zigbee: where it is, and its key. Seldom, when it doesn't answer.
        if (d && (r->ask || !r->ip || r->at == AT_OLD || r->at == AT_OFF || r->at == AT_NO_WIFI) &&
            (!r->asked_ms || since(r->asked_ms) >= (r->ask ? AGAIN_MS : SELDOM_MS)) && zb_net_router_ask(d)) {
            r->ask = false;
            r->asked_ms = bridge_ms() | 1;
        }
        // One that had it already gets it seldom: anybody on the network can
        // say in its name that it's gone, since nobody signs that.
        if (d && (!r->given || r->anew) && !r->off &&
            (!r->key_ms || since(r->key_ms) >= (!r->given && r->keys < 5 ? AGAIN_MS : SELDOM_MS)) && zb_net_router_key(d, r->key)) {
            r->keys = r->keys < 5 ? r->keys + 1 : 5;
            r->key_ms = bridge_ms() | 1;
        }
    }
    s.online = online;
    if (since(s.tidy_ms) >= TIDY_MS) {
        s.tidy_ms = bridge_ms();
        s.up |= since(s.begun_ms) >= TOLD_MS;
        tidy();
    }
    test_tick();
}

// ---- What comes, with the lock held -------------------------------------------------------------

typedef enum { NEW, SEEN, TOO_OLD } which_t;

static which_t which(relay_t *r, uint32_t counter)
{
    if (counter > r->in) {
        if (counter - r->in >= LAST) {
            memset(r->seen, 0, sizeof(r->seen));
            r->in = counter;
        }
        while (r->in < counter) {
            r->in++;
            r->seen[r->in % LAST / 32] &= ~(1u << r->in % 32);
        }
    } else if (r->in - counter >= LAST) {
        return TOO_OLD;
    }
    uint32_t *of = &r->seen[counter % LAST / 32];
    const uint32_t bit = 1u << counter % 32;
    const bool seen = *of & bit;
    *of |= bit;
    return seen ? SEEN : NEW;
}

static uint32_t hashed(uint32_t h, const void *data, size_t n)
{
    for (const uint8_t *p = data; n--; p++) {
        h = (h ^ *p) * 16777619u; // FNV-1a
    }
    return h;
}

// All that is in it, the device's own number included.
static uint32_t content(const relay_packet_t *m)
{
    const uint8_t about[] = {(uint8_t)m->heard.node, (uint8_t)(m->heard.node >> 8), (uint8_t)m->heard.profile, (uint8_t)(m->heard.profile >> 8),
                             (uint8_t)m->heard.cluster, (uint8_t)(m->heard.cluster >> 8), m->heard.ep};
    return hashed(hashed(hashed(2166136261u, m->heard.ieee, 8), about, sizeof(about)), m->heard.data, m->heard.len);
}

// Whether it told that already, by what is in it and by when that was. In one
// session its counter says so, and a device that always says the same, its own
// number included, says it again.
static bool told_before(const relay_t *r, uint32_t hash, uint32_t at_ms, bool counted)
{
    for (int i = 0; i < TOLD; i++) {
        if (r->told[i].is && r->told[i].hash == hash && !(counted && r->told[i].session == r->session) && (at_ms - r->told[i].at_ms < SAME_MS || r->told[i].at_ms - at_ms < SAME_MS)) {
            return true;
        }
    }
    return false;
}

// What a key told before this bridge started may have been done by then: a
// command to us, or a report of the input that buttons and cubes tell theirs by.
static bool from_before(const relay_packet_t *m)
{
    const uint8_t what = m->heard.profile && m->heard.len ? m->heard.data[0] & 0x0B : 0x02;
    const bool pressed = what == 0x01 || (m->heard.cluster == 0x0012 && what == 0x08);
    return pressed && !s.up && m->heard.ago_ms > since(s.begun_ms);
}

static void linked(relay_t *r, const relay_packet_t *m)
{
    if (memcmp(m->welcome.state.ieee, r->ieee, 8)) {
        return;
    }
    memcpy(r->its, m->welcome.nonce, RELAY_NONCE);
    r->link = L_OPEN;
    r->anew = false; // that was signed, so it has the key
    r->session++;
    r->out = r->in = r->ping = 0;
    memset(r->seen, 0, sizeof(r->seen));
    r->tries = r->misses = 0;
    r->heard_ms = bridge_ms();
    if (r->ip != r->to) {
        ESP_LOGI(TAG, "%s has a new address", name_of(r));
        r->ip = r->to;
        s.unsaved = true;
    }
    if (r->gone) {
        ESP_LOGI(TAG, "%s is linked over Wi-Fi again after %u s: called %u times, %u of them not sent and %u without its hardware address, %u answers",
                 name_of(r), (unsigned)(since(r->lost_ms) / 1000), (unsigned)(r->count.hellos - r->before.hellos),
                 (unsigned)(r->count.unsent - r->before.unsent), (unsigned)(r->count.no_arp - r->before.no_arp),
                 (unsigned)(r->count.welcomes - r->before.welcomes));
    } else {
        ESP_LOGI(TAG, "%s is linked over Wi-Fi", name_of(r));
    }
    r->gone = false;
    told_state(r, &m->welcome.state);
    step(r, 0); // the first ping, which is what begins the session there
}

static void resulted(relay_t *r, const relay_packet_t *m)
{
    static const struct {
        zb_relay_came_t came;
        const char *word;
    } IS[] = {
        [RELAY_DELIVERED] = {ZB_RELAY_DELIVERED, "delivered"}, [RELAY_UNDELIVERED] = {ZB_RELAY_LOST, "undelivered"},
        [RELAY_NOT_NEAR] = {ZB_RELAY_NOT_NEAR, "not_near"},    [RELAY_OFFLINE] = {ZB_RELAY_UNSENT, "offline"},
        [RELAY_EXPIRED] = {ZB_RELAY_UNSENT, "busy"},           [RELAY_REFUSED] = {ZB_RELAY_UNSENT, "refused"},
        [RELAY_BUSY] = {ZB_RELAY_LATER, "busy"},               [RELAY_FORGOTTEN] = {ZB_RELAY_LOST, "undelivered"},
    };
    for (int i = 0; i < JOBS; i++) {
        job_t *j = &s.job[i];
        if (!j->is || j->counter != m->of || !j->counter || j->session != r->session || memcmp(j->relay, r->ieee, 8)) {
            continue;
        }
        if (m->result.is == RELAY_WORKING) {
            j->known = true;
            return;
        }
        if (m->result.is == RELAY_OFFLINE) {
            is_at(r, AT_OFFLINE);
            step(r, RELAY_LOOK_MS);
        }
        if (m->result.is == RELAY_DELIVERED) {
            r->used = true;
            r->used_ms = bridge_ms();
        }
        end(j, IS[m->result.is].came, IS[m->result.is].word);
        return;
    }
}

// It has started anew. What went out to it once, just now, and is answered with
// this never was looked at; of anything else nobody knows. Of a session that the
// bridge left by itself it says nothing: there it may answer a second copy of what
// it did.
static void unknown(relay_t *r, const relay_packet_t *m)
{
    if (is_open(r) && !memcmp(m->session, r->its, RELAY_NONCE)) {
        ESP_LOGI(TAG, "%s has started anew", name_of(r));
        memcpy(r->forgot, r->its, RELAY_NONCE);
        r->forgot_session = r->session;
        look(r);
    }
    if (memcmp(m->session, r->forgot, RELAY_NONCE)) {
        return;
    }
    for (int i = 0; i < JOBS; i++) {
        job_t *j = &s.job[i];
        if (j->is && j->counter == m->of && j->counter && j->session == r->forgot_session && !memcmp(j->relay, r->ieee, 8)) {
            const bool never = j->times == 1 && since(j->first_ms) < JUST_NOW_MS;
            if (never && j->is == J_TEST) {
                j->counter = j->times = 0; // once more, over the new link
                j->known = false;
            } else {
                end(j, never ? ZB_RELAY_LATER : ZB_RELAY_LOST, "undelivered");
            }
            return;
        }
    }
}

static void handed_over(relay_t *r, const relay_packet_t *m)
{
    const which_t is = which(r, m->counter);
    const uint32_t hash = content(m), at_ms = bridge_ms() - m->heard.ago_ms;
    const bool known = is == SEEN || told_before(r, hash, at_ms, is == NEW);
    if ((is != TOO_OLD || known) && r->n_got < GOT_MAX) {
        r->got[r->n_got++] = m->counter;
    }
    if (is != NEW || known) {
        return;
    }
    r->told[r->next_told].is = true;
    r->told[r->next_told].session = r->session;
    r->told[r->next_told].hash = hash;
    r->told[r->next_told].at_ms = at_ms;
    r->next_told = (r->next_told + 1) % TOLD;
    if (from_before(m)) {
        return;
    }
    r->used = true;
    r->used_ms = bridge_ms();
    zb_relay_heard_t h = {.by = r->ieee, .node = m->heard.node, .profile = m->heard.profile, .cluster = m->heard.cluster,
                          .ep = m->heard.ep, .len = m->heard.len, .data = m->heard.data, .ago_ms = m->heard.ago_ms};
    memcpy(h.ieee, m->heard.ieee, 8);
    zb_net_relay_heard(&h);
}

static void take_in(const uint8_t *p, size_t len)
{
    const uint8_t *session = relay_session(p, len);
    uint32_t ip;
    for (int i = 0; i < s.n; i++) {
        relay_t *r = s.relay[i];
        if (!session) {
            if (r->link == L_SEEK && relay_address(p, len, r->host, &ip) && host_ok(ip)) {
                hello(r, ip);
            }
            continue;
        }
        relay_packet_t m;
        const bool mine = !memcmp(session, r->mine, RELAY_NONCE);
        const bool back = !memcmp(session, r->its, RELAY_NONCE) || !memcmp(session, r->forgot, RELAY_NONCE);
        if ((r->link == L_DOWN && !mine) || (!mine && !back) || !relay_read(p, len, r->key, relays_hmac, &m) ||
            back != (m.type == RELAY_UNKNOWN)) {
            continue;
        }
        if (m.type == RELAY_WELCOME) {
            r->count.welcomes++;
            r->welcome_ms = bridge_ms();
        }
        if (m.type == RELAY_UNKNOWN) {
            unknown(r, &m);
        } else if (m.type == RELAY_WELCOME && !is_open(r)) {
            linked(r, &m); // also when it comes late, after the bridge gave up: it is signed, and for the last look
        } else if (m.type == RELAY_NO_LINK && r->link == L_HELLO && !memcmp(m.no_link.ieee, r->ieee, 8)) {
            // Anybody can say so: the answer that counts may still come.
            r->why = m.no_link.why <= 3 && m.no_link.why > r->why ? m.no_link.why : r->why;
        } else if (is_open(r) && m.type != RELAY_WELCOME && m.type != RELAY_NO_LINK) {
            r->heard_ms = bridge_ms();
            if (m.type == RELAY_PONG && m.of == r->ping && r->ping && !memcmp(m.pong.ieee, r->ieee, 8)) {
                r->link = L_OPEN;
                r->ping = 0;
                r->tries = 0;
                told_state(r, &m.pong);
                step(r, r->at == AT_READY ? RELAY_PING_MS : RELAY_LOOK_MS);
            } else if (m.type == RELAY_RESULT) {
                resulted(r, &m);
            } else if (m.type == RELAY_HEARD_ONE) {
                handed_over(r, &m);
            }
        }
        return;
    }
}

// ---- What goes out, one packet at a time, with the lock held ------------------------------------------

// Those nobody waits for any longer.
static void jobs_tick(void)
{
    for (int i = 0; s.job && i < JOBS; i++) {
        job_t *j = &s.job[i];
        if (!j->is) {
            continue;
        }
        relay_t *r = relay_of(j->relay);
        const bool live = r && is_open(r) && j->session == r->session;
        const uint32_t out = j->times ? since(j->first_ms) : 0;
        if (!j->times && since(j->begun_ms) >= j->left_ms) {
            end(j, ZB_RELAY_UNSENT, "busy");
        } else if (live && r->link == L_OPEN && j->times && out >= RELAY_SILENT_MS && !j->known && since(r->heard_ms) >= out) {
            ask_it(r);
        } else if (j->times && out >= RELAY_SILENT_MS && !j->known && !live && harmless(j)) {
            end(j, ZB_RELAY_LOST, "undelivered");
            // Anything else keeps its device to itself while the router may still have it:
            // the next one would go another way and could be there first.
        } else if (j->times && out >= j->ttl_ms + RELAY_AFTER_MS) {
            end(j, ZB_RELAY_LOST, "undelivered");
        }
    }
}

static relay_to_t to_it(relay_t *r, uint32_t counter)
{
    return (relay_to_t){.key = r->key, .session = r->its, .counter = counter, .hmac = relays_hmac};
}

static size_t job_out(uint8_t *p, uint32_t *ip)
{
    for (int i = 0; s.job && i < JOBS; i++) {
        job_t *j = &s.job[i];
        relay_t *r = j->is ? relay_of(j->relay) : NULL;
        if (!r || r->link != L_OPEN || (j->times && (j->session != r->session || since(j->last_ms) < j->wait_ms))) {
            continue;
        }
        if (!j->times) {
            const uint32_t gone = since(j->begun_ms), left = gone < j->left_ms ? j->left_ms - gone : 0;
            j->ttl_ms = left < RELAY_TTL_MS ? left : RELAY_TTL_MS;
            j->first_ms = bridge_ms();
            j->counter = ++r->out;
            j->session = r->session;
        }
        const uint32_t t = since(j->first_ms);
        relay_send_t m = {.ms = (uint16_t)(t < j->ttl_ms ? j->ttl_ms - t : 0), .ep = j->ep, .profile = j->profile,
                          .cluster = j->cluster, .data = j->data, .len = j->len};
        memcpy(m.dev, j->dev, 8);
        j->last_ms = bridge_ms();
        j->wait_ms = again_ms(j->times);
        j->times += j->times < 200;
        const relay_to_t to = to_it(r, j->counter);
        *ip = r->to;
        return relay_send(p, &to, &m);
    }
    return 0;
}

static size_t link_out(relay_t *r, uint8_t *p, uint32_t *ip, uint16_t *port)
{
    *ip = r->to;
    if (is_open(r) && r->n_got) {
        const uint32_t counter = r->got[0];
        memmove(r->got, r->got + 1, --r->n_got * sizeof(r->got[0]));
        const relay_to_t to = to_it(r, ++r->out);
        return relay_got_it(p, &to, counter);
    }
    if (!r->given || !r->ip || since(r->step_ms) < r->wait_ms) {
        return 0;
    }
    if (r->link == L_DOWN) {
        look(r);
        *ip = r->to;
    }
    if (r->link == L_SEEK && r->tries == SEEKS) {
        look_failed(r, AT_AWAY);
        return 0;
    }
    if (r->link == L_SEEK) {
        r->tries++;
        step(r, RELAY_FIND_MS);
        *ip = MDNS_GROUP;
        *port = MDNS_PORT;
        return relay_question(p, IN_SIZE, r->host, MDNS_ID);
    }
    if (r->tries == TRIES && r->link == L_OPEN) {
        ask_it(r);
        return 0;
    }
    if (r->tries == TRIES && r->link == L_ASK) {
        lost(r);
        return 0;
    }
    if (r->tries == TRIES && r->why) {
        r->anew |= r->why > 1; // it left the network and came back, or was reset: the same key once more
        r->ask |= r->why == 1;
        look_failed(r, r->why == 1 ? AT_OFF : AT_NO_KEY);
        return 0;
    }
    if (r->tries == TRIES && !r->sought && r->host[0]) {
        r->link = L_SEEK; // it may have another address by now, and another device this one
        r->sought = true;
        r->tries = 0;
        step(r, 0);
        return 0;
    }
    if (r->tries == TRIES) {
        look_failed(r, AT_AWAY);
        return 0;
    }
    // The last one is given what is left of RELAY_SILENT_MS.
    step(r, r->tries == TRIES - 1 ? RELAY_SILENT_MS - 7 * RELAY_AGAIN_MS : again_ms(r->tries));
    r->tries++;
    if (r->link == L_HELLO) {
        const relay_to_t to = {.key = r->key, .hmac = relays_hmac};
        return relay_hello(p, &to, r->mine);
    }
    r->ping = r->ping ? r->ping : ++r->out;
    const relay_to_t to = to_it(r, r->ping);
    return relay_ping(p, &to);
}

// to: which router a hello goes to; none for anything else.
static size_t next_out(uint8_t *p, uint32_t *ip, uint16_t *port, uint8_t to[8])
{
    *port = RELAY_PORT;
    memset(to, 0, 8);
    size_t n = job_out(p, ip);
    for (int i = 0; !n && i < s.n; i++) {
        relay_t *r = s.relay[i];
        n = link_out(r, p, ip, port);
        if (n && r->link == L_HELLO) {
            r->count.hellos++;
            r->hello_ms = bridge_ms();
            memcpy(to, r->ieee, 8);
        }
    }
    return n;
}

// What became of a hello. One without a hardware address waits in the network's
// own queue for the answer to its question, and the network calls it sent.
static void called(const uint8_t to[8], bool there, int err)
{
    if ((there && !err) || !zb_ieee_set(to)) {
        return;
    }
    bridge_lock();
    relay_t *r = relay_of(to);
    if (r) {
        r->count.no_arp += !there;
        r->count.unsent += err != 0;
        r->count.err = err ? err : r->count.err;
    }
    bridge_unlock();
}

// ---- The socket, without the lock ---------------------------------------------------------------------

static bool open_socket(void)
{
    if (s.fd > 0) {
        return true;
    }
    if (s.fd_ms && since(s.fd_ms) < 1000) {
        return false;
    }
    s.fd_ms = bridge_ms() | 1;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd <= 0) {
        return false;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    s.fd = fd;
    return true;
}

static struct sockaddr_in address(uint32_t ip, uint16_t port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    a.sin_addr.s_addr = htonl(ip);
    return a;
}

void relays_poll(void)
{
    if (!s.n || !s.online) {
        if (s.fd > 0) {
            close(s.fd);
            s.fd = 0;
        }
        if (s.job) {
            bridge_lock();
            jobs_tick();
            bridge_unlock();
        }
        return;
    }
    const bool open = open_socket();
    for (int i = 0; open && i < 16; i++) {
        const int n = recvfrom(s.fd, s.packet, IN_SIZE, 0, NULL, NULL);
        if (n <= 0) {
            break;
        }
        bridge_lock();
        take_in(s.packet, (size_t)n);
        bridge_unlock();
    }
    bridge_lock();
    jobs_tick();
    bridge_unlock();
    for (int i = 0; open && i < 16; i++) {
        uint32_t ip = 0;
        uint16_t port = 0;
        uint8_t to[8];
        bridge_lock();
        const size_t n = next_out(s.packet, &ip, &port, to);
        bridge_unlock();
        if (!n) {
            break;
        }
        const struct sockaddr_in a = address(ip, port);
        const bool there = !zb_ieee_set(to) || nb_net_knows(a.sin_addr.s_addr);
        errno = 0;
        const bool sent = sendto(s.fd, s.packet, n, 0, (const struct sockaddr *)&a, sizeof(a)) >= 0; // one that fails is like one that gets lost
        called(to, there, sent ? 0 : errno ? errno : -1);
    }
}

// ---- For the page ---------------------------------------------------------------------------------------

void relays_json(const zb_dev_t *d, cJSON *o)
{
    cJSON *r = d->way ? cJSON_GetObjectItemCaseSensitive(o, "relay") : NULL;
    if (r) {
        const relay_t *is = relay_of(d->way->by);
        const at_t at = how(is);
        cJSON_AddStringToObject(r, "state", AT[at]);
        cJSON_AddBoolToObject(r, "now", d->way->lost && d->way->reached && at == AT_READY);
    }
}

cJSON *nb_bridge_relays_json(void)
{
    cJSON *a = cJSON_CreateArray();
    char t[20];
    bridge_lock();
    for (const zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        const relay_t *r = relay_of(d->ieee);
        if (!r && !zb_net_router_is(d)) {
            continue;
        }
        cJSON *o = cJSON_CreateObject();
        zb_ieee_text(t, d->ieee);
        cJSON_AddStringToObject(o, "ieee", t);
        if (r) {
            cJSON_AddStringToObject(o, "state", AT[how(r)]);
            cJSON_AddStringToObject(o, "host", r->host);
            const struct sockaddr_in at = address(r->ip, 0);
            cJSON_AddStringToObject(o, "ip", r->ip ? inet_ntoa_r(at.sin_addr, t, sizeof(t)) : "");
            if (r->link == L_OPEN) {
                cJSON_AddNumberToObject(o, "rssi", r->dbm);
            }
            if (r->used) {
                cJSON_AddNumberToObject(o, "used", since(r->used_ms) / 1000);
            }
            if (r->count.hellos) {
                cJSON_AddNumberToObject(o, "hellos", r->count.hellos);
                cJSON_AddNumberToObject(o, "hello_ago", since(r->hello_ms) / 1000);
                cJSON_AddNumberToObject(o, "unsent", r->count.unsent);
                cJSON_AddNumberToObject(o, "no_arp", r->count.no_arp);
                cJSON_AddNumberToObject(o, "welcomes", r->count.welcomes);
            }
            if (r->count.err) {
                cJSON_AddNumberToObject(o, "errno", r->count.err);
            }
            if (r->count.welcomes) {
                cJSON_AddNumberToObject(o, "welcome_ago", since(r->welcome_ms) / 1000);
            }
        }
        cJSON_AddItemToArray(a, o);
    }
    bridge_unlock();
    return a;
}

const char *nb_bridge_relay_test(const char *ieee)
{
    uint8_t id[8];
    const char *why = NULL;
    bridge_lock();
    const zb_dev_t *d = zb_ieee_parse(id, ieee) ? zb_net_by_ieee(id) : NULL;
    if (!d) {
        why = "no_device";
    } else if (!d->way) {
        why = "relay";
    } else if (s.test.is != T_NONE && s.test.is != T_DONE) {
        why = "busy";
    } else {
        memcpy(s.test.dev, id, 8);
        s.test.is = T_WANTED;
        s.test.came = NULL;
    }
    bridge_unlock();
    return why;
}

cJSON *nb_bridge_relay_test_json(const char *ieee)
{
    uint8_t id[8];
    cJSON *o = cJSON_CreateObject();
    bridge_lock();
    const bool mine = zb_ieee_parse(id, ieee) && !memcmp(id, s.test.dev, 8);
    cJSON_AddStringToObject(o, "state", !mine ? "none" : s.test.came ? "done" : "working");
    if (mine && s.test.came) {
        cJSON_AddStringToObject(o, "result", s.test.came);
    }
    bridge_unlock();
    return o;
}

#else // no USE_WIFI_BACKUP

const char *relays_check(const zb_dev_t *d, const cJSON *relay)
{
    (void)d;
    return relay ? "not_supported" : NULL;
}

void relays_set(zb_dev_t *d, const cJSON *relay)
{
    (void)d;
    (void)relay;
}

void relays_gone(const zb_dev_t *gone)
{
    (void)gone;
}

void relays_load(void)
{
}

bool relays_due(void)
{
    return false;
}

void relays_save(void)
{
}

void relays_tick(void)
{
}

void relays_poll(void)
{
}

void relays_json(const zb_dev_t *d, cJSON *o)
{
    (void)d;
    (void)o;
}

cJSON *nb_bridge_relays_json(void)
{
    return NULL;
}

const char *nb_bridge_relay_test(const char *ieee)
{
    (void)ieee;
    return "not_supported";
}

cJSON *nb_bridge_relay_test_json(const char *ieee)
{
    (void)ieee;
    return NULL;
}

#endif
