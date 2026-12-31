// SPDX-License-Identifier: GPL-3.0-or-later
//
// The links to ZigRouters (nb_relay.c as it is) and one of those (fake_zr.c), with
// a network between them that loses packets, doubles them, changes their order
// and spoils them, by a clock of the test's. Whatever happens, a message goes out
// once at most, never when the bridge was told that it didn't, and what a device
// said arrives.

#include <stdlib.h>

#include "check.h"
#include "../../components/nb_bridge/src/nb_relay.c"
#include "fake_zr.h"

#define STEP_MS 20

static uint32_t clock_ms = 5000;
static char *file;
static bool file_bad, connected = true;
static int locked;

// ---- The bridge around it ------------------------------------------------------------

static zb_dev_t *devs;
static struct {
    int asks, keys, forgets, shown, touched, heard;
    uint8_t key[RELAY_KEY], last[RELAY_HEARD], last_len;
    zb_relay_heard_t what;
} zb;

// The messages the test gives it, by the number in them.
#define WORDS 60000
static struct {
    uint8_t aired, told, came, heard, sessions;
    uint16_t dev;
} word[WORDS];
static uint16_t words;
static int came_n[ZB_RELAY_LATER + 1];

uint32_t bridge_ms(void) { return clock_ms; }
void bridge_lock(void) { CHECK(!locked++); }
void bridge_unlock(void) { CHECK(!--locked); }
void bridge_shown(zb_dev_t *d) { (void)d; zb.shown++; }
void bridge_touch(zb_dev_t *d) { (void)d; zb.touched++; }
bool nb_net_connected(void) { return connected; }
zb_dev_t *zb_net_devices(void) { return devs; }
uint8_t zb_net_ep_for(zb_dev_t *d, uint16_t cluster) { return zb_ep_has(&d->ep[0], cluster, false); }

zb_dev_t *zb_net_by_ieee(const uint8_t ieee[8])
{
    zb_dev_t *d = devs;
    while (d && memcmp(d->ieee, ieee, 8)) {
        d = d->next;
    }
    return d;
}

bool zb_net_router_is(const zb_dev_t *d) { return d->n_ep && zb_ep_has(&d->ep[0], 0xFCA0, false); }
bool zb_net_router_ask(zb_dev_t *d) { (void)d; zb.asks++; return true; }

bool zb_net_router_key(zb_dev_t *d, const uint8_t key[16])
{
    (void)d;
    zb.keys += key != NULL;
    zb.forgets += !key;
    if (key) {
        memcpy(zb.key, key, 16);
    }
    return true;
}

static uint16_t by_id[65536];

void zb_net_relayed(uint16_t id, zb_relay_came_t came)
{
    const uint16_t k = by_id[id];
    CHECK(locked == 1 && k);
    by_id[id] = 0; // told once
    word[k].told++;
    word[k].came = (uint8_t)came;
    came_n[came]++;
}

void zb_net_relay_heard(const zb_relay_heard_t *h)
{
    CHECK(locked == 1 && h->len && h->len <= RELAY_HEARD);
    zb.heard++;
    zb.what = *h;
    zb.last_len = h->len;
    memcpy(zb.last, h->data, h->len);
    if (h->cluster == 0x0B04 && h->len == 7) {
        word[h->data[5] | h->data[6] << 8].heard++;
    }
}

bool bridge_get_hex(const cJSON *o, const char *key, uint8_t *p, size_t n)
{
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, key));
    if (!v || strlen(v) != 2 * n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned x;
        if (sscanf(v + 2 * i, "%2x", &x) != 1) {
            return false;
        }
        p[i] = (uint8_t)x;
    }
    return true;
}

char *nb_fs_read(const char *name, size_t max, size_t *len)
{
    (void)max;
    (void)len;
    CHECK_STR(name, "relays.json");
    return file ? strdup(file) : NULL;
}

esp_err_t nb_fs_write(const char *name, const void *data, size_t len)
{
    CHECK_STR(name, "relays.json");
    CHECK(!locked);
    if (file_bad) {
        return -1;
    }
    free(file);
    file = strndup(data, len);
    return ESP_OK;
}

#include "fake_lan.h"

// ---- The air -----------------------------------------------------------------------------

static struct {
    bool far;                   // nobody is near
    int fail;                   // so many in 100 aren't confirmed
    uint32_t takes;             // the most until that is known
    bool forgets;               // it never is
    struct {
        bool used, ok;
        uint8_t tag;
        uint32_t at;
    } out[8];
    int aired;
    uint8_t last[ZB_RELAY_MAX], last_len;
    uint16_t cluster;
} air;

bool zr_near(const uint8_t dev[8]) { return !air.far && dev[0] < 9; }

void zr_air(const uint8_t dev[8], uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len, uint8_t tag)
{
    CHECK(profile == 0x0104 && ep == 1 && len && len <= ZB_RELAY_MAX);
    air.aired++;
    air.cluster = cluster;
    air.last_len = len;
    memcpy(air.last, data, len);
    if (cluster == 0x0008) {
        const uint16_t k = (uint16_t)(data[4] | data[5] << 8);
        word[k].aired++;
        CHECK(word[k].dev == dev[0]);
    }
    int i = 0;
    while (i < 8 && air.out[i].used) {
        i++;
    }
    CHECK(i < 8);
    air.out[i].used = !air.forgets;
    air.out[i].ok = rand() % 100 >= air.fail;
    air.out[i].tag = tag;
    air.out[i].at = clock_ms + 1 + (air.takes ? (uint32_t)rand() % air.takes : 0);
}

// ---- The test ------------------------------------------------------------------------------

static void told(zb_dev_t *d, const char *host, int64_t ip, int version, int key);
static bool takes_keys;         // it answers over Zigbee

static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += STEP_MS) {
        if (takes_keys && s.n && s.relay[0]->keys && !s.relay[0]->given) {
            told(zb_net_by_ieee(s.relay[0]->ieee), NULL, -1, -1, 0);
        }
        clock_ms += STEP_MS;
        zr_clock = clock_ms;
        lan_tick();
        for (int i = 0; i < 8; i++) {
            if (air.out[i].used && (int32_t)(clock_ms - air.out[i].at) >= 0) {
                air.out[i].used = false;
                zr_sent(air.out[i].tag, air.out[i].ok);
            }
        }
        zr_loop();
        bridge_lock();
        relays_tick();
        bridge_unlock();
        if (relays_due()) {
            relays_save();
        }
        relays_poll();
    }
}

static zb_dev_t *device(uint8_t id, uint16_t cluster)
{
    zb_dev_t *d = zb_dev_new((const uint8_t[8]){id, 2, 3, 4, 5, 6, 7, 0});
    d->node = id;
    zb_ep_set_clusters(zb_dev_add_ep(d, 1), &cluster, 1, NULL, 0);
    d->next = devs;
    devs = d;
    return d;
}

static void choose(zb_dev_t *d, const char *json, const char *why)
{
    cJSON *o = cJSON_Parse(json);
    bridge_lock();
    const char *is = relays_check(d, o);
    CHECK(why ? is && !strcmp(is, why) : !is);
    if (!is) {
        relays_set(d, o);
    }
    bridge_unlock();
    cJSON_Delete(o);
}

static const char *state(zb_dev_t *d)
{
    static char t[200];
    cJSON *o = zb_dev_json(d, true);
    relays_json(d, o);
    const cJSON *r = cJSON_GetObjectItem(o, "relay");
    snprintf(t, sizeof(t), "%s", r ? cJSON_GetObjectItem(r, "state")->valuestring : "-");
    cJSON_Delete(o);
    return t;
}

static bool there(const zb_dev_t *d)
{
    return d->way && relays_there(NULL, d->way->by);
}

// A step of its own size. Which it is, or 0: it wasn't taken.
static uint16_t give(zb_dev_t *d, uint16_t k, uint32_t left_ms)
{
    static uint16_t id;
    if (!k) {
        k = ++words;
        word[k].dev = d->ieee[0];
    }
    const uint8_t m[] = {0x11, 7, 0x06, 0, (uint8_t)k, (uint8_t)(k >> 8)};
    id = id == 0xFFFF ? 1 : id + 1;
    const zb_relay_ask_t a = {.id = id, .dev = d, .by = d->way ? d->way->by : NULL, .profile = 0x0104, .cluster = 0x0008, .ep = 1, .len = sizeof(m), .data = m, .left_ms = left_ms};
    bridge_lock();
    by_id[id] = k;
    const bool taken = there(d) && relays_send(NULL, &a);
    by_id[id] = taken ? k : 0;
    word[k].dev = taken ? word[k].dev : 0;
    bridge_unlock();
    return taken ? k : 0;
}

static int sent(zb_dev_t *d)
{
    const uint16_t k = give(d, 0, 8000);
    if (!k) {
        return -1;
    }
    const uint32_t began = clock_ms;
    while (!word[k].told && clock_ms - began < 25000) {
        run(STEP_MS);
    }
    CHECK(word[k].told == 1);
    return word[k].came;
}

static void told(zb_dev_t *d, const char *host, int64_t ip, int version, int key)
{
    const zb_router_told_t t = {.host = host, .has_ip = ip >= 0, .ip = (uint32_t)ip, .has_version = version >= 0, .version = (uint8_t)version,
                                .has_key = key >= 0, .key = (uint8_t)key};
    bridge_lock();
    relays_told(NULL, d, &t);
    bridge_unlock();
}

static void device_says(uint8_t id, uint16_t k)
{
    const uint8_t m[] = {0x18, (uint8_t)k, 0x0A, 0, 0x21, (uint8_t)k, (uint8_t)(k >> 8)};
    zr_heard((const uint8_t[8]){id, 2, 3, 4, 5, 6, 7, 0}, id, 0x0104, 0x0B04, 1, m, sizeof(m));
}

static const char *tested(const char *id)
{
    static char t[120];
    CHECK(!nb_bridge_relay_test(id));
    for (int i = 0; i < 1000; i++) {
        run(STEP_MS);
        cJSON *o = nb_bridge_relay_test_json(id);
        char *text = cJSON_PrintUnformatted(o);
        snprintf(t, sizeof(t), "%s", text);
        cJSON_free(text);
        cJSON_Delete(o);
        if (strstr(t, "done")) {
            const char *is = strstr(t, "result");
            snprintf(t, sizeof(t), "%s", is ? is + 9 : "?");
            t[strcspn(t, "\"")] = 0;
            return t;
        }
    }
    return "never";
}

// What went out and what came back to begin a link, and an answer that comes late.
static void counted(zb_dev_t *lamp, const char *id)
{
    relay_t *q = s.relay[0];
    count_t was = q->count;
    int hellos = zr.hellos;
    lan.strange = true; // no hardware address: the network says that it was sent
    run(120000);
    CHECK(!there(lamp) && zr.hellos == hellos && q->count.hellos > was.hellos + 6 && !q->count.unsent && !q->count.err);
    CHECK(q->count.no_arp - was.no_arp == q->count.hellos - was.hellos && q->count.welcomes == was.welcomes);
    lan.strange = false;
    lan.full = true;
    was = q->count;
    run(300000);
    CHECK(!there(lamp) && q->count.unsent - was.unsent == q->count.hellos - was.hellos && q->count.unsent && q->count.err == ENOMEM);
    CHECK(q->count.no_arp == was.no_arp);
    lan.full = false;
    was = q->count;
    CHECK_STR(tested(id), "delivered");
    CHECK(there(lamp) && !q->gone && q->count.hellos == was.hellos + 1 && zr.hellos == hellos + 1 && q->count.welcomes == was.welcomes + 1);

    lan.there = false;
    run(70000);
    CHECK(!there(lamp));
    lan.there = true;
    hellos = zr.hellos;
    while (zr.hellos == hellos) {
        run(STEP_MS);
    }
    lan.there = false; // the answer is all that gets through, and that late
    for (int i = 0; i < 200; i++) {
        wire[i].at += wire[i].used ? 20000 : 0;
    }
    was = q->count;
    run(19000);
    CHECK_STR(state(lamp), "away");
    CHECK(q->count.welcomes == was.welcomes);
    lan.there = true;
    run(1200);
    CHECK(there(lamp) && q->count.welcomes == was.welcomes + 1);
    CHECK_STR(tested(id), "delivered");
}

static void forget_all(void)
{
    if (s.fd > 0) {
        sim_close(s.fd);
    }
    while (s.n) {
        cJSON_free(s.relay[--s.n]);
    }
    cJSON_free(s.job);
    cJSON_free(s.packet);
    memset(&s, 0, sizeof(s));
}

int main(int argc, char **argv)
{
    srand(argc > 1 ? (unsigned)atoi(argv[1]) : 4);
    zb_dev_t *lamp = device(1, 0x0006), *lamp2 = device(2, 0x0008), *r = device(9, 0xFCA0), *r2 = device(10, 0xFCA0);
    char by[60], id[17], id2[17];
    zb_ieee_text(id, r->ieee);
    snprintf(by, sizeof(by), "{\"by\":\"%s\"}", id);
    zb_ieee_text(id, lamp->ieee);
    zb_ieee_text(id2, lamp2->ieee);

    // Which one: only a router that can, never by itself, and for nobody asleep.
    relays_load();
    CHECK(!there(lamp) && !relays_due());
    run(1000);
    CHECK(!lan.open);
    choose(lamp, "{\"by\":\"0102\"}", "bad_request");
    choose(lamp, "{}", "bad_request");
    choose(lamp, "{\"by\":\"0007060504030202\",\"reports\":1}", "bad_request");
    choose(lamp, "{\"by\":\"0007060504030202\"}", "relay"); // the other lamp
    choose(r, by, "relay");
    lamp->sleepy = true;
    choose(lamp, by, "relay");
    lamp->sleepy = false;
    choose(lamp, by, NULL);
    CHECK(relays_check(lamp, NULL) == NULL);
    CHECK_STR(state(lamp), "no_key");
    CHECK_STR(state(lamp2), "-");
    run(100);
    CHECK(zb.asks == 1 && zb.keys == 1 && file && !there(lamp) && !lan.packets);
    CHECK_STR(tested(id), "no_key");
    char hex[33];
    for (int i = 0; i < 16; i++) {
        snprintf(hex + 2 * i, 3, "%02X", zb.key[i]);
    }
    CHECK(strstr(file, hex) != NULL);
    // Not heard: again, but seldom.
    run(600000);
    CHECK(zb.keys >= 5 && zb.keys <= 7 && zb.asks <= 3);

    // It answers over Zigbee, then there is a link over Wi-Fi.
    memcpy(zr.ieee, r->ieee, 8);
    memcpy(zr.key, zb.key, 16);
    zr.has_key = zr.online = lan.there = true;
    lan.ip = ROUTER;
    air.takes = 300;
    told(r2, "Another", 0x0A000006, 1, 0); // one nobody uses
    told(r, "a b", 0x7F000001, 1, -1);     // no name, no address
    CHECK(!s.relay[0]->host[0] && !s.relay[0]->ip);
    told(r, "ZigRouter-5", ROUTER, 1, -1);
    told(r, NULL, -1, -1, 0);
    zb.shown = 0;
    run(1000);
    CHECK_STR(state(lamp), "ready");
    CHECK(zb.shown >= 1 && zr.hellos == 1 && zr.pings == 1 && zr.sessions == 1 && there(lamp));
    cJSON *list = nb_bridge_relays_json();
    char *text = cJSON_PrintUnformatted(list);
    CHECK_STR(text, "[{\"ieee\":\"000706050403020A\"},{\"ieee\":\"0007060504030209\",\"state\":\"ready\",\"host\":\"ZigRouter-5\",\"ip\":\"10.0.0.5\",\"rssi\":-61,"
                    "\"hellos\":1,\"hello_ago\":0,\"unsent\":0,\"no_arp\":0,\"welcomes\":1,\"welcome_ago\":0}]");
    cJSON_free(text);
    cJSON_Delete(list);
    lan.packets = 0;
    run(3600000);
    CHECK(zr.pings >= 60 && zr.pings <= 62 && lan.packets <= 61 && zr.sessions == 1); // one a minute, and nothing else

    // Messages, and what comes of them.
    CHECK(sent(lamp) == ZB_RELAY_DELIVERED && air.aired == 1 && air.last_len == 6);
    air.takes = 6000;
    CHECK(sent(lamp) == ZB_RELAY_DELIVERED && air.aired == 2);
    air.forgets = true;
    CHECK(sent(lamp) == ZB_RELAY_LOST && air.aired == 3);
    air.forgets = false;
    air.takes = 300;
    air.fail = 100;
    CHECK(sent(lamp) == ZB_RELAY_LOST && air.aired == 4);
    air.fail = 0;
    air.far = true;
    CHECK(sent(lamp) == ZB_RELAY_NOT_NEAR);
    air.far = false;
    zr.online = false;
    CHECK(sent(lamp) == ZB_RELAY_UNSENT);
    CHECK_STR(state(lamp), "offline");
    CHECK(sent(lamp) == -1); // at once, until it says otherwise
    CHECK_STR(tested(id), "offline");
    run(1000);
    zr.online = true;
    run(31000);
    CHECK_STR(state(lamp), "ready");
    CHECK(air.aired == 4);

    // At one router, no more than it takes.
    choose(lamp2, by, NULL);
    air.takes = 1;
    uint16_t k[6];
    for (int i = 0; i < 6; i++) {
        k[i] = give(i & 1 ? lamp2 : lamp, 0, 8000);
    }
    CHECK(k[3] && !k[4] && !k[5]);
    run(400);
    CHECK(air.aired == 8 && word[k[0]].came == ZB_RELAY_DELIVERED && word[k[3]].told == 1);
    // Nothing any more when its time was over before it could go.
    lan.there = false;
    k[0] = give(lamp, 0, 100);
    run(2000);
    CHECK(!word[k[0]].told); // it went out at once, so nobody knows yet
    lan.there = true;
    run(3000);
    CHECK(word[k[0]].told == 1 && word[k[0]].came == ZB_RELAY_UNSENT && !word[k[0]].aired && zr.expired == 1);

    // Right after a restart: the first one that is answered with "unknown" was
    // never looked at.
    zr_restart();
    CHECK(sent(lamp) == ZB_RELAY_LATER && !word[words].aired);
    run(200);
    CHECK(there(lamp) && sent(lamp) == ZB_RELAY_DELIVERED);
    // It restarts with the message, and says so: nobody knows.
    air.forgets = true;
    k[0] = give(lamp, 0, 8000);
    run(100);
    zr_restart();
    air.forgets = false;
    run(4000);
    CHECK(word[k[0]].aired == 1 && word[k[0]].told == 1 && word[k[0]].came == ZB_RELAY_LOST);
    air.takes = 300;
    run(1000);
    CHECK(there(lamp));
    zr_restart(); // the page's own question is asked again by itself
    CHECK_STR(tested(id), "delivered");
    CHECK(air.cluster == 0x0006 && air.last_len == 5 && !(air.last[0] & 1) && !air.last[2]);
    CHECK_STR(tested(id2), "delivered"); // one that isn't switched is asked for something else
    CHECK(air.cluster == 0x0000);
    air.far = true;
    CHECK_STR(tested(id), "not_near");
    air.far = false;

    // It is gone. That is known after 3 seconds, and what follows goes by Zigbee.
    // But what is under way there may still arrive, so its device gets nothing else
    // until that is over.
    lan.there = false;
    uint32_t began = clock_ms;
    k[0] = give(lamp, 0, 8000);
    run(2900);
    CHECK(there(lamp));
    run(300);
    CHECK(!there(lamp) && !word[k[0]].told);
    while (!word[k[0]].told && clock_ms - began < 25000) {
        run(STEP_MS);
    }
    CHECK(word[k[0]].came == ZB_RELAY_LOST && clock_ms - began >= 11000 && clock_ms - began <= 12100);
    run(6000);
    CHECK_STR(state(lamp), "away");
    CHECK_STR(tested(id), "away");
    lan.packets = lan.questions = 0;
    const int asked = zb.asks;
    run(3600000);
    CHECK(lan.packets <= 40 && lan.questions <= 30 && zb.asks <= asked + 2);
    lan.there = true;
    CHECK_STR(tested(id), "delivered"); // somebody asks: at once
    CHECK(there(lamp));
    // Nobody sends anything: a minute later it is seen all the same.
    lan.there = false;
    run(70000);
    CHECK(!there(lamp));
    // Missed once, it says over Zigbee that it is where it was. That is no reason
    // to look again at once, and miss it again. Missed for longer, it is.
    told(r, "ZigRouter-5", ROUTER, 1, -1);
    lan.packets = 0;
    run(5000);
    CHECK(!lan.packets);
    run(300000);
    lan.there = true;
    told(r, "ZigRouter-5", ROUTER, 1, -1);
    run(500);
    CHECK_STR(state(lamp), "ready");
    counted(lamp, id);

    // Its address changes: it says so over Zigbee and the link goes along, or it
    // is found by its name, and kept.
    lan.ip = 0x0A000066;
    told(r, NULL, lan.ip, -1, -1);
    const int sessions = zr.sessions;
    CHECK(sent(lamp) == ZB_RELAY_DELIVERED && zr.sessions == sessions);
    lan.ip = lan.named_ip = 0x0A000077;
    lan.questions = 0;
    run(75000);
    CHECK(there(lamp) && lan.questions == 1 && sent(lamp) == ZB_RELAY_DELIVERED && strstr(file, "167772279"));
    lan.named_ip = 0;

    // Switched off there, another key, none, another router: it is what the
    // page says, and the same key is handed over once more.
    zr.off = true;
    zr_restart();
    CHECK(sent(lamp) == ZB_RELAY_LOST);
    run(1000);
    CHECK_STR(state(lamp), "off");
    CHECK(sent(lamp) == -1);
    CHECK_STR(tested(id), "off");
    zr.off = false;
    told(r, NULL, -1, 1, -1);
    run(500);
    CHECK_STR(state(lamp), "ready");
    told(r, NULL, -1, 0, -1); // it says so itself
    CHECK_STR(state(lamp), "off");
    CHECK(!there(lamp));
    told(r, NULL, -1, 1, -1);
    run(500);
    CHECK(there(lamp));
    zr.key[0] ^= 1;
    zr_restart();
    run(70000);
    CHECK_STR(state(lamp), "no_key");
    zr.key[0] ^= 1;
    CHECK(zb.keys && !memcmp(zb.key, zr.key, 16));
    told(r, NULL, -1, -1, 0);
    run(500);
    CHECK(there(lamp));
    // Nobody signs that it has no key, so anybody may say it: that costs one
    // message in ten minutes at most, and nothing when it is there.
    run(600000);
    lan.there = false;
    zb.keys = 0;
    for (int i = 0; i < 3600; i++) {
        uint8_t p[25] = {'Z', 'R', 1, 0x8E};
        memcpy(p + 4, s.relay[0]->mine, 8);
        p[4] ^= i < 1800; // not what it was asked with
        p[16] = 2 + i % 2;
        memcpy(p + 17, r->ieee, 8);
        put(true, lan.ip, p, sizeof(p));
        CHECK(i != 1799 || !zb.keys);
        run(1000);
    }
    CHECK(zb.keys >= 2 && zb.keys <= 4);
    lan.there = true;
    run(600000);
    CHECK(there(lamp) && zb.keys <= 4);
    zr.ieee[0] ^= 1;
    zr_restart();
    run(70000);
    CHECK_STR(state(lamp), "away");
    zr.ieee[0] ^= 1;
    // The bridge's own network goes and comes back.
    run(600000);
    CHECK(there(lamp));
    connected = false;
    run(1000);
    CHECK(!there(lamp) && !lan.open);
    run(300000);
    connected = true;
    run(500);
    CHECK(there(lamp) && sent(lamp) == ZB_RELAY_DELIVERED);
    connected = false;
    k[0] = give(lamp, 0, 8000);
    run(10000);
    CHECK(word[k[0]].told == 1 && word[k[0]].came == ZB_RELAY_UNSENT && !word[k[0]].aired);
    connected = true;
    lan.half = true; // and without a socket
    run(5000);
    k[0] = give(lamp, 0, 2000);
    run(4000);
    CHECK(word[k[0]].told == 1 && word[k[0]].came != ZB_RELAY_DELIVERED && !word[k[0]].aired);
    lan.half = false;
    run(60000);
    CHECK(there(lamp));

    // What devices say: each once, also what waited there, and whose it is.
    zb.heard = 0;
    device_says(1, 1);
    run(100);
    CHECK(zb.heard == 1 && !memcmp(zb.what.by, r->ieee, 8) && zb.what.ieee[0] == 1 && zb.what.node == 1 && zb.what.cluster == 0x0B04 && zb.what.ago_ms < 100);
    run(10000);
    CHECK(zb.heard == 1);
    zr_restart();
    for (uint16_t i = 1; i <= 5; i++) {
        device_says(2, i);
    }
    run(62000);
    CHECK(zb.heard == 6 && zb.last_len == 7 && zb.last[5] == 5); // kept there until the link is back
    lan.there = false;
    device_says(2, 6);
    run(62000);
    lan.there = true;
    run(120000);
    CHECK(zb.heard == 6 && there(lamp)); // older than a minute
    // One that always says the same, its number included.
    for (int i = 0; i < 3; i++) {
        device_says(2, 7);
        run(2000);
    }
    CHECK(zb.heard == 9);
    // A message that never had its turn is given back long before zb_net gives it up.
    lan.there = false;
    const uint16_t first = give(lamp, 0, 60000);
    while (s.relay[0]->link != L_ASK) {
        run(10);
    }
    while (s.relay[0]->link != L_OPEN) { // it comes back for a moment, and is gone before the next went out
        lan.there = true;
        run(1);
    }
    lan.there = false;
    const uint16_t second = give(lamp, 0, 60000);
    s.relay[0]->link = L_DOWN;
    s.relay[0]->step_ms = clock_ms;
    s.relay[0]->wait_ms = 3600000;
    run(WAIT_MS + 100);
    CHECK(first && second && word[second].told == 1 && word[second].came == ZB_RELAY_UNSENT);
    s.relay[0]->wait_ms = 0;
    lan.there = true;
    run(30000);
    CHECK(there(lamp));

    // Whatever happens on the way.
    memset(word, 0, sizeof(word));
    memset(came_n, 0, sizeof(came_n));
    words = 0;
    int said = 0, unheard = 0, again = 0, twice = 0, lied = 0, untrue = 0, never = 0, given = 0, restarts = 0;
    uint32_t longest = 0;
    takes_keys = true;
    for (int round = 0; round < 1500; round++) {
        const int how = rand() % 6;
        lan.lose = how == 1 || how == 5 ? rand() % 50 : 0;
        lan.twice = how == 2 || how == 5 ? rand() % 60 : 0;
        lan.slow = (uint32_t)(how == 3 || how == 5 ? 1 + rand() % 900 : 1 + rand() % 30);
        lan.garble = how == 4 || how == 5 ? rand() % 30 : 0;
        air.takes = (uint32_t)(1 + rand() % (rand() % 4 ? 400 : 5500));
        air.fail = rand() % 4 ? 0 : rand() % 100;
        air.far = rand() % 12 == 0;
        zr.online = rand() % 15 != 0;
        const uint16_t from = words;
        uint16_t open[2] = {0, 0};
        const bool restart = rand() % 5 == 0;
        for (int i = 0; i < 10; i++) {
            const int which = rand() % 2;
            zb_dev_t *d = which ? lamp2 : lamp;
            // As zb_net does: one at a time for each device, and again what surely
            // wasn't sent.
            if (!open[which] || (word[open[which]].told && word[open[which]].came != ZB_RELAY_LATER)) {
                open[which] = give(d, 0, 8000);
                given += open[which] != 0;
            } else if (word[open[which]].told) {
                word[open[which]].told = 0;
                if (!give(d, open[which], 8000)) {
                    word[open[which]].dev = d->ieee[0];
                    word[open[which]].told = 1;
                    word[open[which]].came = ZB_RELAY_UNSENT;
                    open[which] = 0;
                }
            }
            if (rand() % 3 == 0) {
                // Not where the router forgets it by itself.
                const uint16_t w = ++words;
                word[w].dev = 0xFFFF;
                word[w].sessions = lan.there ? (uint8_t)zr.sessions : 0;
                if (lan.there) {
                    device_says(1, w);
                }
            }
            if (restart && rand() % 8 == 0 && !lan.back_ms) {
                zr_restart();
                lan.there = false;
                lan.back_ms = clock_ms + 1000 + (uint32_t)rand() % 3000;
                memset(air.out, 0, sizeof(air.out));
                restarts++;
                for (uint16_t w = from + 1; w <= words; w++) {
                    word[w].sessions = word[w].dev == 0xFFFF ? 0 : word[w].sessions; // what it kept is gone
                }
            }
            const uint32_t t = (uint32_t)(rand() % 1500);
            run(t);
        }
        lan.lose = lan.twice = lan.garble = 0;
        lan.slow = 1;
        zr.online = true;
        air.fail = 0;
        air.far = false;
        const uint32_t end_ms = clock_ms;
        for (bool waits = true; waits && clock_ms - end_ms < 30000;) {
            run(100);
            waits = false;
            for (uint16_t w = from + 1; w <= words; w++) {
                waits |= word[w].dev != 0xFFFF && word[w].dev && !word[w].told;
            }
        }
        longest = clock_ms - end_ms > longest ? clock_ms - end_ms : longest;
        run(62000); // it restarted, and is asked once a minute
        for (uint16_t w = from + 1; w <= words; w++) {
            if (word[w].dev == 0xFFFF) {
                said++;
                unheard += word[w].sessions && !word[w].heard; // said to one that was there
                again += word[w].heard > 1;
                continue;
            }
            if (!word[w].dev) {
                continue; // the link wasn't there, and it wasn't taken
            }
            const bool not_sent = word[w].came == ZB_RELAY_UNSENT || word[w].came == ZB_RELAY_NOT_NEAR || word[w].came == ZB_RELAY_LATER;
            never += word[w].told != 1 && word[w].came != ZB_RELAY_LATER;
            twice += word[w].aired > 1;
            lied += word[w].told && not_sent && word[w].aired;
            untrue += word[w].told && word[w].came == ZB_RELAY_DELIVERED && word[w].aired != 1;
        }
        for (int i = 0; i < 100 && !there(lamp); i++) { // it was missed often, or got a new key
            run(6000);
        }
        CHECK(there(lamp));
        if (words > WORDS - 100) {
            break;
        }
    }
    printf("  %d messages (%d delivered, %d lost, %d not near, %d unsent, %d later), %d restarts: %d twice, %d lied, %d untrue, %d never, %u ms at the most\n",
           given, came_n[ZB_RELAY_DELIVERED], came_n[ZB_RELAY_LOST], came_n[ZB_RELAY_NOT_NEAR],
           came_n[ZB_RELAY_UNSENT], came_n[ZB_RELAY_LATER], restarts, twice, lied, untrue, never, (unsigned)longest);
    printf("  %d reports: %d not heard, %d heard again\n", said, unheard, again);
    CHECK(!twice && !lied && !untrue && !never && longest < 13000);
    CHECK(!unheard && again < said / 100);

    takes_keys = false;

    // Anything from anybody.
    for (int i = 0; i < 100000; i++) {
        uint8_t p[IN_SIZE];
        const size_t n = 1 + (size_t)rand() % (i % 3 ? 90 : IN_SIZE);
        for (size_t b = 0; b < n; b++) {
            p[b] = (uint8_t)rand();
        }
        if (n > 20) {
            memcpy(p, "ZR\1", 3);
            p[3] = (uint8_t)(rand() % 2 ? 0x81 + rand() % 5 : rand());
            memcpy(p + 4, rand() % 2 ? s.relay[0]->mine : s.relay[0]->its, 8);
        }
        uint8_t *exact = malloc(n);
        memcpy(exact, p, n);
        bridge_lock();
        take_in(exact, n);
        bridge_unlock();
        free(exact);
    }
    run(1000);
    CHECK(there(lamp) && sent(lamp) == ZB_RELAY_DELIVERED);

    // The file: as it was, and only for devices that are here.
    choose(lamp2, "null", NULL);
    file_bad = true;
    s.unsaved = true;
    char *was = strdup(file);
    run(1000);
    CHECK(relays_due() == false && s.unsaved);
    file_bad = false;
    run(70000);
    CHECK(!s.unsaved && !strcmp(file, was));
    free(was);
    forget_all();
    zb.keys = 0;
    relays_load();
    CHECK(s.n == 1 && s.relay[0]->given && s.relay[0]->ip == lan.ip && !memcmp(s.relay[0]->key, zr.key, 16) && !s.unsaved);
    run(200);
    CHECK(there(lamp) && sent(lamp) == ZB_RELAY_DELIVERED && !zb.keys);
    free(file);
    file = strdup("[{\"ieee\":\"0007060504030209\",\"key\":\"12\"},7,{\"ieee\":5},{\"ieee\":\"000706050403020A\",\"key\":\"101112131415161718191A1B1C1D1E1F\"}]");
    forget_all();
    relays_load();
    CHECK(s.n == 1 && !s.relay[0]->given && s.unsaved); // a new one for the first, none for the last

    // Nobody needs it any more, and it goes, with a message under way as well.
    choose(lamp2, by, NULL);
    memcpy(zr.key, s.relay[0]->key, 16);
    told(r, "ZigRouter-5", lan.ip, 1, 0);
    run(1000);
    zb.forgets = 0;
    air.takes = 5000;
    k[0] = give(lamp, 0, 8000);
    run(100);
    choose(lamp, "null", NULL);
    CHECK(!lamp->way && s.n == 1 && !zb.forgets);
    choose(lamp2, "null", NULL);
    CHECK(!lamp2->way && s.n == 0 && zb.forgets == 1 && word[k[0]].told == 1 && word[k[0]].came == ZB_RELAY_LOST);
    run(100);
    CHECK(!lan.open);
    choose(lamp, by, NULL);
    run(100);
    zb.touched = 0;
    bridge_lock();
    relays_gone(r);
    bridge_unlock();
    CHECK(!lamp->way && !s.n && zb.touched == 1);
    choose(lamp, by, NULL);
    bridge_lock();
    relays_gone(lamp);
    bridge_unlock();
    CHECK(!lamp->way && !s.n);
    run(3000);
    CHECK(!lan.open && strcmp(file, "[]") == 0);
    // As many as there is room for.
    char one[60];
    for (int i = 0; i < RELAYS_MAX + 1; i++) {
        zb_dev_t *l = device((uint8_t)(20 + i), 0x0006), *z = device((uint8_t)(40 + i), 0xFCA0);
        zb_ieee_text(id, z->ieee);
        snprintf(one, sizeof(one), "{\"by\":\"%s\"}", id);
        choose(l, one, i < RELAYS_MAX ? NULL : "too_many");
    }
    run(1000);
    // Two of them aren't chosen any more and have bindings left to undo: the one
    // that waited longer gives its place up.
    zb_dev_t *l[2], *z = NULL;
    uint8_t left[2][8];
    for (int i = 0; i < 2; i++) {
        l[i] = zb_net_by_ieee((const uint8_t[8]){(uint8_t)(23 - i), 2, 3, 4, 5, 6, 7, 0});
        CHECK(l[i] && l[i]->way && zb_dev_tie(l[i], l[i]->way->by));
        memcpy(left[i], l[i]->way->by, 8);
        choose(l[i], "null", NULL);
        run(5000);
    }
    CHECK(s.n == RELAYS_MAX && relay_of(left[0]) && relay_of(left[1]));
    for (int i = 0; i < 3; i++) {
        z = device((uint8_t)(60 + i), 0xFCA0);
        zb_ieee_text(id, z->ieee);
        snprintf(one, sizeof(one), "{\"by\":\"%s\"}", id);
        choose(lamp, one, NULL); // after the first its own from before goes instead
        CHECK(s.n == RELAYS_MAX && relay_of(z->ieee) && !relay_of(left[0]) && relay_of(left[1]));
        run(5000);
    }
    CHECK(l[0]->tie && l[1]->tie); // for Zigbee
    // A day, whatever else happens, and then the key goes back.
    CHECK(zb_dev_tie(lamp, z->ieee));
    choose(lamp, "null", NULL);
    const int n = s.n, forgets = zb.forgets;
    run(LEAVING_MS - 5000);
    CHECK(s.n == n - 1 && zb.forgets == forgets + 1 && !relay_of(left[1]) && relay_of(z->ieee));
    run(7000);
    CHECK(s.n == n - 2 && zb.forgets == forgets + 2 && !relay_of(z->ieee) && lamp->tie);
    forget_all();
    free(file);
    return report("test_relays");
}
