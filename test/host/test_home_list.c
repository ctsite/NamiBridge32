// SPDX-License-Identifier: GPL-3.0-or-later
//
// What is shown in a smart home's app, and that no device ever gets a number
// another one has had.

#include "check.h"
#include "home_list.h"
#include "odd.h"

static int room = -1;           // allocations until there is no memory; -1: never
static void *some(size_t n)
{
    if (!room) {
        return NULL;
    }
    room -= room > 0;
    return malloc(n);
}

static const char *A = "00124B0000000001", *B = "00124B0000000002", *C = "00124B0000000003";

static const char *put(home_list_t *l, const char *json)
{
    cJSON *o = cJSON_Parse(json);
    const char *why = home_list_put(l, o);
    cJSON_Delete(o);
    return why ? why : "ok";
}

static const char *shown(const home_list_t *l)
{
    static char text[400];
    cJSON *o = cJSON_CreateObject();
    home_list_json(l, o);
    cJSON_PrintPreallocated(o, text, sizeof(text), false);
    cJSON_Delete(o);
    return text;
}

static void again(home_list_t *l, uint32_t aid, uint32_t ep)
{
    char *text = home_list_text(l);
    home_list_free(l);
    CHECK(home_list_load(l, text, aid, ep));
    cJSON_free(text);
}

static void numbers(void)
{
    home_list_t l;
    CHECK(home_list_load(&l, NULL, 0, 0));
    CHECK(!home_list_aid(&l, A) && !home_list_ep(&l, A, 1, 2)); // nobody decided about it
    CHECK(home_list_know(&l, A, false) && home_list_know(&l, B, true));
    CHECK(home_list_aid(&l, A) == 2 && home_list_aid(&l, B) == 3 && home_list_aid(&l, A) == 2);
    CHECK(home_list_ep(&l, A, 1, 2) == 2 && home_list_ep(&l, A, 2, 2) == 3 && home_list_ep(&l, A, 1, 12) == 4);
    CHECK(home_list_ep(&l, A, 2, 2) == 3 && home_list_ep_had(&l, A, 1, 12) == 4 && !home_list_ep_had(&l, B, 1, 2));
    CHECK(l.changed);
    again(&l, 0, 0);
    CHECK(!l.changed);
    CHECK(home_list_aid(&l, B) == 3 && home_list_ep(&l, A, 1, 12) == 4 && !l.changed);

    // Gone and back again it is another one.
    home_list_forget(&l, A);
    CHECK(!home_list_known(&l, A));
    again(&l, 0, 0);
    home_list_know(&l, A, false);
    CHECK(home_list_aid(&l, A) == 4 && home_list_ep(&l, A, 1, 2) == 5);

    // The file is lost: it goes on behind everything that was given.
    uint32_t aid, ep;
    home_list_marks(&l, &aid, &ep);
    CHECK(aid == 5 && ep == 6);
    home_list_free(&l);
    CHECK(home_list_load(&l, "{\"devices\":{\"00124B00", aid + 30, ep + 30));
    home_list_know(&l, C, false);
    CHECK(home_list_aid(&l, C) == 35 && home_list_ep(&l, C, 1, 1) == 36);
    home_list_free(&l);

    // A counter that is behind what is in the file.
    CHECK(home_list_load(&l, "{\"aid\":3,\"devices\":{\"00124B0000000001\":{\"aid\":9,\"eps\":{\"1.2\":20}}}}", 0, 0));
    home_list_know(&l, B, false);
    CHECK(home_list_aid(&l, B) == 10 && home_list_ep(&l, B, 1, 1) == 21);
    home_list_free(&l);

    // None is left.
    CHECK(home_list_load(&l, NULL, HOME_LAST - 1, 0));
    home_list_know(&l, A, false);
    home_list_know(&l, B, false);
    CHECK(home_list_aid(&l, A) == HOME_LAST - 1 && !home_list_aid(&l, B));
    home_list_free(&l);
}

static void choice(void)
{
    home_list_t l;
    home_list_load(&l, NULL, 0, 0);
    CHECK_STR(shown(&l), "{\"auto\":true,\"first\":true,\"out\":[]}");
    home_list_know(&l, A, false);
    home_list_know(&l, B, false);
    CHECK_STR(put(&l, "{\"out\":[\"00124B0000000001/2\",\"00124B0000000002\",\"00124B0000000003\",\"00124B0000000001/3\"]}"), "ok");
    CHECK(l.changed);
    CHECK_STR(shown(&l), "{\"auto\":true,\"out\":[\"00124B0000000001/2\",\"00124B0000000001/3\",\"00124B0000000002\"]}");
    CHECK(home_list_out(&l, A, 2) && home_list_out(&l, A, 3) && !home_list_out(&l, A, 1) && !home_list_out(&l, A, 0));
    CHECK(home_list_out(&l, B, 0) && home_list_out(&l, B, 7));
    CHECK(!home_list_known(&l, C) && !home_list_out(&l, C, 0));
    // Only what is said changes, and numbers stay with what isn't shown.
    const uint16_t aid = home_list_aid(&l, B);
    CHECK_STR(put(&l, "{\"auto\":false}"), "ok");
    CHECK(!home_list_auto(&l) && home_list_out(&l, B, 0));
    again(&l, 0, 0);
    CHECK(!home_list_auto(&l) && home_list_out(&l, B, 0) && home_list_chosen(&l));
    CHECK_STR(put(&l, "{\"out\":[]}"), "ok");
    CHECK_STR(shown(&l), "{\"auto\":false,\"out\":[]}");
    CHECK(home_list_aid(&l, B) == aid);

    static const char *const WRONG[] = {"{}", "[]", "{\"out\":1}", "{\"auto\":1}", "{\"out\":[1]}", "{\"out\":[\"\"]}",
        "{\"out\":[\"00124b0000000001\"]}", "{\"out\":[\"00124B0000000001/\"]}", "{\"out\":[\"00124B0000000001/0\"]}",
        "{\"out\":[\"00124B0000000001/241\"]}", "{\"out\":[\"00124B0000000001/1x\"]}", "{\"out\":[\"00124B00000000012\"]}",
        "{\"out\":[\"00124B0000000001\",null]}"};
    char *before = home_list_text(&l);
    for (size_t i = 0; i < sizeof(WRONG) / sizeof(WRONG[0]); i++) {
        CHECK_STR(put(&l, WRONG[i]), "bad_request");
    }
    char *now = home_list_text(&l);
    CHECK_STR(now, before);
    cJSON_free(now);

    // What another version keeps in there stays.
    home_list_free(&l);
    CHECK(home_list_load(&l, "{\"later\":{\"a\":1},\"devices\":{\"00124B0000000001\":{\"aid\":4,\"later\":2}}}", 0, 0));
    CHECK_STR(put(&l, "{\"out\":[\"00124B0000000001\"]}"), "ok");
    now = home_list_text(&l);
    CHECK(strstr(now, "\"later\":{\"a\":1}") && strstr(now, "\"later\":2"));
    cJSON_free(now);
    cJSON_free(before);
    home_list_free(&l);
}

// What becomes by itself of those nobody has decided about.
static const char *offered(const home_list_t *l, int max)
{
    static char text[400];
    cJSON *o = cJSON_Parse("{\"items\":[{\"id\":\"00124B0000000001\",\"n\":1},{\"id\":\"00124B0000000001/1\",\"n\":1},{\"id\":\"00124B0000000001/2\",\"n\":1},"
                           "{\"id\":\"00124B0000000002\",\"n\":2},{\"id\":\"00124B0000000003\",\"n\":1,\"quiet\":31},{\"id\":\"00124B0000000004\",\"no\":\"kind\"}]}");
    home_list_json(l, o);
    home_list_propose(l, o, max);
    cJSON_PrintPreallocated(cJSON_GetObjectItem(o, "out"), text, sizeof(text), false);
    cJSON_Delete(o);
    return text;
}

static void offer(void)
{
    home_list_t l;
    home_list_load(&l, NULL, 0, 0);
    CHECK_STR(offered(&l, 149), "[\"00124B0000000003\"]");
    CHECK_STR(offered(&l, 5), "[\"00124B0000000003\"]");
    CHECK_STR(offered(&l, 4), "[\"00124B0000000002\",\"00124B0000000003\"]");
    CHECK_STR(offered(&l, 2), "[\"00124B0000000001\",\"00124B0000000003\"]");
    // Of one that somebody has decided about it says nothing new, and its keys that
    // aren't shown take no room.
    home_list_know(&l, B, false);
    home_list_know(&l, C, false);
    CHECK_STR(offered(&l, 5), "[\"00124B0000000001\"]");
    home_list_know(&l, A, false);
    put(&l, "{\"out\":[\"00124B0000000001/2\"]}");
    CHECK_STR(offered(&l, 1), "[\"00124B0000000001/2\"]");
    home_list_forget(&l, B);
    CHECK_STR(offered(&l, 5), "[\"00124B0000000001/2\"]");
    CHECK_STR(offered(&l, 4), "[\"00124B0000000001/2\",\"00124B0000000002\"]");
    put(&l, "{\"auto\":false}");
    CHECK_STR(offered(&l, 149), "[\"00124B0000000001/2\",\"00124B0000000002\"]");
    home_list_free(&l);
}

// Whenever memory ends, what was chosen is there as before or as wished, never
// half of it, and no number goes to two.
static void no_memory(void)
{
    cJSON_InitHooks(&(cJSON_Hooks){.malloc_fn = some, .free_fn = free});
    cJSON *wish = cJSON_Parse("{\"auto\":false,\"out\":[\"00124B0000000001/2\",\"00124B0000000002\"]}");
    int done = 0;
    for (int n = 0; n < 200 && !done; n++) {
        home_list_t l;
        room = -1;
        home_list_load(&l, NULL, 0, 0);
        home_list_know(&l, A, false);
        home_list_know(&l, B, false);
        home_list_aid(&l, A);
        char before[400];
        strcpy(before, shown(&l));
        room = n;
        const char *why = home_list_put(&l, wish);
        room = -1;
        CHECK_STR(shown(&l), why ? before : "{\"auto\":false,\"out\":[\"00124B0000000001/2\",\"00124B0000000002\"]}");
        done = !why;
        room = n;
        const uint16_t one = home_list_aid(&l, B), two = home_list_ep(&l, A, 1, 1), three = home_list_ep(&l, A, 2, 1);
        room = -1;
        CHECK(home_list_aid(&l, A) == 2 && one != 2 && (!two || two != three));
        home_list_know(&l, C, false);
        const uint16_t c = home_list_aid(&l, C), e = home_list_ep(&l, C, 1, 1);
        CHECK(c > 2 && c != one && e != two && e != three);
        home_list_free(&l);
    }
    CHECK(done);
    cJSON_Delete(wish);
    cJSON_InitHooks(NULL);
}

// A file with anything in it: no crash, and what it gives was given to nobody.
static void anything(void)
{
    static const char GOOD[] = "{\"auto\":true,\"chosen\":true,\"aid\":9,\"ep\":17,\"devices\":{\"00124B0000000001\":{\"out\":true,"
                               "\"keys_out\":[2],\"aid\":3,\"eps\":{\"1.2\":5,\"2.2\":6}},\"00124B0000000002\":{\"aid\":4,\"keys_out\":[1,2]}}}";
    for (int seed = 1; seed <= 4000; seed++) {
        srand((unsigned)seed);
        cJSON *o = cJSON_Parse(GOOD);
        spoil(o, 2 + rand() % 8);
        char *text = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        home_list_t l;
        if (home_list_load(&l, text, 0, 0)) {
            home_list_know(&l, C, false);
            const uint16_t aid = home_list_aid(&l, C), ep = home_list_ep(&l, C, 1, 1);
            CHECK(!aid || (aid != home_list_aid(&l, A) && aid != home_list_aid(&l, B)));
            CHECK(!ep || (ep != home_list_ep_had(&l, A, 1, 2) && ep != home_list_ep_had(&l, A, 2, 2)));
            put(&l, "{\"out\":[\"00124B0000000001/2\"]}");
            shown(&l);
            home_list_out(&l, A, 1);
        }
        home_list_free(&l);
        cJSON_free(text);
    }
}

int main(void)
{
    numbers();
    choice();
    offer();
    no_memory();
    anything();
    return report("test_home_list");
}
