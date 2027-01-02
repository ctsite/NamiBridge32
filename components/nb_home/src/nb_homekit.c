// SPDX-License-Identifier: GPL-3.0-or-later
//
// HomeKit, by esp-homekit-sdk. The bridge is an accessory that holds others, one for
// each device that is shown, and each of its parts is a service there.
//
// The Home app keeps rooms, automations and scenes by numbers: the accessory's (aid,
// home_list.h) and those of its services and characteristics (iid). The SDK would
// count the latter as they come, so each gets one that goes by its endpoint and kind
// (number_of()), whatever else is shown. Never change how they are made.
#include "nb_features.h"

#ifdef USE_HOMEKIT

#include <hap.h>
#include <hap_apple_chars.h>
#include <hap_apple_servs.h>
#include <hap_platform_httpd.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "home_app.h"
#include "nb_net.h"
#include "nb_ota.h"
#include "nb_settings.h"

static const char *TAG = "homekit";

// Apple's limit is 150 with the bridge itself.
#define SHOWN_MAX 149
#define UUID_CONFIGURED_NAME "E3"
#define HOLD_MS 10000           // an accessory that was taken away is freed after this
#define DEAD 160
#define CT_MIN 153              // mireds, 6500 K
#define CT_MAX 500              // 2000 K
#define CO2_TOO_MUCH 2000       // ppm
#define WHAT_BATTERY 31
#define WHAT_LABEL 30

typedef struct {
    hap_acc_t *acc;
    hap_serv_t *battery;
    hap_serv_t *part[];
} own_t;

static char s_code[11], s_id[5];
static volatile bool s_shut;    // nobody paired within 10 minutes, so it takes nobody any more
static uint8_t s_again;         // seconds until the bridge's name is announced once more
static struct {
    hap_acc_t *acc;
    uint32_t ms;
} s_dead[DEAD];

// All that the SDK takes for itself.
void *__wrap_hap_platform_memory_malloc(size_t n)
{
    return heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void *__wrap_hap_platform_memory_calloc(size_t count, size_t n)
{
    return heap_caps_calloc_prefer(count, n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// ---- The code it is paired with -------------------------------------------------

static bool good_code(const char d[8])
{
    bool same = true;
    for (int i = 1; i < 8; i++) {
        same &= d[i] == d[0];
    }
    return !same && memcmp(d, "12345678", 8) && memcmp(d, "87654321", 8); // Apple takes none of these
}

static bool codes(void)
{
    if (home_setting("hk_code", s_code, sizeof(s_code)) && strlen(s_code) == 10 && home_setting("hk_id", s_id, sizeof(s_id)) &&
        strlen(s_id) == 4) {
        return true;
    }
    char d[8];
    do {
        for (int i = 0; i < 8; i++) {
            d[i] = (char)('0' + esp_random() % 10);
        }
    } while (!good_code(d));
    snprintf(s_code, sizeof(s_code), "%.3s-%.2s-%.3s", d, d + 3, d + 5);
    for (int i = 0; i < 4; i++) {
        s_id[i] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ"[esp_random() % 36];
    }
    s_id[4] = 0;
    return home_setting_put((const char *const[]){"hk_code", "hk_id"}, (const char *const[]){s_code, s_id}, 2);
}

// ---- Values ---------------------------------------------------------------------

// The SDK keeps 16 changes until they have gone out, and throws away the rest without
// a word: when a whole house is switched off the Home app would believe that some of
// it is still on. Only the home task is here, which has the time.
static bool s_open;
static void told(void)
{
    static uint32_t ms, n;
    n = now_ms() - ms > 200 ? 0 : n;
    ms = now_ms();
    if (s_open && ++n >= 12) {
        n = 0;
        vTaskDelay(pdMS_TO_TICKS(60));
    }
}

static void change(hap_char_t *c, hap_val_t v)
{
    hap_char_update_val(c, &v);
    told();
}

static void set_uint(hap_serv_t *s, const char *uuid, uint32_t v)
{
    hap_char_t *c = hap_serv_get_char_by_uuid(s, uuid);
    if (c && hap_char_get_val(c)->u != v) {
        change(c, (hap_val_t){.u = v});
    }
}

static void set_int(hap_serv_t *s, const char *uuid, int v)
{
    hap_char_t *c = hap_serv_get_char_by_uuid(s, uuid);
    if (c && hap_char_get_val(c)->i != v) {
        change(c, (hap_val_t){.i = v});
    }
}

static void set_bool(hap_serv_t *s, const char *uuid, bool v)
{
    hap_char_t *c = hap_serv_get_char_by_uuid(s, uuid);
    if (c && hap_char_get_val(c)->b != v) {
        change(c, (hap_val_t){.b = v});
    }
}

static void set_float(hap_serv_t *s, const char *uuid, float v)
{
    hap_char_t *c = hap_serv_get_char_by_uuid(s, uuid);
    if (c && fabsf(hap_char_get_val(c)->f - v) >= 0.01f) {
        change(c, (hap_val_t){.f = v});
    }
}

static int percent(uint8_t dim)
{
    const int p = (dim * 100 + 127) / 254;
    return p < 1 ? 1 : p;
}

static uint32_t white(uint16_t ct)
{
    return ct < CT_MIN ? CT_MIN : ct > CT_MAX ? CT_MAX : ct;
}

static float within(float v, float min, float max)
{
    return v < min ? min : v > max ? max : v;
}

// As the US EPA's index has its steps: 1 is the best, 5 the worst.
static uint8_t air(float pm25)
{
    return pm25 <= 12 ? 1 : pm25 <= 35 ? 2 : pm25 <= 55 ? 3 : pm25 <= 150 ? 4 : 5;
}

static void set_state(home_item_t *it, int i)
{
    const own_t *own = it->own;
    const home_part_t *p = &it->part[i];
    const zb_home_state_t *is = &p->state;
    hap_serv_t *s = own->part[i];
    switch (p->is.what) {
    case HM_LAMP:
        set_bool(s, HAP_CHAR_UUID_ON, is->on);
        if (is->dim) {
            set_int(s, HAP_CHAR_UUID_BRIGHTNESS, percent(is->dim));
        }
        if (is->mode == 2 && is->ct) {
            set_uint(s, HAP_CHAR_UUID_COLOR_TEMPERATURE, white(is->ct));
            // The Home app paints a lamp that has colours by these two, also while
            // it is white: about what that looks like.
            set_float(s, HAP_CHAR_UUID_HUE, 28);
            set_float(s, HAP_CHAR_UUID_SATURATION, (float)((white(is->ct) - CT_MIN) * 80 / (CT_MAX - CT_MIN)));
        } else if (is->mode != 2) {
            set_float(s, HAP_CHAR_UUID_HUE, roundf(is->hue * 360.0f / 254));
            set_float(s, HAP_CHAR_UUID_SATURATION, roundf(is->sat * 100.0f / 254));
        }
        break;
    case HM_SWITCH:
    case HM_OUTLET:
        set_bool(s, HAP_CHAR_UUID_ON, is->on);
        break;
    case HM_COVER: {
        const uint32_t at = (uint32_t)within(roundf(is->value), 0, 100);
        const bool moves = p->held && p->open >= 0;
        set_uint(s, HAP_CHAR_UUID_CURRENT_POSITION, at);
        set_uint(s, HAP_CHAR_UUID_TARGET_POSITION, moves ? (uint32_t)p->open : at);
        set_uint(s, HAP_CHAR_UUID_POSITION_STATE, !moves ? 2 : (uint32_t)p->open > at);
        break;
    }
    case HM_CONTACT:
        set_uint(s, HAP_CHAR_UUID_CONTACT_SENSOR_STATE, is->on);
        break;
    case HM_MOTION:
    case HM_VIBRATION:
        set_bool(s, HAP_CHAR_UUID_MOTION_DETECTED, is->on);
        break;
    case HM_LEAK:
        set_uint(s, HAP_CHAR_UUID_LEAK_DETECTED, is->on);
        break;
    case HM_SMOKE:
        set_uint(s, HAP_CHAR_UUID_SMOKE_DETECTED, is->on);
        break;
    case HM_CO:
        set_uint(s, HAP_CHAR_UUID_CARBON_MONOXIDE_DETECTED, is->on);
        break;
    case HM_TEMPERATURE:
        set_float(s, HAP_CHAR_UUID_CURRENT_TEMPERATURE, within(is->value, -100, 200));
        break;
    case HM_HUMIDITY:
        set_float(s, HAP_CHAR_UUID_CURRENT_RELATIVE_HUMIDITY, within(is->value, 0, 100));
        break;
    case HM_LUX:
        set_float(s, HAP_CHAR_UUID_CURRENT_AMBIENT_LIGHT_LEVEL, within(is->value, 0.0001f, 100000));
        break;
    case HM_CO2:
        set_float(s, HAP_CHAR_UUID_CARBON_DIOXIDE_LEVEL, within(is->value, 0, 100000));
        set_uint(s, HAP_CHAR_UUID_CARBON_DIOXIDE_DETECTED, is->value >= CO2_TOO_MUCH);
        break;
    case HM_PM25:
        set_float(s, HAP_CHAR_UUID_PM_2_5_DENSITY, within(is->value, 0, 1000));
        set_uint(s, HAP_CHAR_UUID_AIR_QUALITY, air(is->value));
        break;
    default:
        break;
    }
}

// Keeps what a device says and what somebody in the app writes apart.
static SemaphoreHandle_t s_write;

static void hk_state(home_item_t *it, int i)
{
    xSemaphoreTake(s_write, portMAX_DELAY);
    if (!home_held(&it->part[i])) {
        set_state(it, i);
    }
    xSemaphoreGive(s_write);
}

// Whether it answers is only looked at when somebody reads it.
static void hk_reach(home_item_t *it)
{
    hap_serv_t *s = ((const own_t *)it->own)->battery;
    if (s && it->battery >= 0) {
        set_uint(s, HAP_CHAR_UUID_BATTERY_LEVEL, (uint32_t)it->battery);
        set_uint(s, HAP_CHAR_UUID_STATUS_LOW_BATTERY, it->battery <= 15);
    }
}

// The same press twice is told twice: the SDK does so for this one.
static void hk_press(home_item_t *it, int i, int press)
{
    hap_char_t *c = hap_serv_get_char_by_uuid(((const own_t *)it->own)->part[i], HAP_CHAR_UUID_PROGRAMMABLE_SWITCH_EVENT);
    if (c) {
        change(c, (hap_val_t){.u = (uint32_t)press});
    }
}

// ---- What the Home app asks; in the SDK's tasks --------------------------------------

// A service knows which it is by this alone, since its item may be gone by then.
static void *mark_of(uint16_t aid, uint8_t ep, uint8_t what)
{
    return (void *)(uintptr_t)((uint32_t)aid << 16 | (uint32_t)ep << 8 | what);
}

static bool who_is(const void *mark, home_who_t *out)
{
    const uint32_t m = (uint32_t)(uintptr_t)mark;
    return home_who((uint16_t)(m >> 16), (uint8_t)(m >> 8), (uint8_t)m, out);
}

static int identify(hap_acc_t *a)
{
    (void)a;
    return HAP_SUCCESS;
}

static int on_read(hap_char_t *c, hap_status_t *status, void *mark, void *read_priv)
{
    (void)c;
    (void)read_priv;
    home_who_t who;
    // What a sensor hasn't said yet isn't 0 degrees, or no smoke.
    const bool ok = who_is(mark, &who) && who.there && (who.state.known || who.is.what <= HM_BUTTON);
    *status = ok ? HAP_STATUS_SUCCESS : HAP_STATUS_COMM_ERR; // "No Response"
    return ok ? HAP_SUCCESS : HAP_FAIL;
}

static int on_write(hap_write_data_t w[], int count, void *mark, void *write_priv)
{
    (void)write_priv;
    const uint32_t m = (uint32_t)(uintptr_t)mark;
    home_who_t who;
    const char *why = who_is(mark, &who) ? NULL : "no_device";
    zb_light_t want = ZB_LIGHT_NOTHING;
    int open = HOME_NO_COVER;
    for (int i = 0; i < count; i++) {
        const char *is = hap_char_get_type_uuid(w[i].hc);
        const hap_val_t *v = &w[i].val;
        if (!strcmp(is, HAP_CHAR_UUID_ON)) {
            want.on = v->b;
        } else if (!strcmp(is, HAP_CHAR_UUID_BRIGHTNESS)) {
            want.dim = (int16_t)((v->i * 254 + 50) / 100);
        } else if (!strcmp(is, HAP_CHAR_UUID_COLOR_TEMPERATURE)) {
            want.ct = (int16_t)v->u;
        } else if (!strcmp(is, HAP_CHAR_UUID_HUE)) {
            want.hue = (int16_t)roundf(v->f * 254 / 360);
        } else if (!strcmp(is, HAP_CHAR_UUID_SATURATION)) {
            want.sat = (int16_t)roundf(v->f * 254 / 100);
        } else if (!strcmp(is, HAP_CHAR_UUID_TARGET_POSITION)) {
            open = (int)v->u;
        } else if (!strcmp(is, HAP_CHAR_UUID_HOLD_POSITION) && v->b) {
            open = ZB_HOME_STOP;
        }
    }
    if (!why) {
        if (want.hue >= 0 || want.sat >= 0) { // one of them goes with the other as it is
            want.hue = want.hue >= 0 ? want.hue : who.state.hue;
            want.sat = want.sat >= 0 ? want.sat : who.state.sat;
            want.ct = -1;
        }
        if (!want.dim) {
            want.dim = -1;
            want.on = 0;
        }
        if (open != HOME_NO_COVER) {
            home_wants((uint16_t)(m >> 16), who.is.ep, who.is.what, &want, open);
            why = nb_bridge_home_cover(who.ieee, who.is.ep, open);
        } else if (want.on >= 0 || want.dim >= 0 || want.ct >= 0 || want.hue >= 0) {
            home_wants((uint16_t)(m >> 16), who.is.ep, who.is.what, &want, open);
            why = nb_bridge_home_light(who.ieee, who.is.ep, &want);
        }
        if (why) {
            ESP_LOGW(TAG, "%s/%u didn't get what the Home app asked for: %s", who.ieee, who.is.ep, why);
        }
    }
    xSemaphoreTake(s_write, portMAX_DELAY);
    for (int i = 0; i < count; i++) {
        if (!why) {
            hap_char_update_val(w[i].hc, &w[i].val);
        }
        *w[i].status = why ? HAP_STATUS_COMM_ERR : HAP_STATUS_SUCCESS;
    }
    xSemaphoreGive(s_write);
    return why ? HAP_FAIL : HAP_SUCCESS;
}

// ---- Accessories -----------------------------------------------------------------------

// Every service has 16 numbers of its own, its characteristics those after it in
// the order they are made. 1 to 15 are the accessory's information, by the SDK.
static int32_t number_of(uint8_t ep, uint8_t what)
{
    return 1024 + (ep * 32 + what) * 16;
}

// The SDK stops in an endless loop on a service or characteristic that there was no
// memory for, so none of these may be handed on.
static bool with(hap_serv_t *s, hap_char_t *c)
{
    return c && hap_serv_add_char(s, c) == HAP_SUCCESS;
}

static bool finish(hap_acc_t *acc, hap_serv_t *s, uint8_t ep, uint8_t what, uint16_t aid, const char *name)
{
    bool ok = with(s, hap_char_name_create((char *)name));
    // The Home app goes by this one where an accessory has several services.
    ok = ok && with(s, hap_char_string_create(UUID_CONFIGURED_NAME, HAP_CHAR_PERM_PR | HAP_CHAR_PERM_PW | HAP_CHAR_PERM_EV, (char *)name));
    if (!ok) {
        hap_serv_delete(s);
        return false;
    }
    // Adding it counts through the accessory's services, and ours are to stay who they
    // are when another key is shown or isn't. So these come after it.
    hap_acc_add_serv(acc, s);
    int32_t iid = number_of(ep, what);
    hap_serv_set_iid(s, iid);
    for (hap_char_t *c = hap_serv_get_first_char(s); c; c = hap_char_get_next(c)) {
        hap_char_set_iid(c, ++iid);
    }
    hap_serv_set_priv(s, mark_of(aid, ep, what));
    return true;
}

static hap_serv_t *lamp(uint8_t flags)
{
    hap_serv_t *s = hap_serv_lightbulb_create(false);
    bool ok = s && with(s, hap_char_brightness_create(100));
    if (ok && flags & HM_WHITE) {
        hap_char_t *c = hap_char_color_temperature_create(250);
        if (c) {
            hap_char_int_set_constraints(c, CT_MIN, CT_MAX, 1);
        }
        ok = with(s, c);
    }
    if (ok && flags & HM_COLOUR) {
        ok = with(s, hap_char_hue_create(0)) && with(s, hap_char_saturation_create(0));
    }
    if (s && !ok) {
        hap_serv_delete(s);
    }
    return ok ? s : NULL;
}

static hap_serv_t *button(uint8_t ep, bool several, hap_serv_t *label)
{
    hap_serv_t *s = hap_serv_stateless_programmable_switch_create(0);
    if (s && several) {
        if (!with(s, hap_char_service_label_index_create(ep))) {
            hap_serv_delete(s);
            return NULL;
        }
        hap_serv_link_serv(s, label);
    }
    return s;
}

static hap_serv_t *service(const zb_home_part_t *p, bool several, hap_serv_t *label)
{
    hap_serv_t *s = NULL;
    switch (p->what) {
    case HM_LAMP:
        return lamp(p->flags);
    case HM_SWITCH:
        return hap_serv_switch_create(false);
    case HM_OUTLET:
        return hap_serv_outlet_create(false, true);
    case HM_COVER:
        s = hap_serv_window_covering_create(0, 0, 2);
        if (s && !with(s, hap_char_hold_position_create(false))) {
            hap_serv_delete(s);
            s = NULL;
        }
        return s;
    case HM_BUTTON:
        return button(p->ep, several, label);
    case HM_CONTACT:
        return hap_serv_contact_sensor_create(0);
    case HM_MOTION:
    case HM_VIBRATION:
        return hap_serv_motion_sensor_create(false);
    case HM_LEAK:
        return hap_serv_leak_sensor_create(0);
    case HM_SMOKE:
        return hap_serv_smoke_sensor_create(0);
    case HM_CO:
        return hap_serv_carbon_monoxide_sensor_create(0);
    case HM_TEMPERATURE:
        s = hap_serv_temperature_sensor_create(0);
        if (s) { // 0 to 100 by itself, and a freezer is colder
            hap_char_float_set_constraints(hap_serv_get_char_by_uuid(s, HAP_CHAR_UUID_CURRENT_TEMPERATURE), -100, 200, 0.1f);
        }
        return s;
    case HM_HUMIDITY:
        return hap_serv_humidity_sensor_create(0);
    case HM_LUX:
        return hap_serv_light_sensor_create(1);
    case HM_CO2:
        s = hap_serv_carbon_dioxide_sensor_create(0);
        if (s && !with(s, hap_char_carbon_dioxide_level_create(0))) {
            hap_serv_delete(s);
            s = NULL;
        }
        return s;
    case HM_PM25:
        s = hap_serv_air_quality_sensor_create(1);
        if (s && !with(s, hap_char_pm_2_5_density_create(0))) {
            hap_serv_delete(s);
            s = NULL;
        }
        return s;
    default:
        return NULL;
    }
}

static char *version(void)
{
    static char v[16]; // numbers alone: "0.17.0" of "0.17.0-beta.1"
    snprintf(v, sizeof(v), "%.*s", (int)strcspn(nb_ota_version(), "-+"), nb_ota_version());
    return v;
}

static own_t *build(const home_item_t *it, const nb_bridge_home_t *d)
{
    own_t *own = home_alloc(sizeof(*own) + it->n * sizeof(own->part[0]));
    if (!own) {
        return NULL;
    }
    char name[65], serial[19];
    home_name(d, name, sizeof(name));
    snprintf(serial, sizeof(serial), "0x%s", d->ieee);
    hap_acc_cfg_t cfg = {.name = name, .manufacturer = (char *)(d->manuf[0] ? d->manuf : "NamiBridge32"),
                         .model = (char *)(d->model[0] ? d->model : "Device"), .serial_num = serial, .fw_rev = version(), .hw_rev = NULL,
                         .pv = "1.1.0", .cid = HAP_CID_BRIDGE, .identify_routine = identify};
    own->acc = hap_acc_create(&cfg);
    int buttons = 0;
    for (int i = 0; i < it->n; i++) {
        buttons += it->part[i].is.what == HM_BUTTON;
    }
    bool ok = own->acc;
    hap_serv_t *label = NULL;
    if (ok && buttons > 1) {
        label = hap_serv_service_label_create(1);
        ok = label && finish(own->acc, label, 0, WHAT_LABEL, it->aid, name);
    }
    for (int i = 0; ok && i < it->n; i++) {
        const zb_home_part_t *p = &it->part[i].is;
        char part[65];
        home_part_name(d, it->part[i].of, part, sizeof(part));
        hap_serv_t *s = service(p, buttons > 1, label);
        ok = s && finish(own->acc, s, p->ep, p->what, it->aid, part);
        if (ok) {
            hap_serv_set_read_cb(s, on_read);
            hap_serv_set_write_cb(s, on_write);
            own->part[i] = s;
        }
    }
    if (ok && it->battery != -2) {
        hap_serv_t *s = hap_serv_battery_service_create(100, 2, 0);
        ok = s && finish(own->acc, s, 0, WHAT_BATTERY, it->aid, name);
        own->battery = ok ? s : NULL;
    }
    if (!ok) {
        if (own->acc) {
            hap_acc_delete(own->acc);
        }
        free(own);
        return NULL;
    }
    return own;
}

// The SDK's server may still be about to send a value of one that is gone. So it is
// kept for a while, and then freed by the task of that server itself.
static void free_it(void *acc)
{
    hap_acc_delete(acc);
}

static bool free_now(hap_acc_t *acc)
{
    httpd_handle_t *server = hap_platform_httpd_get_handle();
    return server && *server && httpd_queue_work(*server, free_it, acc) == ESP_OK;
}

static void free_later(own_t *own)
{
    hap_remove_bridged_accessory(own->acc);
    int at = 0;
    for (int i = 0; i < DEAD && s_dead[at].acc; i++) {
        at = !s_dead[i].acc || now_ms() - s_dead[i].ms > now_ms() - s_dead[at].ms ? i : at;
    }
    if (s_dead[at].acc && !free_now(s_dead[at].acc)) {
        ESP_LOGW(TAG, "The memory of an accessory is lost"); // and not used after it was freed
    }
    s_dead[at].acc = own->acc;
    s_dead[at].ms = now_ms();
    free(own);
}

static bool hk_add(home_item_t *it, const nb_bridge_home_t *d, home_item_t *old)
{
    own_t *own = build(it, d); // first: a home that finds one gone forgets its room
    if (!own) {
        return false;
    }
    if (old) {
        free_later(old->own);
    }
    it->own = own;
    hk_reach(it);
    hap_add_bridged_accessory(own->acc, it->aid);
    return true;
}

static void hk_drop(home_item_t *it)
{
    free_later(it->own);
}

// ---- All of it --------------------------------------------------------------------------

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (id == HAP_EVENT_PAIRING_MODE_TIMED_OUT) {
        s_shut = true;
        ESP_LOGI(TAG, "Nobody paired within 10 minutes; showing the code opens it again");
    }
}

// What changes waits in a queue until the other apps and hubs are told, and the SDK
// drops what finds no room: of a scene for 44 lamps they heard of 16. The one number
// of its settings is the length of that queue, read by hap_start(), and how many go
// into one message, read at each, which has room for no more than these.
#define NEWS_WAITING 255
#define NEWS_AT_ONCE 16

static const char *hk_start(void)
{
    if (!codes()) {
        return "storage"; // or the code would be another one after the next start
    }
    s_write = xSemaphoreCreateMutex();
    if (!s_write) {
        return "memory";
    }
    hap_cfg_t cfg;
    hap_get_config(&cfg);
    cfg.unique_param = UNIQUE_NONE;
    cfg.max_event_notif_chars = NEWS_WAITING;
    cfg.task_stack_size = 6144;
    cfg.disable_config_num_update = true; // once for all that changes: hk_settle()
    hap_set_config(&cfg);
    if (hap_init(HAP_TRANSPORT_WIFI) != HAP_SUCCESS) {
        return "memory";
    }
    uint8_t mac[6];
    char serial[13];
    nb_net_base_mac(mac);
    snprintf(serial, sizeof(serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    hap_acc_cfg_t me = {.name = (char *)nb_net_display_name(), .manufacturer = "NamiBridge32", .model = "NamiBridge32",
                        .serial_num = serial, .fw_rev = version(), .hw_rev = NULL, .pv = "1.1.0", .cid = HAP_CID_BRIDGE,
                        .identify_routine = identify};
    hap_acc_t *acc = hap_acc_create(&me);
    if (!acc) {
        return "memory";
    }
    hap_add_accessory(acc);
    return NULL;
}

static const char *hk_open(void)
{
    hap_set_setup_code(s_code);
    hap_set_setup_id(s_id);
    if (hap_start() != HAP_SUCCESS) {
        return "memory";
    }
    hap_cfg_t cfg;
    hap_get_config(&cfg);
    cfg.max_event_notif_chars = NEWS_AT_ONCE;
    hap_set_config(&cfg);
    esp_event_handler_register(HAP_EVENT, HAP_EVENT_PAIRING_MODE_TIMED_OUT, on_event, NULL);
    s_open = true;
    nb_net_mdns_refresh(); // the SDK has just given the bridge a name of its own
    s_again = 3;
    return NULL;
}

static void hk_settle(void)
{
    hap_update_config_number();
}

static void hk_tick(void)
{
    if (s_again && !--s_again) {
        nb_net_mdns_refresh();
    }
    for (int i = 0; i < DEAD; i++) {
        if (s_dead[i].acc && now_ms() - s_dead[i].ms >= HOLD_MS && free_now(s_dead[i].acc)) {
            s_dead[i].acc = NULL;
        }
    }
}

static int hk_paired(void)
{
    return hap_get_paired_controller_count();
}

static void hk_pairing(cJSON *o)
{
    cJSON_AddStringToObject(o, "code", s_code);
    char *uri = esp_hap_get_setup_payload(s_code, s_id, false, HAP_CID_BRIDGE);
    if (uri) {
        cJSON_AddStringToObject(o, "uri", uri);
        free(uri);
    }
    if (s_shut && !hk_paired()) {
        s_shut = false;
        hap_pair_setup_re_enable();
    }
}

// Who is paired is the business of the Home app, which HomeKit gives no list of. All
// at once the bridge forgets its own identity as well, and the SDK restarts it some
// two seconds from now: nobody else may, or nothing is forgotten yet.
static const char *hk_unpair(int id, int *removed, bool *restart)
{
    if (id >= 0) {
        return "not_supported";
    }
    *removed = hk_paired();
    nb_sys_set_restart_reason("restart");
    nb_bridge_save();
    *restart = hap_reset_pairings() == HAP_SUCCESS;
    return *restart ? NULL : "memory";
}

const home_app_t home_homekit = {
    .id = "homekit", .app = ZB_HOMEKIT, .max = SHOWN_MAX, .start = hk_start, .open = hk_open, .add = hk_add, .drop = hk_drop,
    .state = hk_state, .reach = hk_reach, .press = hk_press, .settle = hk_settle, .tick = hk_tick, .pairing = hk_pairing,
    .paired = hk_paired, .unpair = hk_unpair,
};

#endif
