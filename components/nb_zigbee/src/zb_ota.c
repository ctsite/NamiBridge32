// SPDX-License-Identifier: GPL-3.0-or-later
//
// New firmware for a Zigbee device over the air (cluster 0x0019). The device
// leads: told that there is something, it says what it has, is offered the
// image, fetches it block by block, checks it and installs it by itself.
//
// One device at a time, and by hand only: a device that asks on its own hears
// that there is nothing new. The image has to say that it is for what the
// device said of itself (maker, kind, hardware) and be newer. Whether its
// content is sound only the device can tell, by the maker's signature.

#include "nb_features.h"
#include "zb_net_i.h"

#ifdef USE_DEVICE_UPDATES

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OTA 0x0019
enum { NOTIFY, QUERY, QUERY_RSP, BLOCK, PAGE, BLOCK_RSP, END, END_RSP };
enum { ST_OK = 0, ST_MALFORMED = 0x80, ST_NO_COMMAND = 0x81, ST_ABORT = 0x95, ST_NO_IMAGE = 0x98 };

#define BLOCK_MAX 50        // as Zigbee2MQTT: whole in one message, on any way
#define PACE 250            // between two blocks, which leaves the network room for the rest
#define NOTIFY_MS 6000
#define ASK_MS 30000
#define OFFER_MS 150000
#define QUIET_MS 150000     // no word meanwhile: it is over
#define QUIET_LONG_MS 3600000
#define INSTALL_ASK_MS 15000
#define INSTALL_MS 900000

typedef enum { P_NONE, P_ASK, P_KNOWN, P_SILENT, P_OFFER, P_SEND, P_INSTALL, P_DONE, P_FAILED } phase_t;
static const char *const PHASE[] = {"none", "asking", "known", "silent", "offered", "sending", "installing", "done", "failed"};

static struct {
    phase_t phase;
    uint8_t ieee[8], ep;
    uint16_t manuf, type, hw;
    bool has_hw, stop;
    uint32_t version;
    const char *why;
    const uint8_t *image;   // read where it is, and given back by drop()
    void (*drop)(void *image);
    uint32_t len, to, at;   // its length and version, and how far the device is
    uint32_t since_ms, told_ms, heard_ms, sent_ms;
    bool wanted;            // a block, once it is time for it
    uint32_t offset;
    uint8_t max;
    zb_aps_in_t from;       // whom to answer; without its data
    zcl_hdr_t h;
} o;

static uint32_t le32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint8_t client(const zb_dev_t *d)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (zb_ep_has(&d->ep[i], OTA, true)) {
            return d->ep[i].id;
        }
    }
    return 0;
}

static bool is_it(const zb_dev_t *d)
{
    return o.phase != P_NONE && !memcmp(o.ieee, d->ieee, 8);
}

static void end(phase_t phase, const char *why)
{
    if (o.image) {
        o.drop((void *)(uintptr_t)o.image);
    }
    o.image = NULL;
    o.wanted = false;
    o.phase = phase;
    o.why = why;
    o.since_ms = zn_now();
}

static void notify(const zb_dev_t *d)
{
    const uint8_t b[2] = {0, 100}; // whoever hears it, asks
    zcl_hdr_t h = {.cluster_specific = true, .from_server = true, .no_default_rsp = true, .cmd = NOTIFY};
    zn_put(Q_USER, d, o.ep, OTA, &h, b, sizeof(b));
    o.told_ms = zn_now();
}

bool zb_net_ota_can(const zb_dev_t *d)
{
    return !d->ble && d->ready && d->node != 0xFFFF && client(d);
}

bool zb_net_ota_busy(void)
{
    return o.phase >= P_OFFER && o.phase <= P_INSTALL;
}

const char *zb_net_ota_ask(zb_dev_t *d)
{
    if (!zb_net_ota_can(d)) {
        return "not_supported";
    }
    if (zb_net_state() != ZB_RADIO_ONLINE) {
        return "offline";
    }
    if (zb_net_ota_busy()) {
        return is_it(d) ? NULL : "busy";
    }
    memset(&o, 0, sizeof(o));
    memcpy(o.ieee, d->ieee, 8);
    o.ep = client(d);
    o.phase = P_ASK;
    o.since_ms = zn_now();
    notify(d);
    return NULL;
}

// NULL, or why it isn't for this device.
static const char *fits(const zb_dev_t *d, const uint8_t *p, uint32_t len)
{
    if (len < 56 || le32(p) != 0x0BEEF11E) {
        return "not_ota_file";
    }
    const uint32_t head = le16(p + 6), whole = le32(p + 52);
    const uint16_t fields = le16(p + 8);
    uint32_t at = 56 + (fields & 1 ? 1 : 0);
    if (whole > len || head > whole || head < at + (fields & 2 ? 8 : 0) + (fields & 4 ? 4 : 0)) {
        return "not_ota_file";
    }
    for (uint32_t e = head; e != whole;) { // its parts fill it exactly, or some of it is missing
        if (whole - e < 6 || le32(p + e + 2) > whole - e - 6) {
            return "not_ota_file";
        }
        e += 6 + le32(p + e + 2);
    }
    if (le16(p + 10) != o.manuf || le16(p + 12) != o.type) {
        return "other_device";
    }
    if (fields & 2) {
        if (memcmp(p + at, d->ieee, 8)) {
            return "other_device";
        }
        at += 8;
    }
    if ((fields & 4) && o.has_hw && (o.hw < le16(p + at) || o.hw > le16(p + at + 2))) {
        return "other_hardware";
    }
    return le32(p + 14) > o.version ? NULL : "not_newer_device";
}

const char *zb_net_ota_check(const zb_dev_t *d)
{
    return zb_net_ota_busy() ? "busy" : zb_net_state() != ZB_RADIO_ONLINE ? "offline"
           : !is_it(d) || o.phase == P_ASK || o.phase == P_SILENT || !o.type ? "ask_first" : NULL;
}

const char *zb_net_ota_begin(zb_dev_t *d, const uint8_t *image, uint32_t len, void (*drop)(void *image))
{
    const char *why = zb_net_ota_check(d);
    why = why ? why : fits(d, image, len);
    if (why) {
        drop((void *)(uintptr_t)image);
        return why;
    }
    o.image = image;
    o.drop = drop;
    o.len = le32(image + 52);
    o.to = le32(image + 14);
    o.at = 0;
    o.why = NULL;
    o.stop = o.wanted = false;
    o.phase = P_OFFER;
    o.since_ms = o.heard_ms = o.sent_ms = zn_now();
    notify(d);
    return NULL;
}

const char *zb_net_ota_stop(zb_dev_t *d)
{
    if (!is_it(d) || (o.phase != P_OFFER && o.phase != P_SEND)) {
        return "not_running";
    }
    // Its next question is answered with that. Until then it still has the
    // image, in case it asks for a block before it is told.
    o.stop = true;
    if (o.phase == P_OFFER) {
        end(P_FAILED, "stopped");
    }
    return NULL;
}

void zb_net_ota_drop(void)
{
    if (zb_net_ota_busy()) {
        end(P_FAILED, "bridge");
    }
}

cJSON *zb_net_ota_json(const zb_dev_t *d)
{
    cJSON *a = cJSON_CreateObject();
    const bool mine = is_it(d);
    cJSON_AddStringToObject(a, "state", PHASE[mine ? o.phase : P_NONE]);
    if (!mine) {
        cJSON_AddBoolToObject(a, "busy", zb_net_ota_busy());
        return a;
    }
    if (o.type) {
        cJSON_AddNumberToObject(a, "manuf", o.manuf);
        cJSON_AddNumberToObject(a, "type", o.type);
        cJSON_AddNumberToObject(a, "version", o.version);
        if (o.has_hw) {
            cJSON_AddNumberToObject(a, "hw", o.hw);
        }
    }
    if (o.to) {
        cJSON_AddNumberToObject(a, "to", o.to);
    }
    if (o.phase == P_SEND) {
        const uint32_t s = (zn_now() - o.since_ms) / 1000;
        cJSON_AddNumberToObject(a, "sent", o.at);
        cJSON_AddNumberToObject(a, "size", o.len);
        cJSON_AddBoolToObject(a, "stopping", o.stop);
        // By how fast it went; before that, by how fast it may.
        const uint32_t left = o.len - o.at;
        cJSON_AddNumberToObject(a, "left", s > 20 && o.at ? (double)left * s / o.at : (double)left * PACE / BLOCK_MAX / 1000);
    }
    if (o.why) {
        cJSON_AddStringToObject(a, "why", o.why);
    }
    return a;
}

static void say(const zb_aps_in_t *in, const zcl_hdr_t *to, uint8_t cmd, const zb_wr_t *w)
{
    zcl_hdr_t h = {.cluster_specific = true, .from_server = true, .no_default_rsp = true, .seq = to->seq, .cmd = cmd};
    zn_answer(in, &h, w);
}

static void send_block(void)
{
    uint8_t b[16 + BLOCK_MAX];
    zb_wr_t w = zb_wr(b, sizeof(b));
    o.wanted = false;
    o.sent_ms = zn_now();
    if (o.stop) {
        zb_w8(&w, ST_ABORT);
        say(&o.from, &o.h, BLOCK_RSP, &w);
        end(P_FAILED, "stopped");
        return;
    }
    if (o.offset >= o.len) {
        zb_w8(&w, ST_MALFORMED);
        say(&o.from, &o.h, BLOCK_RSP, &w);
        return;
    }
    uint32_t n = o.max < BLOCK_MAX ? o.max : BLOCK_MAX;
    n = n > o.len - o.offset ? o.len - o.offset : n;
    zb_w8(&w, ST_OK);
    zb_w16(&w, o.manuf);
    zb_w16(&w, o.type);
    zb_w32(&w, o.to);
    zb_w32(&w, o.offset);
    zb_w8(&w, (uint8_t)n);
    zb_wn(&w, o.image + o.offset, n);
    say(&o.from, &o.h, BLOCK_RSP, &w);
    o.at = o.offset + n;
}

static void queried(zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    const uint8_t fields = zb_u8(&r);
    const uint16_t manuf = zb_u16(&r), type = zb_u16(&r);
    const uint32_t version = zb_u32(&r);
    const uint16_t hw = fields & 1 ? zb_u16(&r) : 0;
    uint8_t b[16];
    zb_wr_t w = zb_wr(b, sizeof(b));
    if (r.bad) {
        return;
    }
    const bool mine = is_it(d), offer = mine && o.phase == P_OFFER && manuf == o.manuf && type == o.type &&
                                        version < o.to;
    if (offer) {
        zb_w8(&w, ST_OK);
        zb_w16(&w, manuf);
        zb_w16(&w, type);
        zb_w32(&w, o.to);
        zb_w32(&w, o.len);
        o.heard_ms = zn_now();
    } else {
        zb_w8(&w, ST_NO_IMAGE);
    }
    say(in, h, QUERY_RSP, &w);
    if (!mine) {
        return;
    }
    if (o.phase == P_ASK || o.phase == P_SILENT || o.phase == P_KNOWN) {
        o.phase = P_KNOWN;
        o.ep = in->src_ep;
        o.manuf = manuf;
        o.type = type;
        o.version = version;
        o.hw = hw;
        o.has_hw = fields & 1;
    } else if (o.phase == P_INSTALL || o.phase == P_SEND) {
        // It started anew: with the new one, or it gave up on the way.
        if (version == o.to) {
            o.version = version;
            end(P_DONE, NULL);
            zb_net_interview(d); // it may have learned something
        } else if (o.phase == P_SEND) {
            end(P_FAILED, "refused");
        }
    }
}

// True for whatever belongs to this cluster, so that it isn't told as values.
bool ot_told(zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    if (in->cluster != OTA || !h->cluster_specific || h->from_server || in->group || in->broadcast) {
        return false;
    }
    if (h->cmd == QUERY) {
        queried(d, in, h, r);
        return true;
    }
    uint8_t b[16];
    zb_wr_t w = zb_wr(b, sizeof(b));
    if (h->cmd == BLOCK) {
        const uint8_t fields = zb_u8(&r);
        const uint16_t manuf = zb_u16(&r), type = zb_u16(&r);
        const uint32_t version = zb_u32(&r), offset = zb_u32(&r);
        const uint8_t max = zb_u8(&r);
        (void)fields; // its address and how much time it wants may follow
        if (r.bad || !max || !is_it(d) || (o.phase != P_OFFER && o.phase != P_SEND) || manuf != o.manuf ||
            type != o.type || version != o.to) {
            zb_w8(&w, ST_ABORT);
            say(in, h, BLOCK_RSP, &w);
            return true;
        }
        if (o.phase == P_OFFER) {
            o.phase = P_SEND;
            o.since_ms = zn_now();
        }
        o.heard_ms = zn_now();
        o.offset = offset;
        o.max = max;
        o.from = *in;
        o.from.data = NULL;
        o.from.len = 0;
        o.h = *h;
        o.wanted = true;
        return true;
    }
    if (h->cmd == END) {
        const uint8_t status = zb_u8(&r);
        const uint16_t manuf = zb_u16(&r), type = zb_u16(&r);
        const uint32_t version = zb_u32(&r);
        // Told again, if it didn't hear the answer.
        const bool mine = is_it(d) && (o.phase == P_SEND || o.phase == P_INSTALL) && manuf == o.manuf && type == o.type && version == o.to;
        if (status || r.bad || !mine || o.stop) {
            zb_w8(&w, h->cmd);
            zb_w8(&w, status ? ST_OK : ST_ABORT);
            zcl_hdr_t a = {.from_server = true, .no_default_rsp = true, .seq = h->seq, .cmd = ZCL_DEFAULT_RSP};
            zn_answer(in, &a, &w);
            if (mine) {
                end(P_FAILED, o.stop ? "stopped" : "refused");
            }
            return true;
        }
        zb_w16(&w, manuf);
        zb_w16(&w, type);
        zb_w32(&w, version);
        zb_w32(&w, 0); // counted from now, for one that has no clock
        zb_w32(&w, 1);
        say(in, h, END_RSP, &w);
        if (o.phase == P_SEND) {
            end(P_INSTALL, NULL);
            o.told_ms = zn_now();
        }
        return true;
    }
    zb_w8(&w, h->cmd); // whole pages aren't sent: it goes on block by block
    zb_w8(&w, ST_NO_COMMAND);
    zcl_hdr_t a = {.from_server = true, .no_default_rsp = true, .seq = h->seq, .cmd = ZCL_DEFAULT_RSP};
    zn_answer(in, &a, &w);
    return true;
}

void ot_tick(void)
{
    if (o.phase == P_NONE || o.phase == P_DONE || o.phase == P_FAILED || o.phase == P_KNOWN || o.phase == P_SILENT) {
        return;
    }
    const uint32_t t = zn_now();
    const zb_dev_t *d = zb_net_by_ieee(o.ieee);
    if (!d) {
        end(P_NONE, NULL);
        return;
    }
    if (zb_net_state() != ZB_RADIO_ONLINE) {
        return; // it waits as well
    }
    const bool long_one = o.manuf == 0x1286 && o.type == 8199; // SONOFF's: thinks for long before it says that it is done
    switch (o.phase) {
    case P_ASK:
        if (zn_after(t, o.since_ms + ASK_MS)) {
            o.phase = P_SILENT;
        } else if (zn_after(t, o.told_ms + NOTIFY_MS)) {
            notify(d);
        }
        break;
    case P_OFFER:
        if (zn_after(t, o.heard_ms + OFFER_MS)) {
            end(P_FAILED, "silent");
        } else if (o.heard_ms == o.since_ms && zn_after(t, o.told_ms + NOTIFY_MS)) {
            notify(d);
        }
        break;
    case P_SEND:
        if (o.wanted && zn_after(t, o.sent_ms + PACE)) {
            send_block();
        } else if (zn_after(t, o.heard_ms + (long_one ? QUIET_LONG_MS : QUIET_MS))) {
            end(P_FAILED, o.stop ? "stopped" : "silent");
        }
        break;
    default:
        if (zn_after(t, o.since_ms + INSTALL_MS)) {
            end(P_FAILED, "unsure");
        } else if (zn_after(t, o.told_ms + INSTALL_ASK_MS)) {
            notify(d);
        }
        break;
    }
}

#endif
