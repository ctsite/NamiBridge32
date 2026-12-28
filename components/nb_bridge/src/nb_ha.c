// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tells Home Assistant of the devices (zb_ha.h has the messages): what there
// is, how it is and whether it can be reached. The MQTT server keeps all of it.
//
// Nothing hooks into what changes a device. Each has a number that goes up with
// every change (rev), and what is to be told is made anew then and compared with
// what was told, as a hash. After each new connection everything is told once
// more, since the server may be another one or have forgotten it. That may be a
// quarter of a megabyte, so it goes out only while nothing else waits, a piece at
// a time: a key pressed meanwhile is never behind it.

#include "nb_bridge_i.h"

#ifdef USE_HA_DISCOVERY

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "nb_mqtt.h"
#include "nb_net.h"
#include "zb_ha.h"

#define PER_TURN 4              // messages in one turn of the bridge's task
#define LITTLE_BYTES 4096       // what any other message takes while it is made
#define PART_BYTES 1800         // and a config for each thing in it on top
#define TRY_AGAIN_MS 1000
#define NO_ROOM_MS 10000        // the others go first meanwhile
#define FACTS_MS 5000           // how often the bridge's own name is looked at
#define GONE_MAX 200            // topics to be taken away that wait for the server

static struct {
    uint32_t session;           // of nb_mqtt_session()
    uint16_t round;             // goes up with it
    char topic[40];             // the bridge's, in this session
    bool on;                    // something was announced, or is to be taken away
    int8_t wanted;              // the switch as it was seen last; -1: not yet
    bool leaves, short_told;    // all settings are being erased; lack of room was logged
    int8_t online;              // Zigbee, as told; -1: not yet
    uint32_t facts, facts_ms;   // of the bridge itself
    bool failed;
    uint32_t failed_ms;
    cJSON *gone;                // whole topics, as an array of texts
} s = {.online = -1, .wanted = -1};

static uint32_t hash(const char *t)
{
    uint32_t h = 2166136261u;
    while (*t) {
        h = (h ^ (uint8_t)*t++) * 16777619u;
    }
    return h ? h : 1;           // 0 is "nothing told"
}

// After a failure, for lack of memory most likely, it is quiet for a second.
static bool said(bool ok)
{
    if (!ok) {
        s.failed = true;
        s.failed_ms = bridge_ms();
    }
    return ok;
}

static bool may(void)
{
    if (s.failed && bridge_ms() - s.failed_ms < TRY_AGAIN_MS) {
        return false;
    }
    s.failed = false;
    return nb_mqtt_room(LITTLE_BYTES);
}

static bool tell(const zb_dev_t *d, const char *leaf, const char *text)
{
    char topic[ZB_HA_TOPIC];
    zb_ha_topic(topic, nb_net_bridge_id(), d, leaf);
    return said(nb_mqtt_publish_raw(topic, text, true));
}

static bool tell_config(const zb_dev_t *d)
{
    char url[80] = "http://", *host = url + 7, name[72];
    nb_net_hostname(host, sizeof(url) - 7);
    snprintf(name, sizeof(name), "%.*s", (int)strcspn(host, "."), host);
    const zb_ha_bridge_t b = {.id = nb_net_bridge_id(), .topic = s.topic, .version = esp_app_get_description()->version, .url = url,
                              .name = name, .model = CONFIG_NB_BOARD_MODEL};
    if (!nb_mqtt_room(LITTLE_BYTES + (size_t)zb_ha_parts(d) * PART_BYTES)) {
        if (!s.short_told) {
            s.short_told = true;
            ESP_LOGW("ha", "No memory to announce %s to Home Assistant for now", d && d->name ? d->name : d ? "a device" : "the bridge");
        }
        return false;
    }
    cJSON *o = zb_ha_config(d, &b);
    char *text = o ? cJSON_PrintUnformatted(o) : NULL;
    cJSON_Delete(o);
    const bool ok = text ? tell(d, "config", text) : said(false);
    cJSON_free(text);
    return ok;
}

// ---- What goes ---------------------------------------------------------------------

static void gone(const zb_dev_t *d, const char *leaf)
{
    char topic[ZB_HA_TOPIC];
    zb_ha_topic(topic, nb_net_bridge_id(), d, leaf);
    cJSON *t = cJSON_CreateString(topic);
    s.gone = s.gone || !t ? s.gone : cJSON_CreateArray();
    if (t && (cJSON_GetArraySize(s.gone) >= GONE_MAX || !cJSON_AddItemToArray(s.gone, t))) {
        cJSON_Delete(t);
    }
}

// Its config first: with that Home Assistant forgets the device, and the rest is
// only what the server has.
static void take_away(const zb_dev_t *d)
{
    char leaf[8];
    gone(d, "config");
    gone(d, "availability");
    for (int i = 0; d && i < d->n_ep; i++) {
        snprintf(leaf, sizeof(leaf), "%u", d->ep[i].id);
        gone(d, leaf);
    }
    // And what it had before it was asked anew what it is.
    for (int i = 0; d && i < ZB_EP_MAX; i++) {
        if (d->ha.ep[i] && !zb_dev_ep((zb_dev_t *)d, d->ha.ep[i])) {
            snprintf(leaf, sizeof(leaf), "%u", d->ha.ep[i]);
            gone(d, leaf);
        }
    }
}

void ha_gone(const zb_dev_t *d)
{
    // Also what was announced before the bridge started, and while the server is away.
    // Nor does it have to be ready: a broken one that was asked anew never is.
    if (s.on || (nb_mqtt_ha() && nb_mqtt_state() != NB_MQTT_OFF)) {
        take_away(d);
    }
}

static void clear_gone(void)
{
    if (s.gone->child && said(nb_mqtt_publish_raw(s.gone->child->valuestring, "", true))) {
        cJSON_DeleteItemFromArray(s.gone, 0);
    }
    if (!s.gone->child) {
        cJSON_Delete(s.gone);
        s.gone = NULL;
    }
}

// ---- What is ------------------------------------------------------------------------

// Asleep isn't away, and neither is a lamp that its wall switch has cut off:
// it can be switched on.
static bool there(const zb_dev_t *d)
{
    return !d->failed || d->sleepy || circuits_dark(d);
}

// One message about d, or about none of them. False: nothing left to say.
static bool one_of(zb_dev_t *d)
{
    zb_ha_told_t *h = &d->ha;
    char leaf[8];
    if (h->round != s.round) {
        *h = (zb_ha_told_t){.round = s.round, .rev = d->rev - 1, .there = -1};
    }
    if (!d->ready) {
        h->rev = d->rev;        // it is still being asked what it is
        return false;
    }
    const uint32_t shape = zb_ha_shape(d);
    if (!shape && h->shape) {
        take_away(d);           // nothing of it is left
        *h = (zb_ha_told_t){.round = s.round, .rev = d->rev, .there = -1};
        return true;
    }
    if (shape != h->shape) {
        if (tell_config(d)) {
            h->shape = shape;
        } else if (!s.failed) {
            h->waits = true;
            h->tried_ms = bridge_ms();
        }
        return true;
    }
    if (shape && h->there != there(d)) {
        const bool is = there(d);
        if (tell(d, "availability", is ? "online" : "offline")) {
            h->there = is;
        }
        return true;
    }
    for (int i = 0; i < ZB_EP_MAX; i++) {
        const zb_ep_t *e = i < d->n_ep ? &d->ep[i] : NULL;
        if (h->ep[i] && (!e || e->id != h->ep[i])) {
            // Another endpoint may have the number by now, further on.
            snprintf(leaf, sizeof(leaf), "%u", h->ep[i]);
            if (zb_dev_ep(d, h->ep[i]) || tell(d, leaf, "")) {
                h->ep[i] = 0;
                h->state[i] = 0;
            }
            return true;
        }
        cJSON *o = e && shape ? zb_ha_state(d, e, circuits_dark(d)) : NULL;
        char *text = o ? cJSON_PrintUnformatted(o) : NULL;
        cJSON_Delete(o);
        const uint32_t is = text ? hash(text) : 0;
        const bool news = text && is != h->state[i];
        if (news) {
            snprintf(leaf, sizeof(leaf), "%u", e->id);
            if (tell(d, leaf, text)) {
                h->state[i] = is;
                h->ep[i] = e->id;
            }
        }
        cJSON_free(text);
        if (news) {
            return true;
        }
    }
    h->rev = d->rev;
    return false;
}

static bool bridge_itself(void)
{
    const int8_t online = !bridge_resting() && zb_net_state() == ZB_RADIO_ONLINE;
    if (!s.facts || bridge_ms() - s.facts_ms >= FACTS_MS) {
        char name[72];
        nb_net_hostname(name, sizeof(name));
        const uint32_t facts = hash(name);
        if (facts != s.facts) {
            if (tell_config(NULL)) {
                s.facts = facts;
                return true;
            }
            if (s.failed) {
                return true;
            }
        }
        s.facts_ms = bridge_ms();
    }
    if (online != s.online) {
        s.online = tell(NULL, "availability", online ? "online" : "offline") ? online : s.online;
        return true;
    }
    return false;
}

static bool due(zb_dev_t *d)
{
    d->ha.waits = d->ha.waits && bridge_ms() - d->ha.tried_ms < NO_ROOM_MS;
    return !d->ha.waits && (d->ha.round != s.round || d->ha.rev != d->rev);
}

// The next message about any device. False: nothing left to say.
static bool devices(void)
{
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (due(d) && one_of(d)) {
            return true;
        }
    }
    for (int i = 0; i < sensors_count(); i++) {
        if (due(sensors_at(i)) && one_of(sensors_at(i))) {
            return true;
        }
    }
    return false;
}

// Once each, whether it was told in this session or in one before.
static bool withdrawn(zb_dev_t *d)
{
    if (d->ha.round == s.round) {
        return false;
    }
    take_away(d);
    d->ha = (zb_ha_told_t){.round = s.round, .rev = d->rev - 1, .there = -1};
    return true;
}

// Somebody has switched it off: all of it goes, one device after the other.
static void withdraw(void)
{
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (withdrawn(d)) {
            return;
        }
    }
    for (int i = 0; i < sensors_count(); i++) {
        if (withdrawn(sensors_at(i))) {
            return;
        }
    }
    take_away(NULL);
    s.on = false;
}

// Everything is to be told again, or to be taken away.
static void anew(void)
{
    s.round = s.round == UINT16_MAX ? 1 : (uint16_t)(s.round + 1);
    s.facts = 0;
    s.online = -1;
    s.short_told = false;
}

void ha_leave(void)
{
    s.leaves = true;
}

void ha_tick(void)
{
    const uint32_t session = nb_mqtt_session();
    const bool on = nb_mqtt_ha() && !s.leaves;
    if (s.wanted != on) {
        // Also what was told before this start is taken away.
        s.on |= s.wanted == true;
        s.wanted = on;
        anew();
    }
    if (!session || (!on && !s.on && !s.gone)) {
        return;
    }
    if (session != s.session) {
        s.session = session;
        nb_mqtt_topic(s.topic, sizeof(s.topic));
        anew();
    }
    for (int n = 0; n < PER_TURN && may(); n++) {
        if (s.gone) {
            clear_gone();
        } else if (!on) {
            if (s.on) {
                withdraw();
            }
        } else if (bridge_itself()) {
            s.on = true;
        } else if (!devices()) {
            return;
        }
    }
}

// Not kept, or an old press would do something after a restart. Home Assistant
// knows the device from before when it wasn't told of it in this session yet.
void ha_press(const zb_dev_t *d, uint8_t ep, const char *press, double amount)
{
    if (!nb_mqtt_ha() || s.leaves || !nb_mqtt_session()) {
        return;
    }
    cJSON *o = zb_ha_event(d, ep, press, amount);
    char *text = o ? cJSON_PrintUnformatted(o) : NULL;
    cJSON_Delete(o);
    if (text) {
        char leaf[16], topic[ZB_HA_TOPIC];
        snprintf(leaf, sizeof(leaf), "%u/event", ep);
        zb_ha_topic(topic, nb_net_bridge_id(), d, leaf);
        nb_mqtt_publish_raw(topic, text, false);
    }
    cJSON_free(text);
}

bool ha_command(const char *command, const char *payload, const char **why)
{
    uint8_t ieee[8], ep;
    if (!zb_ha_target(command, ieee, &ep)) {
        return false;
    }
    zb_dev_t *d = zb_net_by_ieee(ieee);
    d = d ? d : sensors_by_ieee(ieee);
    *why = d ? zb_ha_command(d, ep, payload) : bridge_resting() ? bridge_resting() : "no_device";
    return true;
}

#else

void ha_tick(void) {}

void ha_leave(void) {}

void ha_gone(const zb_dev_t *d)
{
    (void)d;
}

void ha_press(const zb_dev_t *d, uint8_t ep, const char *press, double amount)
{
    (void)d, (void)ep, (void)press, (void)amount;
}

bool ha_command(const char *command, const char *payload, const char **why)
{
    (void)command, (void)payload, (void)why;
    return false;
}

#endif
