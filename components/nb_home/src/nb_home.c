// SPDX-License-Identifier: GPL-3.0-or-later
//
// What HomeKit and Matter have in common: which devices are shown, under which
// numbers, and what is told of them. One task of its own does all that calls into
// one of the two (home_app.h).
//
// The order of the locks: nobody who holds the bridge's calls into HomeKit's or
// Matter's code, which has locks of its own and calls the bridge. So the bridge
// only says that something is new, or that a key was pressed, and the task fetches
// a copy of each device. `s.lock` is for the list and its file, `s.who` for the
// devices that are shown; the SDKs' tasks take only the second, and only for a look.
#include "nb_home.h"

#ifdef USE_HOME

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "home_app.h"
#include "home_list.h"
#include "mbedtls/base64.h"
#include "nb_fs.h"
#include "nb_settings.h"
#include "qrcode.h"

static const char *TAG = "home";

#define DOC "home"                      // of the settings
#define LIST "home.json"
#define LIST_MAX (64 * 1024)
#define STACK 6144
#define ITEMS 160
#define MARKS 32                        // numbers are set aside in the settings this many at a time
#define EVENTS 32
#define GATHER_MS 30                    // what an app says one thing after the other is one command
#define HOLD_MS 3000
#define COVER_HOLD_MS 90000             // a curtain takes its time
#define AWAY_MS 15000                   // a radio that starts anew is no reason to take everything away
#define QUIET_DAYS 30
#define NAME_MS (10 * 60 * 1000)        // a new device gets this long to be given a name
#define AGAIN_MS 60000                  // after something couldn't be stored or made
#define FAULTS_MAX 3
#define GUARD_MS (5 * 60 * 1000)

typedef enum { H_OFF, H_STARTING, H_ON, H_FAILED } run_t;

typedef struct {
    char ieee[17];
    uint8_t ep;
    int8_t press;                       // -1: the device is gone
} event_t;

static struct {
    SemaphoreHandle_t lock, who, put;   // put: the settings are changed, and it may be asked for with lock held
    TaskHandle_t task;
    const home_app_t *app;              // the one that runs, or was to
    volatile run_t run;
    const char *error;                  // why it doesn't

    home_list_t list;
    bool loaded;
    bool erased;                        // nothing is written any more
    uint32_t aid, ep;                   // as set aside in the settings

    home_item_t *item[ITEMS];
    int n;
    bool came;                          // of this look: something else is shown than before it
    bool later;                         // and some wait for their numbers to be stored
    bool full;
    uint32_t seen;                      // the bridge's revision up to which it has looked
    volatile uint32_t rev;              // and the one it has now
    volatile bool anew;                 // look at every device
    uint32_t again_ms;                  // when it was tried again last
    bool again;
    volatile bool busy;                 // something is held back or gathered
    uint32_t online_ms;
    struct {
        char ieee[17];
        uint32_t ms;
    } unnamed[8];

    event_t event[EVENTS];
    volatile uint8_t events;
} s;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; // of these two

// Three crashes in a row in the first minutes with it, and it stays off until the
// power was away or somebody restarts the bridge.
#define MARK 0x6E0BE5A1
static RTC_NOINIT_ATTR struct {
    uint32_t mark, faults, running;
} s_kept;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void take(void) { xSemaphoreTake(s.lock, portMAX_DELAY); }
static void give(void) { xSemaphoreGive(s.lock); }
static void who_take(void) { xSemaphoreTake(s.who, portMAX_DELAY); }
static void who_give(void) { xSemaphoreGive(s.who); }

void *home_alloc(size_t n)
{
    return heap_caps_calloc_prefer(1, n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// ---- Names ---------------------------------------------------------------------

void home_cut(char *out, size_t n, const char *text)
{
    size_t len = strlen(text);
    if (len >= n) {
        len = n - 1;
        while (len && ((uint8_t)text[len] & 0xC0) == 0x80) {
            len--;
        }
    }
    memcpy(out, text, len);
    out[len] = 0;
}

void home_name(const nb_bridge_home_t *d, char *out, size_t n)
{
    if (d->name[0] || d->model[0]) {
        home_cut(out, n, d->name[0] ? d->name : d->model);
    } else {
        snprintf(out, n, "Device %s", d->ieee + 12);
    }
}

void home_part_name(const nb_bridge_home_t *d, int part, char *out, size_t n)
{
    int keys = 0;
    const uint8_t what = d->part[part].is.what;
    for (int i = 0; i < d->n; i++) {
        keys += zb_home_is_key(d->part[i].is.what) || d->part[i].is.what == HM_BUTTON;
    }
    const bool key = zb_home_is_key(what) || what == HM_BUTTON;
    if (key && d->part[part].name[0] && (keys > 1 || !d->name[0])) {
        home_cut(out, n, d->part[part].name);
    } else if (key && keys > 1) {
        char end[8];
        snprintf(end, sizeof(end), " %u", d->part[part].is.ep);
        home_name(d, out, n - strlen(end));
        strcat(out, end);
    } else {
        home_name(d, out, n);
    }
}

// ---- Settings, and the list with its file ----------------------------------------

bool home_setting(const char *key, char *out, size_t len)
{
    return nb_settings_get_str(DOC, key, out, len) && out[0];
}

// The web server and the home task both change something in the one document: without
// s.put the older of the two takes the other's change away again.
bool home_setting_put(const char *const keys[], const char *const values[], int n)
{
    if (!s.put) {
        return false;
    }
    xSemaphoreTake(s.put, portMAX_DELAY);
    cJSON *doc = s.erased ? NULL : nb_settings_load_obj(DOC);
    for (int i = 0; doc && i < n; i++) {
        nb_json_set_str(doc, keys[i], values[i]);
    }
    const bool ok = doc && nb_settings_save(DOC, doc) == ESP_OK;
    cJSON_Delete(doc);
    xSemaphoreGive(s.put);
    return ok;
}

static uint32_t mark_of(const char *key)
{
    char text[12];
    return home_setting(key, text, sizeof(text)) ? strtoul(text, NULL, 10) : 0;
}

// The three below with s.lock held.
static bool list_open(void)
{
    if (s.loaded) {
        return true;
    }
    if (!nb_fs_ready() || s.erased) {
        return false;
    }
    s.aid = mark_of("aid");
    s.ep = mark_of("ep");
    size_t len;
    char *text = nb_fs_read(LIST, LIST_MAX, &len);
    s.loaded = home_list_load(&s.list, text, s.aid, s.ep);
    free(text);
    if (!s.loaded) {
        home_list_free(&s.list);
    }
    return s.loaded;
}

static bool list_save(void)
{
    if (!s.list.changed) {
        return true;
    }
    uint32_t aid, ep;
    home_list_marks(&s.list, &aid, &ep);
    if (aid > s.aid || ep > s.ep) {
        char a[12], e[12];
        snprintf(a, sizeof(a), "%u", (unsigned)(aid + MARKS));
        snprintf(e, sizeof(e), "%u", (unsigned)(ep + MARKS));
        if (!home_setting_put((const char *const[]){"aid", "ep"}, (const char *const[]){a, e}, 2)) {
            return false;
        }
        s.aid = aid + MARKS;
        s.ep = ep + MARKS;
    }
    char *text = s.erased ? NULL : home_list_text(&s.list);
    const bool ok = text && nb_fs_write(LIST, text, strlen(text)) == ESP_OK;
    cJSON_free(text);
    s.list.changed = !ok;
    if (!ok) {
        ESP_LOGW(TAG, "What is shown couldn't be stored");
    }
    return ok;
}

static void list_close(void)
{
    if (!s.app && s.loaded) {
        home_list_free(&s.list);
        s.loaded = false;
    }
}

// ---- The devices that are shown, by the home task ----------------------------------

static int find(const char *ieee)
{
    for (int i = 0; i < s.n; i++) {
        if (!strcmp(s.item[i]->ieee, ieee)) {
            return i;
        }
    }
    return -1;
}

static int counts(const home_item_t *it)
{
    return s.app->each ? it->n : 1;
}

static int used(void)
{
    int n = 0;
    for (int i = 0; i < s.n; i++) {
        n += counts(s.item[i]);
    }
    return n;
}

static bool online(void)
{
    if (nb_bridge_home_online()) {
        s.online_ms = now_ms();
    }
    return now_ms() - s.online_ms < AWAY_MS;
}

static bool same(const zb_home_state_t *a, const zb_home_state_t *b)
{
    return a->known == b->known && a->on == b->on && a->dim == b->dim && a->mode == b->mode && a->ct == b->ct &&
           a->hue == b->hue && a->sat == b->sat && a->x == b->x && a->y == b->y && a->value == b->value;
}

static bool near(int want, int is, int by)
{
    return want < 0 || abs(want - is) <= by;
}

// Whether it is as somebody in the app wanted it. What a lamp makes of a number is
// a little beside it.
static bool is_so(const home_part_t *p)
{
    const zb_light_t *w = &p->want;
    const zb_home_state_t *is = &p->state;
    if (p->open != HOME_NO_COVER) {
        return p->open >= 0 && fabsf(is->value - (float)p->open) <= 2;
    }
    return (w->on < 0 || is->on == (w->on > 0)) && near(w->dim, is->dim, 3) && (w->ct < 0 || (is->mode == 2 && near(w->ct, is->ct, 6))) &&
           (w->hue < 0 || (is->mode != 2 && near(w->hue, is->hue, 4))) && (w->sat < 0 || (is->mode != 2 && near(w->sat, is->sat, 4))) &&
           (w->x < 0 || (is->mode != 2 && near(w->x, is->x, 700) && near(w->y, is->y, 700)));
}

static void tell(home_item_t *it, int i)
{
    home_part_t *p = &it->part[i];
    const bool cover = p->is.what == HM_COVER;
    who_take();
    if (p->held && (is_so(p) || now_ms() - p->held_ms >= (cover ? COVER_HOLD_MS : HOLD_MS))) {
        p->held = false;
        p->due = true;
    }
    // Of a cover the app is told on the way where it is; where it goes is p->open.
    const bool now = p->due && (!p->held || cover);
    p->due &= !now;
    s.busy |= p->held;
    who_give();
    if (now && p->state.known) {
        s.app->state(it, i);
    }
}

static void drop(int i)
{
    home_item_t *it = s.item[i];
    who_take();
    s.item[i] = s.item[--s.n];
    who_give();
    s.app->drop(it);
    free(it);
    s.came = true;
}

static bool make(const nb_bridge_home_t *d, const uint8_t *shown, int n, uint32_t shape, uint32_t words, int at)
{
    home_item_t *old = at >= 0 ? s.item[at] : NULL;
    if (used() - (old ? counts(old) : 0) + (s.app->each ? n : 1) > s.app->max || (!old && s.n == ITEMS)) {
        if (!s.full) {
            ESP_LOGW(TAG, "There is no room for more than %u", s.app->max);
        }
        s.full = true;
        return false;
    }
    home_item_t *it = home_alloc(sizeof(*it) + (size_t)n * sizeof(it->part[0]));
    if (!it) {
        s.again = true;
        return false;
    }
    strcpy(it->ieee, d->ieee);
    it->aid = s.app->each ? 0 : home_list_aid(&s.list, d->ieee);
    it->alive = d->there;
    it->zigbee = d->zigbee;
    it->there = d->there && (!d->zigbee || online());
    it->battery = d->battery;
    it->shape = shape;
    it->words = words;
    it->n = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        home_part_t *p = &it->part[i];
        p->is = d->part[shown[i]].is;
        p->of = shown[i];
        p->ep = s.app->each ? home_list_ep(&s.list, d->ieee, p->is.ep, p->is.what) : 0;
        p->state = d->part[shown[i]].state;
        p->open = HOME_NO_COVER;
        p->due = true;
    }
    if (!s.app->add(it, d, old)) {
        ESP_LOGW(TAG, "%s couldn't be made", d->ieee);
        free(it);
        s.again = true;
        return false;
    }
    who_take();
    s.item[old ? at : s.n++] = it;
    who_give();
    free(old);
    s.came = true;
    for (int i = 0; i < n; i++) {
        tell(it, i);
    }
    return true;
}

// Whether a new one without a name has had its time to be given one.
static bool waited(const char *ieee)
{
    int room = -1;
    for (int i = 0; i < 8; i++) {
        if (!strcmp(s.unnamed[i].ieee, ieee)) {
            return now_ms() - s.unnamed[i].ms >= NAME_MS;
        }
        if (!s.unnamed[i].ieee[0] || now_ms() - s.unnamed[i].ms >= NAME_MS + 2 * AGAIN_MS) {
            room = i;
        }
    }
    if (room < 0) {
        return true;
    }
    strcpy(s.unnamed[room].ieee, ieee);
    s.unnamed[room].ms = now_ms();
    return false;
}

// Of one that nobody has chosen about: false while that is open.
static bool decide(const nb_bridge_home_t *d)
{
    if (home_list_known(&s.list, d->ieee)) {
        return true;
    }
    if (!d->n) {
        return false;
    }
    const bool out = !home_list_auto(&s.list) || d->quiet >= QUIET_DAYS || used() + (s.app->each ? d->n : 1) > s.app->max;
    if (!out && !d->name[0] && !waited(d->ieee)) {
        s.again = true;
        return false;
    }
    return home_list_know(&s.list, d->ieee, out);
}

static uint32_t words_of(const nb_bridge_home_t *d)
{
    uint32_t h = home_mix(HOME_MIX, d->name, strlen(d->name) + 1);
    h = home_mix(h, d->model, strlen(d->model) + 1);
    h = home_mix(h, d->manuf, strlen(d->manuf) + 1);
    for (int i = 0; i < d->n; i++) {
        h = home_mix(h, d->part[i].name, strlen(d->part[i].name) + 1);
    }
    return h;
}

static void each_device(void *ctx, const nb_bridge_home_t *d)
{
    (void)ctx;
    int at = find(d->ieee);
    uint8_t shown[ZB_HOME_PARTS];
    int n = 0;
    // One that is just being asked what it is keeps what it was.
    if (d->n && decide(d)) {
        const bool has_battery = d->battery != -2;
        uint32_t shape = home_mix(HOME_MIX, &has_battery, sizeof(has_battery));
        for (int i = 0; i < d->n; i++) {
            const zb_home_part_t *p = &d->part[i].is;
            if (!home_list_out(&s.list, d->ieee, zb_home_is_key(p->what) ? p->ep : 0)) {
                shown[n++] = (uint8_t)i;
                shape = home_mix(shape, p, sizeof(*p));
                if (s.app->each) {
                    home_list_ep(&s.list, d->ieee, p->ep, p->what);
                }
            }
        }
        if (!s.app->each && n) {
            home_list_aid(&s.list, d->ieee);
        }
        if (!n) {
            if (at >= 0) {
                drop(at);
            }
            return;
        }
        const uint32_t words = words_of(d);
        const bool other = at < 0 || s.item[at]->shape != shape;
        if (other || s.item[at]->words != words) {
            if (s.list.changed) {
                s.later = true; // its numbers count once they are stored
                return;
            }
            if (!other && s.app->words) {
                s.item[at]->words = words;
                s.app->words(s.item[at], d);
            } else if (make(d, shown, n, shape, words, at)) {
                return;
            }
        }
    }
    if (at < 0) {
        return;
    }
    home_item_t *it = s.item[at];
    const bool there = d->there && (!d->zigbee || online());
    const bool reach = there != it->there || d->battery != it->battery;
    who_take();
    it->alive = d->there;
    it->there = there;
    it->battery = d->battery;
    for (int i = 0; i < it->n && d->n; i++) {
        home_part_t *p = &it->part[i];
        for (int k = 0; k < d->n; k++) {
            if (d->part[k].is.ep == p->is.ep && d->part[k].is.what == p->is.what && !same(&p->state, &d->part[k].state)) {
                p->state = d->part[k].state;
                p->due = true;
            }
        }
    }
    who_give();
    if (reach) {
        s.app->reach(it);
    }
    for (int i = 0; i < it->n; i++) {
        tell(it, i);
    }
}

// An app that was away has to learn that there are others now. What was shown last
// is remembered, since it may have changed while HomeKit was off.
static void settled(void)
{
    uint32_t h = 0;
    for (int i = 0; i < s.n; i++) {
        h += home_mix(home_mix(HOME_MIX, &s.item[i]->aid, sizeof(s.item[i]->aid)), &s.item[i]->shape, sizeof(s.item[i]->shape));
    }
    char now[12], was[12] = "";
    snprintf(now, sizeof(now), "%08x", (unsigned)h);
    home_setting("made", was, sizeof(was));
    if (s.app->settle && strcmp(now, was)) {
        s.app->settle();
        home_setting_put((const char *const[]){"made"}, (const char *const[]){now}, 1);
    }
    s.came = false;
}

static void look(void)
{
    take();
    for (int i = 0; i < 3; i++) {
        const uint32_t from = s.anew ? 0 : s.seen;
        s.anew = s.later = false;
        uint32_t now;
        if (nb_bridge_home(s.app->app, from, &now, each_device, NULL)) {
            s.seen = now;
        } else {
            s.anew = true;
        }
        if (!list_save()) {
            s.again = true;
        } else if (s.later) {
            s.anew = true;
        }
        if (!s.anew) {
            break;
        }
    }
    give();
    if (s.came && s.run == H_ON) {
        settled();
    }
}

// ---- What the bridge says; with its lock held, but for the first ---------------------

static void on_turn(uint32_t rev)
{
    if (rev != s.rev) {
        s.rev = rev;
        xTaskNotifyGive(s.task);
    }
}

static void note(const char *ieee, uint8_t ep, int press)
{
    bool ok;
    taskENTER_CRITICAL(&s_mux);
    ok = s.events < EVENTS;
    if (ok) {
        event_t *e = &s.event[s.events++];
        memcpy(e->ieee, ieee, 17);
        e->ep = ep;
        e->press = (int8_t)press;
    }
    taskEXIT_CRITICAL(&s_mux);
    if (!ok) {
        ESP_LOGW(TAG, "%s: %s was lost", ieee, press < 0 ? "its end" : "a press");
    }
    xTaskNotifyGive(s.task);
}

static void on_press(const char *ieee, uint8_t ep, int press)
{
    note(ieee, ep, press);
}

static void on_gone(const char *ieee)
{
    note(ieee, 0, -1);
}

static bool next(event_t *e)
{
    bool any;
    taskENTER_CRITICAL(&s_mux);
    any = s.events;
    if (any) {
        *e = s.event[0];
        memmove(s.event, s.event + 1, --s.events * sizeof(s.event[0]));
    }
    taskEXIT_CRITICAL(&s_mux);
    return any;
}

static void events(void)
{
    event_t e;
    while (next(&e)) {
        const int at = find(e.ieee);
        if (e.press < 0) {
            if (at >= 0) {
                drop(at);
            }
            take();
            home_list_forget(&s.list, e.ieee);
            s.again |= !list_save();
            give();
            continue;
        }
        for (int i = 0; at >= 0 && i < s.item[at]->n; i++) {
            const zb_home_part_t *p = &s.item[at]->part[i].is;
            if (p->what == HM_BUTTON && p->ep == e.ep) {
                s.app->press(s.item[at], i, e.press);
            }
        }
    }
}

// ---- What the apps say; by the SDKs' tasks ---------------------------------------------

// With s.who held.
static home_part_t *part_of(uint16_t number, uint8_t ep, uint8_t what, home_item_t **item)
{
    for (int i = 0; i < s.n; i++) {
        home_item_t *it = s.item[i];
        if (ep && it->aid != number) {
            continue;
        }
        for (int k = 0; k < it->n; k++) {
            home_part_t *p = &it->part[k];
            if (ep ? p->is.ep == ep && p->is.what == what : p->ep == number) {
                *item = it;
                return p;
            }
        }
    }
    return NULL;
}

bool home_who(uint16_t number, uint8_t ep, uint8_t what, home_who_t *out)
{
    home_item_t *it = NULL;
    who_take();
    const home_part_t *p = part_of(number, ep, what, &it);
    if (p) {
        strcpy(out->ieee, it->ieee);
        out->is = p->is;
        out->there = it->there;
        out->state = p->state;
    }
    who_give();
    return p;
}

// A newer wish goes over an older one; of a colour there is only one.
static void add_wish(zb_light_t *to, const zb_light_t *w)
{
    to->on = w->on >= 0 ? w->on : to->on;
    to->dim = w->dim >= 0 ? w->dim : to->dim;
    if (w->ct >= 0 || w->hue >= 0 || w->sat >= 0 || w->x >= 0) {
        to->ct = w->ct;
        to->hue = w->hue >= 0 || w->sat < 0 ? w->hue : to->hue;
        to->sat = w->sat >= 0 || w->hue < 0 ? w->sat : to->sat;
        to->x = w->x;
        to->y = w->y;
    }
}

static void hold(home_part_t *p, const zb_light_t *want, int open)
{
    if (!p->held) {
        p->want = ZB_LIGHT_NOTHING;
    }
    add_wish(&p->want, want);
    p->open = open;
    p->due |= open != HOME_NO_COVER; // that it moves
    p->held = true;
    p->held_ms = now_ms();
    s.busy = true;
}

void home_wants(uint16_t number, uint8_t ep, uint8_t what, const zb_light_t *want, int open)
{
    home_item_t *it;
    who_take();
    home_part_t *p = part_of(number, ep, what, &it);
    if (p) {
        hold(p, want, open);
    }
    who_give();
    xTaskNotifyGive(s.task);
}

bool home_held(const home_part_t *p)
{
    who_take();
    const bool held = p->held && p->is.what != HM_COVER; // which is told where it is on its way
    who_give();
    return held;
}

void home_asks(uint16_t number, const zb_light_t *want)
{
    home_item_t *it;
    who_take();
    home_part_t *p = part_of(number, 0, 0, &it);
    if (p) {
        if (!p->asked) {
            p->ask = ZB_LIGHT_NOTHING;
            p->asked_ms = now_ms();
        }
        add_wish(&p->ask, want);
        p->asked = true;
        hold(p, want, HOME_NO_COVER);
    }
    who_give();
    xTaskNotifyGive(s.task);
}

static void send_asked(home_item_t *it, home_part_t *p)
{
    who_take();
    const bool now = p->asked && now_ms() - p->asked_ms >= GATHER_MS;
    const zb_light_t want = p->ask;
    p->asked &= !now;
    s.busy |= p->asked;
    who_give();
    const char *why = now ? nb_bridge_home_light(it->ieee, p->is.ep, &want) : NULL;
    if (why) {
        ESP_LOGW(TAG, "%s/%u didn't get what the app asked for: %s", it->ieee, p->is.ep, why);
    }
}

// ---- The task -----------------------------------------------------------------------------

static void failed(const char *why)
{
    ESP_LOGE(TAG, "%s doesn't run: %s", s.app->id, why);
    s.error = why;
    s.run = H_FAILED;
    s_kept.running = 0;
    vTaskDelete(NULL);
}

static void each_second(void)
{
    const uint32_t t = now_ms();
    if (s_kept.running == MARK && t >= GUARD_MS) {
        s_kept.running = 0;
    }
    const bool net = online();
    for (int i = 0; i < s.n; i++) {
        home_item_t *it = s.item[i];
        const bool there = it->alive && (!it->zigbee || net);
        if (there != it->there) {
            who_take();
            it->there = there;
            who_give();
            s.app->reach(it);
        }
    }
    if (s.again && t - s.again_ms >= AGAIN_MS) {
        s.again = false;
        s.again_ms = t;
        s.anew = true;
    }
    if (s.app->tick) {
        s.app->tick();
    }
}

static void home_task(void *arg)
{
    (void)arg;
    static const nb_bridge_home_hooks_t HOOKS = {.turn = on_turn, .press = on_press, .gone = on_gone};
    s_kept.running = MARK;
    s.online_ms = s.again_ms = now_ms();
    take();
    const bool there = list_open();
    give();
    const char *why = there ? s.app->start() : "storage";
    if (why) {
        failed(why);
    }
    nb_bridge_home_hook(&HOOKS);
    s.anew = true;
    const uint32_t from = now_ms();
    look();
    const uint32_t took = now_ms() - from; // the page's list waits for it
    why = s.app->open();
    if (why) {
        nb_bridge_home_hook(NULL);
        failed(why);
    }
    s.run = H_ON;
    settled();
    ESP_LOGI(TAG, "%s runs with %d of %u, made in %u ms, %d paired, %u bytes of the stack left", s.app->id, used(), s.app->max,
             (unsigned)took, s.app->paired(), (unsigned)uxTaskGetStackHighWaterMark(NULL));
    uint32_t second = now_ms();
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(s.busy ? GATHER_MS : 1000));
        events();
        if (s.anew || s.rev != s.seen) {
            look();
        }
        if (s.busy) {
            s.busy = false; // each that still waits sets it again
            for (int i = 0; i < s.n; i++) {
                for (int k = 0; k < s.item[i]->n; k++) {
                    send_asked(s.item[i], &s.item[i]->part[k]);
                    tell(s.item[i], k);
                }
            }
        }
        if (now_ms() - second >= 1000) {
            second = now_ms();
            each_second();
        }
    }
}

static const home_app_t *by_id(const char *id)
{
#ifdef USE_HOMEKIT
    if (!strcmp(id, home_homekit.id)) {
        return &home_homekit;
    }
#endif
#ifdef USE_MATTER
    if (!strcmp(id, home_matter.id)) {
        return &home_matter;
    }
#endif
    return NULL;
}

void nb_home_start(void)
{
    const char *why = nb_sys_restart_reason();
    const bool crash = !strcmp(why, "crash") || !strcmp(why, "watchdog");
    if (s_kept.mark != MARK || !crash) {
        s_kept.faults = 0;
    } else if (s_kept.running == MARK) {
        s_kept.faults++;
    }
    s_kept.mark = MARK;
    s_kept.running = 0;
    s.who = xSemaphoreCreateMutex();
    SemaphoreHandle_t lock = xSemaphoreCreateBinary(); // both are held through the writing of a file
    s.put = xSemaphoreCreateBinary();
    if (!s.who || !lock || !s.put) {
        return;
    }
    xSemaphoreGive(lock);
    xSemaphoreGive(s.put);
    s.lock = lock;
    char id[12] = "";
    home_setting("platform", id, sizeof(id));
    s.app = by_id(id);
    if (!s.app) {
        return;
    }
    s.run = H_STARTING;
    if (s_kept.faults >= FAULTS_MAX) {
        s.error = "crashes";
        s.run = H_FAILED;
        ESP_LOGE(TAG, "%s stays off: the bridge crashed with it %u times in a row", id, (unsigned)s_kept.faults);
    } else if (xTaskCreate(home_task, "home", STACK, NULL, 4, &s.task) != pdPASS) {
        s.error = "memory";
        s.run = H_FAILED;
    }
}

// ---- For the web server ---------------------------------------------------------------------

void nb_home_erase(void)
{
    if (s.lock) {
        take();
        xSemaphoreTake(s.put, portMAX_DELAY);
        s.erased = true;
        xSemaphoreGive(s.put);
        give();
    }
}

cJSON *nb_home_json(void)
{
    static const char *const RUN[] = {"off", "starting", "on", "failed"};
    cJSON *o = cJSON_CreateObject();
    const run_t run = s.run;
    cJSON_AddStringToObject(o, "platform", s.app ? s.app->id : "off");
    cJSON_AddStringToObject(o, "state", RUN[run]);
    if (run == H_FAILED) {
        cJSON_AddStringToObject(o, "error", s.error);
    }
    if (run == H_ON) {
        int shown = 0;
        who_take();
        for (int i = 0; i < s.n; i++) {
            shown += s.app->each ? s.item[i]->n : 1;
        }
        who_give();
        cJSON_AddNumberToObject(o, "shown", shown);
        cJSON_AddNumberToObject(o, "max", s.app->max);
        cJSON_AddNumberToObject(o, "paired", s.app->paired());
    }
    return o;
}

const char *nb_home_set(const cJSON *body, bool *restart)
{
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(body, "platform");
    *restart = false;
    if (!cJSON_IsString(p)) {
        return "bad_request";
    }
    const home_app_t *app = by_id(p->valuestring);
    if (!app && strcmp(p->valuestring, "off")) {
        return !strcmp(p->valuestring, "homekit") || !strcmp(p->valuestring, "matter") ? "not_supported" : "bad_request";
    }
    if (!home_setting_put((const char *const[]){"platform"}, (const char *const[]){app ? app->id : NULL}, 1)) {
        return "storage";
    }
    *restart = app != s.app || s.run == H_FAILED;
    return NULL;
}

// What a page chooses from, and a number that is another one once that changes:
// who chose from an old one is told so, and chooses again.
typedef struct {
    const home_app_t *app;
    cJSON *items;               // for the page
    bool learn;                 // somebody has chosen: of each of these
    uint32_t sum;
} pick_t;

static void pick_add(cJSON *items, const char *id, const nb_bridge_home_t *d, int n)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", id);
    if (n < 0) {
        cJSON_AddStringToObject(o, "no", d->ready ? d->no ? d->no : "none" : "wait");
    } else {
        cJSON_AddNumberToObject(o, "n", n);
    }
    if (d->quiet >= QUIET_DAYS) {
        cJSON_AddNumberToObject(o, "quiet", d->quiet);
    }
    cJSON_AddItemToArray(items, o);
}

static void pick(void *ctx, const nb_bridge_home_t *d)
{
    pick_t *p = ctx;
    const uint8_t has = d->n;
    p->sum += home_mix(home_mix(HOME_MIX, d->ieee, 16), &has, 1);
    if (p->learn && d->n) {
        home_list_know(&s.list, d->ieee, false);
    }
    if (!p->items) {
        return;
    }
    int keys = 0;
    for (int i = 0; i < d->n; i++) {
        keys += zb_home_is_key(d->part[i].is.what);
    }
    const bool keyed = keys > 1;
    pick_add(p->items, d->ieee, d, !d->n ? -1 : !p->app->each ? 1 : keyed ? d->n - keys : d->n);
    for (int i = 0; keyed && i < d->n; i++) {
        if (zb_home_is_key(d->part[i].is.what)) {
            char id[24];
            snprintf(id, sizeof(id), "%s/%u", d->ieee, d->part[i].is.ep);
            pick_add(p->items, id, d, p->app->each ? 1 : 0);
        }
    }
}

static bool pick_all(pick_t *p)
{
    uint32_t now;
    for (int i = 0; i < 3; i++) {
        cJSON *items = p->items ? cJSON_CreateArray() : NULL;
        if (items) {
            cJSON_Delete(p->items);
            p->items = items;
        }
        p->sum = 0;
        if (nb_bridge_home(p->app->app, 0, &now, pick, p)) {
            return true;
        }
    }
    return false;
}

static uint32_t rev_of(const pick_t *p, const cJSON *chosen)
{
    char *text = cJSON_PrintUnformatted(chosen);
    const uint32_t h = text ? home_mix(HOME_MIX ^ p->sum, text, strlen(text)) & 0x7FFFFFFF : 0;
    cJSON_free(text);
    return h;
}

static const home_app_t *asked_for(const char *platform)
{
    return platform ? by_id(platform) : s.app ? s.app : by_id("homekit") ? by_id("homekit") : by_id("matter");
}

const char *nb_home_devices_json(const char *platform, cJSON **out)
{
    const home_app_t *app = asked_for(platform);
    if (!app) {
        return "bad_request";
    }
    take();
    cJSON *o = list_open() ? cJSON_CreateObject() : NULL;
    pick_t p = {.app = app, .items = cJSON_CreateArray()};
    const bool ok = o && pick_all(&p);
    if (ok) {
        home_list_json(&s.list, o);
        cJSON_AddNumberToObject(o, "rev", rev_of(&p, o));
        cJSON_AddStringToObject(o, "platform", s.app ? s.app->id : "off");
        cJSON_AddNumberToObject(o, "paired", s.run == H_ON ? s.app->paired() : 0);
        cJSON_AddNumberToObject(o, "max", app->max);
        cJSON_AddItemToObject(o, "items", p.items);
        home_list_propose(&s.list, o, app->max);
        *out = o;
    } else {
        cJSON_Delete(o);
        cJSON_Delete(p.items);
    }
    list_close();
    give();
    return ok ? NULL : "memory";
}

const char *nb_home_devices_put(const cJSON *body)
{
    const cJSON *f = cJSON_GetObjectItemCaseSensitive(body, "for"), *rev = cJSON_GetObjectItemCaseSensitive(body, "rev");
    const home_app_t *app = asked_for(cJSON_IsString(f) ? f->valuestring : NULL);
    if (!app || !cJSON_IsNumber(rev)) {
        return "bad_request";
    }
    const char *why = NULL;
    take();
    cJSON *was = list_open() ? cJSON_CreateObject() : NULL;
    pick_t p = {.app = app};
    if (!was || !pick_all(&p)) {
        why = "memory";
    } else {
        home_list_json(&s.list, was);
        if (rev_of(&p, was) != (uint32_t)(rev->valuedouble >= 1 && rev->valuedouble <= 0x7FFFFFFF ? rev->valuedouble : 0)) {
            why = "changed";
        }
    }
    if (!why) {
        why = home_list_put(&s.list, body);
        if (!why && cJSON_GetObjectItemCaseSensitive(body, "out")) {
            // Each that the page had is decided about now, and what it didn't take out
            // is shown.
            p.learn = true;
            why = !pick_all(&p) ? "memory" : home_list_put(&s.list, body);
        }
    }
    if (!why && !list_save()) {
        why = "storage";
    }
    cJSON_Delete(was);
    list_close();
    give();
    if (!why && s.run == H_ON) {
        s.full = false;
        s.anew = true;
        xTaskNotifyGive(s.task);
    }
    return why;
}

// A QR code for the page to draw: row by row, one bit for each module, the highest
// first, each row in whole bytes.
static cJSON *s_qr;

static void qr_done(esp_qrcode_handle_t qr)
{
    const int size = esp_qrcode_get_size(qr), row = (size + 7) / 8;
    const size_t n = (size_t)(row * size), room = (n + 2) / 3 * 4 + 1;
    uint8_t *bits = calloc(1, n);
    char *text = malloc(room);
    for (int i = 0; bits && i < size * size; i++) {
        const int x = i % size, y = i / size;
        bits[y * row + x / 8] |= (uint8_t)(esp_qrcode_get_module(qr, x, y) ? 0x80 >> (x % 8) : 0);
    }
    size_t len = 0;
    if (bits && text && !mbedtls_base64_encode((unsigned char *)text, room, &len, bits, n)) {
        cJSON_AddNumberToObject(s_qr, "size", size);
        cJSON_AddStringToObject(s_qr, "modules", text);
    }
    free(text);
    free(bits);
}

// By the web server's task alone.
static void qr_add(cJSON *o)
{
    const cJSON *uri = cJSON_GetObjectItem(o, "uri");
    esp_qrcode_config_t c = ESP_QRCODE_CONFIG_DEFAULT();
    c.display_func = qr_done;
    c.max_qrcode_version = 6; // the smallest that has room for the text is taken
    c.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
    s_qr = uri ? cJSON_AddObjectToObject(o, "qr") : NULL;
    if (s_qr) {
        esp_log_level_set("QRCODE", ESP_LOG_NONE); // it would write the code to the log
        esp_qrcode_generate(&c, uri->valuestring);
    }
}

const char *nb_home_pairing_json(cJSON **out)
{
    if (s.run != H_ON) {
        return "not_running";
    }
    *out = cJSON_CreateObject();
    cJSON_AddStringToObject(*out, "platform", s.app->id);
    cJSON_AddNumberToObject(*out, "paired", s.app->paired());
    s.app->pairing(*out);
    qr_add(*out);
    return NULL;
}

const char *nb_home_unpair(int id, int *removed, bool *restart)
{
    *removed = 0;
    *restart = false;
    return s.run != H_ON ? "not_running" : s.app->unpair(id, removed, restart);
}

#else

void nb_home_start(void) {}
void nb_home_erase(void) {}
cJSON *nb_home_json(void) { return NULL; }
const char *nb_home_set(const cJSON *body, bool *restart)
{
    (void)body;
    *restart = false;
    return "not_supported";
}
const char *nb_home_devices_json(const char *platform, cJSON **out)
{
    (void)platform;
    (void)out;
    return "not_supported";
}
const char *nb_home_devices_put(const cJSON *body)
{
    (void)body;
    return "not_supported";
}
const char *nb_home_pairing_json(cJSON **out)
{
    (void)out;
    return "not_supported";
}
const char *nb_home_unpair(int id, int *removed, bool *restart)
{
    (void)id;
    *removed = 0;
    *restart = false;
    return "not_supported";
}

#endif
