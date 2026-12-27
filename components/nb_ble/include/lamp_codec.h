// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lamps of the LampSmart Pro family (sold as Zhi Guang PRO): what their app
// sends in Bluetooth advertisements, written and read. The lamps never
// answer. Plain C, for the host tests.
//
// By way of LampSmartBridge32 from NicoIIT/ha-ble-adv, codecs/fanlamp.py
// (MIT; the notice is in THIRD_PARTY_NOTICES.md).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LAMP_ADV_MAX 31
#define LAMP_ADV_MS 30          // between two advertisements, as the app does it

// The four encodings, in the order to try them. Stored by number.
typedef enum { LAMP_V3, LAMP_V2, LAMP_V1, LAMP_VI1, LAMP_KINDS } lamp_kind_t;

typedef enum { LAMP_NONE, LAMP_PAIR, LAMP_ON, LAMP_OFF, LAMP_LEVELS, LAMP_NIGHT } lamp_op_t;

typedef struct {
    lamp_op_t op;
    uint8_t cold, warm;         // of LAMP_LEVELS, 0..255
} lamp_light_t;

// Who sends: the app, a remote or this bridge. A lamp obeys the ids it was
// paired with.
typedef struct {
    uint8_t kind;               // lamp_kind_t
    uint8_t index;
    uint8_t tx;                 // counts commands, 0..124
    uint32_t id;
} lamp_sender_t;

// The complete advertising data; its length.
size_t lamp_encode(uint8_t out[LAMP_ADV_MAX], const lamp_sender_t *from, const lamp_light_t *light);
// False for anything that isn't of this family. A command that says nothing
// about the light is LAMP_NONE.
bool lamp_decode(const uint8_t *adv, size_t len, lamp_sender_t *from, lamp_light_t *light);
// The same sender, whatever its counter. V1 carries fewer bits of the id.
bool lamp_same(const lamp_sender_t *a, const lamp_sender_t *b);

// A lamp has no command for brightness or warmth, only for its two channels.
// Here they are as Zigbee has them: 1..254, and mireds within the range of
// these lamps.
#define LAMP_CT_MIN 154         // 6500 K
#define LAMP_CT_MAX 370         // 2700 K
void lamp_levels(lamp_light_t *out, uint8_t dimmer, uint16_t ct);
void lamp_from_levels(const lamp_light_t *in, uint8_t *dimmer, uint16_t *ct);
