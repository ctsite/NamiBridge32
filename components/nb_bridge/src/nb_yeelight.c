// SPDX-License-Identifier: GPL-3.0-or-later
//
// Yeelight lamps on the home's network, Xiaomi's desk lamp among them. A lamp
// is a device with the clusters of a Zigbee lamp, kept among the sensors, so
// names, triggers, links, MQTT and the page treat it as one.
//
// No connection stays open. One is made when there is something to say, one
// lamp at a time, and it ends soon after the lamp's answer: a slider says the
// next thing within a moment, and right after a connection has ended a lamp may
// miss a new one. Without an answer it is said again on a new one, for as long
// as somebody would wait for a lamp; so what is said is how the lamp is to be,
// never "the other way". What was asked for in the meantime takes the place of
// what waits.
//
// How a lamp is, also after somebody turned its own knob, comes from the
// answer to a search sent to it alone: one packet each way. That is often while
// a page looks, seldom otherwise.
//
// The decisions are made in the bridge's tick with the lock held, the network is
// used after it without: both in the bridge's task, which never waits here.

#include "nb_bridge_i.h"
#ifdef USE_YEELIGHT

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "esp_log.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "yeelight.h"

#define LAMPS_MAX 8
#define GAP_MS 500          // a lamp takes 144 commands a minute at most
#define KEEP_MS 2000        // the connection, after an answer
#define KEEP_SAID 50        // and it takes 60 a minute on one
#define FIRST_MS 1000       // for the first try to be answered: after a rest, lamps like to miss one
#define ANSWER_MS 2500      // for the others
#define GIVE_UP_MS 15000    // as long as an answer belongs to the command (OWED_MS in nb_rules.c)
#define LOOKED_MS 5000      // a page is open for so long after it asked
#define SOON_MS 3000        // between two questions while one is
#define SELDOM_MS 30000
#define UNHEARD_MAX 4       // questions without an answer: it isn't there
#define SEARCH_MS 4000
#define SHOT_MS 900
#define FOUND_MAX 8
#define STEP 25             // a tenth, as Tasmota's DimmerUp
#define ADDRESS 16

static const char *TAG = "yeelight";

typedef struct {
    zb_dev_t *d;
    yl_want_t want;         // until it says yes
    bool flip;              // the other way, once it has said which that is
    bool waits;             // begun_ms counts
    bool tell;              // how it is, once it has answered
    bool owed;              // it did something that nobody was told yet
    uint8_t tries, unheard;
    uint32_t begun_ms, tried_ms, asked_ms;
} one_t;

typedef struct {
    yl_lamp_t is;
    char host[ADDRESS];
} found_t;

static struct {
    one_t lamp[LAMPS_MAX];
    int n;
    uint32_t looked_ms;
    bool looked;
    // A search for the page.
    bool search;
    uint8_t shots;
    uint32_t search_ms;
    char only[ADDRESS];     // asked alone, or empty
    found_t found[FOUND_MAX];
    int n_found;
} s;

// The one connection, and the questions that need none. Of the bridge's task
// alone, but for `with`.
static struct {
    const zb_dev_t *with;   // NULL: removed meanwhile
    enum { IDLE, CONNECT, CONNECTING, READY, ASKING, ASKED, TELL, TELLING, YES, NO, REFUSED } step;
    char host[ADDRESS];
    bool kept, again;       // open though there is nothing to say; and used once more
    uint8_t said;           // on this connection
    uint32_t kept_ms;
    bool flip, is_on;
    yl_want_t told;
    uint8_t lines;
    int fd;
    uint32_t step_ms, wait_ms;
    char in[320];
    size_t n_in;

    int udp;                // 0: closed
    char ask[ADDRESS];      // to be asked next, or empty
    bool heard;
    found_t from;
} c;

// lwIP also takes 10.0.7 for 10.0.0.7; here an address is written in full.
static bool address(struct in_addr *a, const char *host)
{
    char t[ADDRESS];
    return inet_pton(AF_INET, host, a) == 1 && !strcmp(inet_ntoa_r(*a, t, sizeof(t)), host);
}

static uint32_t since(uint32_t ms)
{
    return bridge_ms() - ms;
}

static one_t *lamp_of(const zb_dev_t *d)
{
    for (int i = 0; d && i < s.n; i++) {
        if (s.lamp[i].d == d) {
            return &s.lamp[i];
        }
    }
    return NULL;
}

static int now(zb_dev_t *d, const char *name, int none)
{
    const cJSON *v = zb_dev_value(d, 1, name);
    return cJSON_IsNumber(v) ? v->valueint : none;
}

// Two zeroes and a two, which no Bluetooth address has, and its id.
static void ieee_of(uint8_t ieee[8], const char *id)
{
    char t[17] = "0002";
    strlcat(t, id, sizeof(t));
    zb_ieee_parse(ieee, t);
}

bool yeelights_add(zb_dev_t *d)
{
    struct in_addr a;
    if (s.n == LAMPS_MAX || !address(&a, d->lan)) {
        return false;
    }
    // Asked soon, but not in the first moments, before there is a network.
    s.lamp[s.n++] = (one_t){.d = d, .want.on = -1, .asked_ms = bridge_ms() - SELDOM_MS + 2 * SOON_MS};
    return true;
}

void yeelights_remove(const zb_dev_t *d)
{
    one_t *l = lamp_of(d);
    if (l) {
        *l = s.lamp[--s.n];
        c.with = c.with == d ? NULL : c.with;
    }
}

void yeelights_ask(const zb_dev_t *d)
{
    one_t *l = lamp_of(d);
    if (l) {
        l->tell = true;
        l->asked_ms = bridge_ms() - SELDOM_MS;
    }
}

void yeelights_looked(void)
{
    s.looked = true;
    s.looked_ms = bridge_ms();
}

// ---- What it is asked for ---------------------------------------------------------------

static bool is_on(const one_t *l)
{
    return l->want.on >= 0 ? l->want.on : now(l->d, "Power", 0) == 1;
}

static bool wanted(const one_t *l)
{
    return l->flip || l->want.on >= 0 || (is_on(l) && (l->want.bright || l->want.kelvin));
}

// What a Zigbee lamp does with it: brightness turns it on, warmth and steps
// don't.
const char *yeelights_command(zb_dev_t *d, const char *cmd, const uint32_t v[3], int n)
{
    one_t *l = lamp_of(d);
    if (!l) {
        return "receive_only";
    }
    const int x = n > 0 ? (int)(v[0] & 0xFFFF) : 0;
    int dim = l->want.bright ? yl_dimmer(l->want.bright) : now(d, "Dimmer", 254), step = 0;
    if (!strcasecmp(cmd, "Power")) {
        if (x > 2) {
            return "value";
        }
        if (x < 2) {
            l->want.on = (int8_t)x;
            l->flip = false;
        } else if (l->want.on >= 0) {
            l->want.on = !l->want.on;
        } else {
            l->flip = !l->flip;
        }
    } else if (!strcasecmp(cmd, "Dimmer")) {
        if (!x || !is_on(l)) {
            l->want.on = x > 0;
        }
        l->flip = false;
        dim = x ? x : dim;
        l->want.bright = x ? yl_percent(dim) : 0;
    } else if (!strcasecmp(cmd, "CT")) {
        l->want.kelvin = yl_kelvin(x);
        if (!is_on(l)) { // it goes along when the lamp is switched on
            cJSON *o = cJSON_CreateObject();
            cJSON_AddNumberToObject(o, "CT", yl_mired(l->want.kelvin));
            zb_dev_keep(d, 1, o);
            cJSON_Delete(o);
            bridge_touch(d);
        }
    } else if (!strcasecmp(cmd, "DimmerUp")) {
        l->want.on = is_on(l) ? l->want.on : 1;
        step = STEP;
    } else if (!strcasecmp(cmd, "DimmerDown")) {
        step = -STEP;
    } else if (!strcasecmp(cmd, "DimmerStep")) {
        step = x ? -STEP : STEP;
    } else if (!strcasecmp(cmd, "DimmerStepUp")) {
        step = x;
    } else if (!strcasecmp(cmd, "DimmerStepDown")) {
        step = -x;
    } else {
        return "unknown_command";
    }
    if (step && is_on(l)) {
        l->want.bright = yl_percent(dim + step < 1 ? 1 : dim + step);
    }
    l->begun_ms = bridge_ms();
    l->waits = wanted(l);
    l->tries = 0;
    return NULL;
}

void yeelights_host(const char *host, const char *what, int bright, bool *taken)
{
    *taken = false;
    for (int i = 0; i < s.n; i++) {
        if (!strcmp(s.lamp[i].d->lan, host)) {
            const bool on = !strcmp(what, "on");
            const uint32_t v[3] = {on && bright ? (uint32_t)yl_dimmer(bright) : on ? 1 : strcmp(what, "off") ? 2 : 0};
            yeelights_command(s.lamp[i].d, on && bright ? "Dimmer" : "Power", v, 1);
            *taken = true;
        }
    }
}

// ---- What it is ---------------------------------------------------------------------------

// What is wanted may wait for the lamp to be on: said once it is known to be.
static void go_on(one_t *l)
{
    if (!l->waits && wanted(l)) {
        l->waits = true;
        l->tries = 0;
        l->begun_ms = bridge_ms();
    }
}

static void answered(one_t *l)
{
    zb_dev_t *d = l->d;
    const int64_t t = bridge_utc();
    const bool tell = d->failed || !d->heard || t / 60 != d->seen / 60;
    l->unheard = 0;
    d->failed = false;
    d->heard = true;
    d->heard_ms = bridge_ms();
    d->seen = t ? t : d->seen;
    if (tell) {
        bridge_shown(d);
    }
}

static void silent(one_t *l)
{
    if (!l->d->failed) {
        ESP_LOGW(TAG, "%s doesn't answer at %s", l->d->name, l->d->lan);
        l->d->failed = true;
        bridge_shown(l->d);
    }
}

// Nothing goes out when it is as it was, unless it was told to be so.
// With something newer on its way that is told instead: a slider in an app
// would jump back.
static void set(one_t *l, int on, int bright, int kelvin, bool always)
{
    static const char *const NAME[] = {"Power", "Dimmer", "CT"};
    const int v[] = {on, bright > 0 ? yl_dimmer(bright) : -1, kelvin > 0 ? yl_mired(kelvin) : -1};
    cJSON *o = cJSON_CreateObject();
    bool other = always;
    for (int i = 0; i < 3; i++) {
        if (v[i] >= 0) {
            other |= now(l->d, NAME[i], -1) != v[i];
            cJSON_AddNumberToObject(o, NAME[i], v[i]);
        }
    }
    if (other) {
        zb_dev_keep(l->d, 1, o);
    }
    if (always && wanted(l)) {
        l->tell = l->owed = true;
        cJSON_Delete(o);
        return;
    }
    if (other || l->owed) {
        l->owed = false;
        bridge_values(l->d, 1, l->d->ep[0].values, false);
    }
    if (other || l->tell) {
        l->tell = false;
        sensors_message(l->d, 1, l->d->ep[0].values);
    }
    cJSON_Delete(o);
}

static void heard(void)
{
    uint8_t ieee[8];
    ieee_of(ieee, c.from.is.id);
    const yl_lamp_t *is = &c.from.is;
    one_t *l = lamp_of(sensors_by_ieee(ieee));
    if (l) {
        zb_dev_t *d = l->d;
        if (strcmp(d->lan, c.from.host)) {
            ESP_LOGI(TAG, "%s has a new address, %s", d->name, c.from.host);
            char *host = strdup(c.from.host);
            if (host) {
                free(d->lan);
                d->lan = host;
                bridge_touch(d);
            }
        }
        answered(l);
        // While it is told something, what it was doesn't count.
        if (!wanted(l) && c.with != d) {
            set(l, is->on, zb_ep_has(&d->ep[0], 0x0008, false) ? is->bright : 0,
                zb_ep_has(&d->ep[0], 0x0300, false) && !l->want.kelvin ? is->kelvin : 0, false);
            go_on(l);
        }
    }
    if (s.search && (!s.only[0] || !strcmp(s.only, c.from.host))) {
        int i = 0;
        while (i < s.n_found && strcmp(s.found[i].is.id, is->id)) {
            i++;
        }
        if (i < FOUND_MAX) {
            s.found[i] = c.from;
            s.n_found = i == s.n_found ? i + 1 : s.n_found;
        }
    }
}

// ---- The tick, with the lock held -----------------------------------------------------------

static void result(void)
{
    one_t *l = lamp_of(c.with);
    if (c.step == ASKED && l) {
        if (l->flip) {
            l->want.on = !c.is_on;
            l->flip = false;
        }
        if (!wanted(l)) { // the other way, and the other way again: as it was
            c.step = IDLE;
            c.with = NULL;
            l->waits = false;
            answered(l);
            set(l, c.is_on, 0, 0, false);
            go_on(l);
            return;
        }
        c.told = l->want;
        c.step = TELL;
        return;
    }
    if (c.step < YES && l) {
        return; // under way
    }
    const int step = c.step;
    c.step = IDLE; // and yeelights_poll() closes it, now or soon
    c.with = NULL;
    c.kept = l && step == YES && c.said < KEEP_SAID;
    c.kept_ms = bridge_ms();
    if (!l || step < YES) {
        return;
    }
    l->tried_ms = bridge_ms();
    if (step == YES) {
        l->want.on = l->want.on == c.told.on ? -1 : l->want.on;
        if (c.told.on) { // one that goes off takes nothing else: the rest goes along once it is on
            l->want.bright = l->want.bright == c.told.bright ? 0 : l->want.bright;
            l->want.kelvin = l->want.kelvin == c.told.kelvin ? 0 : l->want.kelvin;
        }
        l->waits = false;
        if (l->tries) {
            ESP_LOGI(TAG, "%s did it at try %d", l->d->name, l->tries + 1);
        }
        answered(l);
        set(l, c.told.on >= 0 ? c.told.on : 1, c.told.on ? c.told.bright : 0, c.told.on ? c.told.kelvin : 0, true);
        go_on(l); // with what was asked for meanwhile
        return;
    }
    if (step == REFUSED && c.told.on < 0 && l->want.on < 0) {
        // Somebody switched it off at its knob, and then it takes nothing else.
        set(l, 0, 0, 0, false);
        l->want.on = l->want.bright ? 1 : -1;
    }
    // A connection from before that has ended meanwhile says nothing of the lamp.
    l->tries += !c.again && l->tries < UINT8_MAX;
    if (!wanted(l)) {
        l->waits = false;
    } else if (since(l->begun_ms) >= GIVE_UP_MS) {
        l->want = (yl_want_t){.on = -1};
        l->flip = l->waits = false;
        if (l->owed) { // what it did before that
            l->owed = false;
            bridge_values(l->d, 1, l->d->ep[0].values, false);
        }
        silent(l);
        bridge_shown(l->d);
    }
}

// The next to be told something: those that answer go first.
static void next(void)
{
    static const uint16_t PAUSE[] = {GAP_MS, 200, 500, 1000, 2000};
    one_t *best = NULL;
    for (int i = 0; i < s.n; i++) {
        one_t *l = &s.lamp[i];
        const int k = l->tries < 5 ? l->tries : 4;
        if (l->waits && wanted(l) && since(l->tried_ms) >= PAUSE[k] && (!best || l->tries < best->tries)) {
            best = l;
        }
    }
    if (best && c.fd && strcmp(c.host, best->d->lan)) {
        c.kept = false; // another one's: closed first, and then it has its turn
    } else if (best) {
        c.with = best->d;
        c.flip = best->flip;
        c.told = best->want;
        c.wait_ms = best->tries ? ANSWER_MS : FIRST_MS;
        strlcpy(c.host, best->d->lan, sizeof(c.host));
        c.again = c.fd;
        c.kept = false;
        c.step = c.fd ? READY : CONNECT;
    }
}

static void questions(void)
{
    if (c.ask[0]) {
        return;
    }
    if (s.search && since(s.search_ms) >= s.shots * SHOT_MS) {
        if (since(s.search_ms) >= SEARCH_MS) {
            s.search = false;
        } else {
            s.shots++;
            strlcpy(c.ask, s.only[0] ? s.only : YL_SEARCH_GROUP, sizeof(c.ask));
            return;
        }
    }
    s.looked = s.looked && since(s.looked_ms) < LOOKED_MS;
    for (int i = 0; i < s.n; i++) {
        one_t *l = &s.lamp[i];
        if (since(l->asked_ms) >= (s.looked || (l->tell && l->unheard <= UNHEARD_MAX) ? SOON_MS : SELDOM_MS)) {
            l->asked_ms = bridge_ms();
            // One that is gone may have another address by now.
            strlcpy(c.ask, l->unheard > UNHEARD_MAX && l->unheard % 2 ? YL_SEARCH_GROUP : l->d->lan, sizeof(c.ask));
            if (l->unheard == UNHEARD_MAX) {
                silent(l);
            }
            l->unheard = l->unheard > UNHEARD_MAX ? UNHEARD_MAX + 1 + l->unheard % 2 : l->unheard + 1;
            return;
        }
    }
}

void yeelights_tick(void)
{
    if (c.heard) {
        heard();
        c.heard = false;
    }
    if (c.step != IDLE) {
        result();
    }
    if (c.step == IDLE && (!c.fd || c.kept)) {
        next();
    }
    questions();
}

// ---- The network, without the lock ------------------------------------------------------------

static void step(int to)
{
    c.step = to;
    c.step_ms = bridge_ms();
    c.n_in = 0;
    c.in[0] = 0;
}

static bool at(struct sockaddr_in *a, const char *host, uint16_t port)
{
    memset(a, 0, sizeof(*a));
    a->sin_family = AF_INET;
    a->sin_port = htons(port);
    return address(&a->sin_addr, host);
}

static int open_one(int type)
{
    const int fd = socket(AF_INET, type, 0);
    if (fd >= 0) {
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    }
    return fd;
}

static void say(const char *text, int then)
{
    step(send(c.fd, text, strlen(text), 0) == (int)strlen(text) ? then : NO);
}

static void tell(void)
{
    char lines[YL_LINES];
    c.lines = (uint8_t)yl_tell(lines, &c.told);
    c.said += c.lines;
    if (c.lines) {
        say(lines, TELLING);
    } else {
        step(YES);
    }
}

// 1: there, 0: not yet, -1: it won't be.
static int connected(void)
{
    fd_set w;
    FD_ZERO(&w);
    FD_SET(c.fd, &w);
    struct timeval at_once = {0};
    int e = 0;
    socklen_t len = sizeof(e);
    if (select(c.fd + 1, NULL, &w, NULL, &at_once) != 1) {
        return 0;
    }
    return getsockopt(c.fd, SOL_SOCKET, SO_ERROR, &e, &len) == 0 && !e ? 1 : -1;
}

static void listen_to(void)
{
    const int n = recv(c.fd, c.in + c.n_in, sizeof(c.in) - 1 - c.n_in, 0);
    if (n <= 0) {
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
            step(NO);
        }
        return;
    }
    c.n_in += (size_t)n;
    c.in[c.n_in] = 0;
    if (c.step == ASKING) {
        const int is = yl_answer(c.in, 1, &c.is_on);
        if (is) {
            step(is > 0 ? ASKED : REFUSED);
        }
        return;
    }
    int yes = 0;
    for (int id = 1; id <= c.lines; id++) {
        const int is = yl_answer(c.in, id, NULL);
        if (is < 0) {
            step(REFUSED);
            return;
        }
        yes += is;
    }
    if (yes == c.lines) {
        step(YES);
    } else if (c.n_in == sizeof(c.in) - 1) {
        step(NO);
    }
}

static void begin(void)
{
    c.said += c.flip;
    c.flip ? say(YL_ASK, ASKING) : tell();
}

// Whether the lamp has ended the connection. What it said unasked meanwhile,
// each of its changes, is thrown away.
static bool ended(void)
{
    int n;
    while ((n = recv(c.fd, c.in, sizeof(c.in), 0)) > 0) {
    }
    return n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK);
}

static void hang_up(void)
{
    if (c.fd) {
        close(c.fd);
        c.fd = 0;
    }
    c.kept = false;
}

static void talk(void)
{
    struct sockaddr_in a;
    if (c.step == IDLE) {
        if (!c.kept || since(c.kept_ms) >= KEEP_MS || ended()) {
            hang_up();
        }
        return;
    }
    if (c.step == READY) {
        if (!ended()) {
            begin();
            return;
        }
        hang_up();
        c.again = false;
        c.step = CONNECT;
    }
    if (c.step == CONNECT) {
        c.said = 0;
        const int fd = open_one(SOCK_STREAM);
        c.fd = fd > 0 ? fd : 0;
        const bool goes = fd > 0 && at(&a, c.host, YL_PORT) &&
                          (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0 || errno == EINPROGRESS);
        step(goes ? CONNECTING : NO);
    } else if (c.step == CONNECTING) {
        const int is = connected();
        if (is > 0) {
            begin();
        } else if (is < 0) {
            step(NO);
        }
    } else if (c.step == TELL) {
        tell();
    } else if (c.step == ASKING || c.step == TELLING) {
        listen_to();
    }
    if ((c.step == CONNECTING || c.step == ASKING || c.step == TELLING) && since(c.step_ms) >= c.wait_ms) {
        step(NO);
    }
}

static void questions_out(void)
{
    struct sockaddr_in a;
    if (c.ask[0]) {
        if (!c.udp) {
            const int fd = open_one(SOCK_DGRAM);
            c.udp = fd > 0 ? fd : 0;
        }
        if (c.udp && at(&a, c.ask, YL_SEARCH_PORT)) {
            sendto(c.udp, YL_SEARCH, strlen(YL_SEARCH), 0, (struct sockaddr *)&a, sizeof(a));
        }
        c.ask[0] = 0;
    }
    if (c.udp && !c.heard) {
        char text[800];
        socklen_t len = sizeof(a);
        const int n = recvfrom(c.udp, text, sizeof(text) - 1, 0, (struct sockaddr *)&a, &len);
        if (n > 0) {
            text[n] = 0;
            c.heard = yl_found(text, &c.from.is);
            inet_ntoa_r(a.sin_addr, c.from.host, sizeof(c.from.host));
        }
    }
}

void yeelights_poll(void)
{
    if (s.n || s.search || c.udp || c.fd) {
        talk();
        questions_out();
    }
}

// ---- For the page --------------------------------------------------------------------------------

cJSON *nb_bridge_yeelight_json(void)
{
    uint8_t ieee[8];
    char id[17];
    cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "found");
    bridge_lock();
    cJSON_AddBoolToObject(o, "searching", s.search);
    for (int i = 0; i < s.n_found; i++) {
        const found_t *f = &s.found[i];
        cJSON *x = cJSON_CreateObject();
        ieee_of(ieee, f->is.id);
        zb_ieee_text(id, ieee);
        cJSON_AddStringToObject(x, "id", id);
        cJSON_AddStringToObject(x, "model", f->is.model);
        cJSON_AddStringToObject(x, "host", f->host);
        cJSON_AddBoolToObject(x, "known", sensors_by_ieee(ieee) != NULL);
        cJSON_AddItemToArray(a, x);
    }
    bridge_unlock();
    return o;
}

const char *nb_bridge_yeelight_search(const cJSON *body)
{
    const cJSON *host = cJSON_GetObjectItemCaseSensitive(body, "host");
    struct in_addr a;
    const bool one = cJSON_IsString(host) && host->valuestring[0];
    if (one && !address(&a, host->valuestring)) {
        return "bad_address";
    }
    bridge_lock();
    strlcpy(s.only, one ? host->valuestring : "", sizeof(s.only));
    s.search = true;
    s.search_ms = bridge_ms();
    s.shots = 0;
    s.n_found = 0;
    bridge_unlock();
    return NULL;
}

static const char *add(const found_t *f, const uint8_t ieee[8])
{
    uint16_t in[3] = {0x0006};
    uint8_t n = 1;
    zb_dev_t *d = zb_dev_new(ieee);
    zb_ep_t *e = d ? zb_dev_add_ep(d, 1) : NULL;
    if (!e || !(d->lan = strdup(f->host))) {
        zb_dev_free(d);
        return "memory";
    }
    if (f->is.dims) {
        in[n++] = 0x0008;
    }
    if (f->is.warms) {
        in[n++] = 0x0300;
    }
    zb_ep_set_clusters(e, in, n, NULL, 0);
    e->profile = 0x0104;
    e->device = f->is.warms ? 0x010C : f->is.dims ? 0x0101 : 0x0100;
    d->type = ZB_TYPE_END;
    snprintf(d->model, sizeof(d->model), "Yeelight %s", f->is.model);
    if (!sensors_add(d)) {
        zb_dev_free(d);
        return "too_many_lamps";
    }
    sensors_name(d, NULL);
    one_t *l = lamp_of(d);
    answered(l);
    set(l, f->is.on, f->is.dims ? f->is.bright : 0, f->is.warms ? f->is.kelvin : 0, true);
    bridge_touch(d);
    ESP_LOGI(TAG, "Added %s", d->name);
    return NULL;
}

const char *nb_bridge_yeelight_keep(const char *id)
{
    uint8_t ieee[8], of[8];
    const char *why = "no_device";
    if (!zb_ieee_parse(ieee, id)) {
        return "bad_request";
    }
    bridge_lock();
    for (int i = 0; i < s.n_found; i++) {
        ieee_of(of, s.found[i].is.id);
        if (!memcmp(of, ieee, 8)) {
            // One that is there already has had its new address since it answered.
            why = sensors_by_ieee(ieee) ? NULL : add(&s.found[i], ieee);
            break;
        }
    }
    bridge_unlock();
    return why;
}

#else // no USE_YEELIGHT

bool yeelights_add(zb_dev_t *d)
{
    (void)d;
    return true; // it is kept for a firmware that has them
}

void yeelights_remove(const zb_dev_t *d)
{
    (void)d;
}

void yeelights_looked(void)
{
}

void yeelights_ask(const zb_dev_t *d)
{
    (void)d;
}

void yeelights_tick(void)
{
}

void yeelights_poll(void)
{
}

const char *yeelights_command(zb_dev_t *d, const char *cmd, const uint32_t v[3], int n)
{
    (void)d;
    (void)cmd;
    (void)v;
    (void)n;
    return "not_supported";
}

void yeelights_host(const char *host, const char *what, int bright, bool *taken)
{
    (void)host;
    (void)what;
    (void)bright;
    *taken = false;
}

cJSON *nb_bridge_yeelight_json(void)
{
    return NULL;
}

const char *nb_bridge_yeelight_search(const cJSON *body)
{
    (void)body;
    return "not_supported";
}

const char *nb_bridge_yeelight_keep(const char *id)
{
    (void)id;
    return "not_supported";
}

#endif
