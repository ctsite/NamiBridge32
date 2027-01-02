// SPDX-License-Identifier: GPL-3.0-or-later
#include "zb_keys.h"

#include <string.h>

const cJSON *zb_ep_value(const zb_ep_t *e, const char *attr)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(e->values, attr);
    return cJSON_IsNumber(v) || cJSON_IsBool(v) ? v : NULL;
}

double zb_ep_number(const zb_ep_t *e, const char *attr)
{
    const cJSON *v = zb_ep_value(e, attr);
    return !v ? -1 : cJSON_IsBool(v) ? cJSON_IsTrue(v) : v->valuedouble;
}

bool zb_key_colours(const zb_ep_t *e)
{
    return zb_ep_has(e, 0x0300, false) && e->device != 268 && e->device != 544 &&
           !(zb_ep_value(e, "CT") && !zb_ep_value(e, "Sat") && zb_ep_number(e, "X") <= 0);
}

zb_key_t zb_key_of(const char *kind, const zb_ep_t *e)
{
    const bool on_off = zb_ep_has(e, 6, false);
    if (e->id > 240) {
        return ZB_KEY_NONE;
    }
    if (!strcmp(kind, "remote")) {
        return on_off || zb_ep_has(e, 6, true) || zb_ep_has(e, 5, true) || zb_ep_has(e, 18, false) || zb_ep_has(e, 1, false)
                   ? ZB_KEY_BUTTON : ZB_KEY_NONE;
    }
    if (!strcmp(kind, "curtain")) {
        return zb_ep_has(e, 0x0102, false) ? ZB_KEY_COVER : ZB_KEY_NONE;
    }
    return !on_off ? ZB_KEY_NONE
         : zb_ep_has(e, 8, false) || zb_ep_has(e, 0x0300, false) ? ZB_KEY_LAMP
         : !strcmp(kind, "plug") ? ZB_KEY_OUTLET : ZB_KEY_SWITCH;
}

bool zb_key_both(const zb_dev_t *d, uint8_t ep)
{
    static const char *const TWO[] = {"lumi.remote.b286", "lumi.remote.b28ac", "lumi.remote.acn004", "lumi.sensor_86sw2"};
    for (size_t i = 0; ep == 3 && i < sizeof(TWO) / sizeof(TWO[0]); i++) {
        if (!strncmp(d->model, TWO[i], strlen(TWO[i]))) {
            return true;
        }
    }
    return false;
}

static const char *send(const zb_target_t *t, const char *cmd, int32_t a, int32_t b, int n)
{
    const uint32_t v[3] = {(uint32_t)a, (uint32_t)b};
    return zb_net_command(t, cmd, v, n);
}

const char *zb_light_tell(const zb_target_t *t, const zb_light_t *want)
{
    const char *why = NULL;
    if (want->on == 0) {
        return send(t, "Power", 0, 0, 1);
    }
    const bool hs = want->hue >= 0 && want->sat >= 0, xy = want->x >= 0 && want->y >= 0;
    const bool tint = want->ct >= 0 || hs || xy;
    if (want->on == 1) {
        const cJSON *on = zb_dev_value(t->dev, t->ep, "Power");
        // Cut off by a wall switch it gets its power first: of the rest the bridge
        // only makes a note.
        const bool cut = zb_net_routed(t);
        if (cut || (want->dim < 0 && (!tint || !cJSON_IsNumber(on) || on->valuedouble != 1))) {
            why = send(t, "Power", 1, 0, 1);
        }
    }
    if (!why && want->dim >= 0) {
        why = send(t, "Dimmer", want->dim, 0, 1);
    }
    if (why || !tint) {
        return why;
    }
    return want->ct >= 0 ? send(t, "CT", want->ct, 0, 1) : hs ? send(t, "HueSat", want->hue, want->sat, 2)
                         : send(t, "Color", want->x, want->y, 2);
}
