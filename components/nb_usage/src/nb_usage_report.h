// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a usage report holds and when one is due. No ESP-IDF headers here, so
// test/host/ covers all of it (docs/usage-statistics.md).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nb_starts.h"

#define USAGE_SCHEMA 1
#define USAGE_MODELS_MAX 48     // with the two events for the bridge, what Analytics takes in two requests
#define USAGE_COUNT_MAX 999
#define USAGE_HOURS_MAX 99999
#define USAGE_BODY_MAX 8192     // what the relay takes
#define USAGE_ID_LEN 24         // two numbers of up to 10 digits and a dot
#define USAGE_VERSION_LEN 32
#define USAGE_NAME_LEN 33

typedef enum {
    USAGE_NONE = 0,
    USAGE_FIRST,                // right after somebody chose to share
    USAGE_DAILY,
    USAGE_UPDATE,               // another version runs than in the last report
} usage_kind_t;

// ---- The report -------------------------------------------------------------

typedef struct {
    const char *via;            // "zigbee", "bluetooth" or "wifi"
    const char *kind;           // zb_dev_kind()
    char maker[USAGE_NAME_LEN], model[USAGE_NAME_LEN]; // "" where the report says null
    int devices;
} usage_model_t;

typedef struct {
    const char *id;             // "" when there is none: shown as null, never sent
    const char *firmware;       // as usage_version() gives it
    const char *updated_from;   // USAGE_UPDATE only
    const char *board, *channel, *layout, *network, *zigbee;
    const char *radio;          // its firmware as the bridge names it, "" when unknown
    bool official;              // the running image has the project's signature
    bool psram, bluetooth, mqtt;
    int64_t uptime_s;
    nb_starts_t starts;         // since the last report that told them
    int triggers, links, groups, circuits;
    int devices;
    int n_models;
    usage_model_t models[USAGE_MODELS_MAX];
} usage_report_t;

// Counts one device. Of a Zigbee device the maker and the model are taken as it
// told them itself, as far as usage_name() lets them through; of others nothing.
void usage_add_device(usage_report_t *r, const char *via, const char *kind, const char *maker, const char *model);

// A maker's or a model's name: "unknown" for an empty one, and "other" for one
// with characters they don't have, or with what could be a device's address:
// whoever builds a device can write anything there.
void usage_name(const char *told, char out[USAGE_NAME_LEN]);

// The report as the relay takes it, to be freed; the models are sorted here.
// NULL without memory.
char *usage_report_text(usage_report_t *r, usage_kind_t kind);

// The version as a report gives it: 1.2.3 or 1.2.3-beta.4. Whatever a build of
// one's own adds to that is left out, since it may say whose it is; "0.0.0"
// when it doesn't begin like one.
void usage_version(const char *version, char out[USAGE_VERSION_LEN]);

// The random number a report carries, from two random values.
void usage_make_id(uint32_t a, uint32_t b, char out[USAGE_ID_LEN]);

// ---- When --------------------------------------------------------------------

#define USAGE_MAX_FAILURES 3    // connections that failed, per day

typedef struct {
    bool share;
    bool ready;                 // online, no self-test and no update running
    const char *version;        // this image's
    const char *sent_version;   // in the last report, "" when there was none
    int64_t sent_at;            // Unix time of the last first or daily report, 0 = not known
    int64_t sent_uptime_s;      // its uptime when this start sent it, -1 = none since the start
    int64_t now;                // Unix time, 0 while the clock isn't set
    int64_t uptime_s;
    int failures;               // since the day began
    bool refused;               // the relay refused a report today
} usage_when_t;

usage_kind_t usage_due(const usage_when_t *w);

// The day a report counts for; failures are counted per day too. Without a
// clock, days since the start, below zero so that they never match a date.
int64_t usage_day(int64_t now, int64_t uptime_s);

typedef enum {
    USAGE_SENT = 0,
    USAGE_REFUSED,              // something is wrong with the report: not again today
    USAGE_FAILED,               // try again at the next check
} usage_result_t;

// status: the HTTP status, 0 without an answer.
usage_result_t usage_result(int status);

// The host of an address, for the page; "" when there is none.
void usage_host(const char *url, char *out, size_t len);

// Whether a yes given for this host covers reports to this address. It does for
// that host alone, whatever the port and the path.
bool usage_covers(const char *agreed, const char *url);
