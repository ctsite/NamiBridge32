// SPDX-License-Identifier: GPL-3.0-or-later
//
// What another network's devices are called (near_names.c): Tasmota's answers
// taken apart and kept as text, and when it is time to ask again.

#include "../../components/nb_bridge/src/near_names.c"

#include "check.h"

static const uint8_t EXT[8] = {1, 2, 3, 4, 5, 6, 7, 8}, ME[8] = {0xEF, 0xBE, 0xAD, 0xDE, 0, 0x4B, 0x12, 0};

static char *text_of(const char *json, near_names_t *h, const char **why)
{
    cJSON *o = cJSON_Parse(json);
    memset(h, 0, sizeof(*h));
    memcpy(h->ext, EXT, 8);
    h->utc = 1800000000;
    strcpy(h->host, "192.0.2.7");
    char *t = near_names_text(o, h, why);
    cJSON_Delete(o);
    return t;
}

static void list(void)
{
    near_names_t h, r;
    const char *why;
    char n[ZB_NAME_MAX + 1], tiny[3];
    char *t = text_of("{\"ZbStatus1\":[{\"Device\":\"0x1A02\",\"Name\":\"Hall \\\"lamp\\\" 走廊\"},{\"Device\":\"0x00FF\"},{\"Device\":\"0x1a0b\",\"Name\":\"b\"},"
                      "{\"Device\":\"0x1A0C\",\"Name\":\"two\\nlines\"},{\"Device\":\"lamp\",\"Name\":\"x\"},{\"Name\":\"y\"},7,{\"Device\":\"0x12345\"}]}", &h, &why);
    CHECK(t && !why && h.count == 4 && h.named == 2);
    CHECK(near_names_find(t, 0x1A02, n, sizeof(n)) && !strcmp(n, "Hall \"lamp\" 走廊"));
    CHECK(near_names_find(t, 0x1A0B, n, sizeof(n)) && !strcmp(n, "b"));
    CHECK(near_names_find(t, 0x00FF, n, sizeof(n)) && !n[0]);
    CHECK(near_names_find(t, 0x1A0C, n, sizeof(n)) && !n[0]); // no name that would be a line of its own
    CHECK(!near_names_find(t, 0x1A03, n, sizeof(n)) && !n[0]);
    CHECK(near_names_find(t, 0x1A02, tiny, sizeof(tiny)) && !tiny[0]); // no half of one
    CHECK(near_names_read(t, &r) && !memcmp(r.ext, EXT, 8) && r.utc == 1800000000 && !strcmp(r.host, "192.0.2.7") && r.count == 4 && r.named == 2);
    // A file that was cut off anywhere never reads beyond its end.
    for (size_t i = 0; i <= strlen(t); i++) {
        char *cut = strndup(t, i);
        const bool is = near_names_read(cut, &r);
        CHECK(is == (i > strcspn(t, "\n")) && r.count <= 4);
        near_names_find(cut, 0x1A0C, n, sizeof(n));
        free(cut);
    }
    free(t);
    t = text_of("{\"ZbStatus1\":[]}", &h, &why);
    CHECK(t && !h.count && near_names_read(t, &r) && !near_names_find(t, 0, n, sizeof(n)));
    free(t);
    CHECK(!text_of("{\"Command\":\"Unknown\"}", &h, &why) && !strcmp(why, "not_tasmota"));
    CHECK(!text_of("[]", &h, &why) && !text_of("x", &h, &why) && !near_names_read(NULL, &r) && !near_names_find(NULL, 1, n, sizeof(n)));
    CHECK(!near_names_read("{\"a\":1}\n", &r) && !r.host[0]);
}

static void many(void)
{
    near_names_t h, r;
    const char *why;
    char n[ZB_NAME_MAX + 1], d[8], name[ZB_NAME_MAX + 40];
    cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "ZbStatus1");
    for (int i = 0; i < 2 * NEAR_DEVICES; i++) {
        cJSON *x = cJSON_CreateObject();
        snprintf(d, sizeof(d), "0x%04X", 0x100 + i);
        memset(name, 'a' + i % 26, sizeof(name));
        name[i % 3 ? ZB_NAME_MAX : ZB_NAME_MAX + 30] = 0; // every third is too long for a name
        cJSON_AddStringToObject(x, "Device", d);
        cJSON_AddStringToObject(x, "Name", name);
        cJSON_AddItemToArray(a, x);
    }
    memset(&h, 0, sizeof(h));
    memset(h.host, 'h', sizeof(h.host) - 1);
    memcpy(h.ext, EXT, 8);
    char *t = near_names_text(o, &h, &why);
    CHECK(t && h.count == NEAR_DEVICES && near_names_read(t, &r) && r.count == h.count && r.named == h.named && h.named < h.count && strlen(r.host) == sizeof(r.host) - 1);
    CHECK(near_names_find(t, 0x101, n, sizeof(n)) && strlen(n) == ZB_NAME_MAX && near_names_find(t, 0x100, n, sizeof(n)) && !n[0]);
    free(t);
    cJSON_Delete(o);
}

// What is no device takes its place in the list as well, or what comes behind
// it finds no room in the text.
static void junk(void)
{
    near_names_t h, r;
    const char *why;
    char name[ZB_NAME_MAX + 1], d[8];
    memset(name, 'n', ZB_NAME_MAX);
    name[ZB_NAME_MAX] = 0;
    for (int first = 0; first <= NEAR_DEVICES + 1; first += first < NEAR_DEVICES - 1 ? NEAR_DEVICES - 1 : 1) {
        cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "ZbStatus1");
        for (int i = 0; i < first + NEAR_DEVICES; i++) {
            cJSON *x = i < first ? cJSON_CreateNumber(7) : cJSON_CreateObject();
            if (i >= first) {
                snprintf(d, sizeof(d), "0x%04X", i);
                cJSON_AddStringToObject(x, "Device", d);
                cJSON_AddStringToObject(x, "Name", name);
            }
            cJSON_AddItemToArray(a, x);
        }
        memset(&h, 0, sizeof(h));
        memset(h.host, 'h', sizeof(h.host) - 1);
        char *t = near_names_text(o, &h, &why);
        CHECK(t && strlen(t) < NEAR_TEXT && h.count == (first < NEAR_DEVICES ? NEAR_DEVICES - first : 0) && near_names_read(t, &r) && r.count == h.count);
        free(t);
        cJSON_Delete(o);
    }
}

static bool is(const char *json)
{
    cJSON *o = cJSON_Parse(json);
    const bool yes = near_names_is(o, ME);
    cJSON_Delete(o);
    return yes;
}

static void who(void)
{
    CHECK(is("{\"ZbStatus2\":[{\"Device\":\"0x3A7C\",\"IEEEAddr\":\"0x00124B00DEADBEEF\"}]}"));
    CHECK(!is("{\"ZbStatus2\":[{\"Device\":\"0x3A7C\",\"IEEEAddr\":\"0x00124B00DEADBEEE\"}]}"));
    CHECK(!is("{\"ZbStatus2\":\"Unknown device\"}") && !is("{\"ZbStatus2\":[{\"Device\":\"0x3A7C\"}]}") && !is("{\"ZbStatus2\":[]}") && !is("{}") && !is("3"));
    uint8_t p[64];
    const size_t n = near_names_question(p, sizeof(p));
    CHECK(n == 34 && !near_names_question(p, 20) && !near_names_answers(p, n)); // our own question is no answer
    p[2] = 0x84;
    CHECK(!near_names_answers(p, n));   // one without an answer in it
    p[7] = 1;
    CHECK(near_names_answers(p, n) && !near_names_answers(p, 12));
    p[3] = 3;
    CHECK(!near_names_answers(p, n));   // "no such name"
    p[3] = 0;
    p[1]++;
    CHECK(!near_names_answers(p, n));
}

static bool due(bool have, uint32_t age, bool strange, int failed, uint32_t ago, bool known, bool locked)
{
    const near_names_when_t w = {.have = have, .locked = locked, .strange = strange, .age_s = age, .failed = failed, .failed_s = ago, .known = known};
    return near_names_due(&w);
}

static void when(void)
{
    CHECK(due(false, UINT32_MAX, false, 0, 0, false, false) && due(true, UINT32_MAX, false, 0, 0, true, false));
    CHECK(!due(true, 3599, false, 0, 0, true, false) && due(true, 3600, false, 0, 0, true, false));
    CHECK(!due(true, 599, true, 0, 0, true, false) && due(true, 600, true, 0, 0, true, false));
    CHECK(!due(false, 0, false, 1, 59, false, false) && due(false, 0, false, 1, 60, false, false) && due(false, 0, false, 2, 60, false, false));
    CHECK(!due(false, 0, false, 3, 600, false, false) && !due(false, 0, false, 9, UINT32_MAX, false, false)); // the whole home, no more by itself
    CHECK(due(false, 0, false, 2, 60, true, false) && !due(false, 0, false, 3, 599, true, false) && due(false, 0, false, 3, 600, true, false) && !due(true, 100, false, 9, 600, true, false));
    CHECK(!due(false, UINT32_MAX, true, 0, 0, true, true));
}

// Any answer, spoiled.
static void anything_told(void)
{
    static const char GOOD[] = "{\"ZbStatus1\":[{\"Device\":\"0x1A02\",\"Name\":\"Hall\"},{\"Device\":\"0x00FF\"},{\"Device\":\"0x1A0B\",\"Name\":\"b\"}],\"ZbStatus2\":[{\"IEEEAddr\":\"0x00124B00DEADBEEF\"}]}";
    near_names_t h, r;
    const char *why;
    char n[ZB_NAME_MAX + 1];
    for (int i = 0; i < 20000; i++) {
        char b[sizeof(GOOD)];
        memcpy(b, GOOD, sizeof(GOOD));
        for (int k = rand() % 4; k >= 0; k--) {
            b[(size_t)rand() % (sizeof(GOOD) - 1)] = (char)(1 + rand() % 255);
        }
        char *t = text_of(b, &h, &why);
        CHECK(!t == (why != NULL));
        if (t) {
            CHECK(near_names_read(t, &r) && r.count == h.count && r.named == h.named);
            near_names_find(t, 0x1A02, n, sizeof(n));
            t[(size_t)rand() % strlen(t)] = (char)(1 + rand() % 255);
            near_names_read(t, &r);
            near_names_find(t, 0x1A0B, n, sizeof(n));
            free(t);
        }
        is(b);
    }
}

int main(void)
{
    list();
    many();
    junk();
    who();
    when();
    anything_told();
    return report("test_near_names");
}
