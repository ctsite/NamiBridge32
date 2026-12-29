// SPDX-License-Identifier: GPL-3.0-or-later
//
// Yeelight lamps as the bridge tells them (nb_yeelight.c as it is), on a made-up
// network with a made-up clock. The lamps have the habits of real ones, or those
// that are suspected: they miss a connection right after the last one, tell each
// of their changes to whoever is connected, take so many commands a minute, and
// end a connection when they like.

#include <stdlib.h>

#include "check.h"
#include "../../components/nb_bridge/src/nb_yeelight.c"

#define STEP_MS 20

static uint32_t clock_ms;

// ---- The lamps -------------------------------------------------------------------------

typedef struct {
    zb_dev_t *d;
    char host[16];
    bool on;
    int bright, ct;
    bool gone;                  // no power
    uint32_t rest_ms;           // so long after a connection it misses a new one
    uint32_t ended_ms;          // when the last one ended
    uint32_t idle_ms;           // it ends one that is quiet for so long, 0: never
    bool tells;                 // its changes, to whoever is connected
    int cut;                    // it ends so many connections when a command arrives
    int links, lines, most, refused; // connections, commands, most of these on one, too many in a minute
    uint32_t done_ms;           // when it did the last thing
    char did[400];              // brightness by brightness
} lamp_t;

static lamp_t lamp[2];

typedef struct {
    lamp_t *to;
    bool used, udp, open, deaf, ended;
    uint32_t since_ms, last_ms;
    int lines;
    uint32_t at[80];            // when each came
    char out[4000];             // on its way to the bridge
    size_t n;
    uint32_t out_ms;
} line_t;

static line_t line[8];

static line_t *of(int fd) { return &line[fd - 10]; }

int sim_socket(int family, int type, int protocol)
{
    (void)family;
    (void)protocol;
    for (int i = 0; i < 8; i++) {
        if (!line[i].used) {
            line[i] = (line_t){.used = true, .udp = type == SOCK_DGRAM};
            return 10 + i;
        }
    }
    CHECK(!"a connection is left open");
    return -1;
}

static lamp_t *at_address(const struct sockaddr *to)
{
    char host[16];
    inet_ntop(AF_INET, &((const struct sockaddr_in *)(const void *)to)->sin_addr, host, sizeof(host));
    for (int i = 0; i < 2; i++) {
        if (lamp[i].d && !strcmp(lamp[i].host, host)) {
            return &lamp[i];
        }
    }
    return NULL;
}

int sim_connect(int fd, const struct sockaddr *to, socklen_t len)
{
    (void)len;
    line_t *l = of(fd);
    l->to = at_address(to);
    l->since_ms = l->last_ms = clock_ms;
    l->deaf = !l->to || l->to->gone || clock_ms - l->to->ended_ms < l->to->rest_ms;
    if (l->to) {
        l->to->links++;
    }
    errno = EINPROGRESS;
    return -1;
}

int sim_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *wait)
{
    (void)r;
    (void)w;
    (void)e;
    (void)wait;
    line_t *l = of(n - 1);
    l->open = !l->deaf && clock_ms - l->since_ms >= 40;
    return l->open;
}

int sim_getsockopt(int fd, int level, int what, void *value, socklen_t *len)
{
    (void)fd;
    (void)level;
    (void)what;
    (void)len;
    *(int *)value = 0;
    return 0;
}

static void says(line_t *l, const char *text)
{
    const size_t n = strlen(text);
    if (l->n + n < sizeof(l->out)) {
        memcpy(l->out + l->n, text, n);
        l->n += n;
    }
}

static void takes(line_t *l, const cJSON *o)
{
    lamp_t *is = l->to;
    const char *what = cJSON_GetStringValue(cJSON_GetObjectItem(o, "method"));
    const cJSON *v = cJSON_GetArrayItem(cJSON_GetObjectItem(o, "params"), 0);
    char text[160], news[160] = "";
    int lately = 0;
    for (int i = 0; i < l->lines; i++) {
        lately += clock_ms - l->at[i] < 60000;
    }
    CHECK(l->lines < 80);
    l->at[l->lines++ % 80] = clock_ms;
    is->lines++;
    is->most = l->lines > is->most ? l->lines : is->most;
    const char *result = "[\"ok\"]";
    if (lately >= 60) {
        is->refused++;
        result = NULL;
    } else if (!strcmp(what, "get_prop")) {
        result = is->on ? "[\"on\"]" : "[\"off\"]";
    } else if (!strcmp(what, "set_power")) {
        is->on = !strcmp(v->valuestring, "on");
        snprintf(news, sizeof(news), "{\"method\":\"props\",\"params\":{\"power\":\"%s\"}}\r\n", v->valuestring);
    } else if (!is->on) {
        result = NULL;
    } else {
        const bool b = !strcmp(what, "set_bright");
        *(b ? &is->bright : &is->ct) = v->valueint;
        snprintf(news, sizeof(news), "{\"method\":\"props\",\"params\":{\"%s\":\"%d\"}}\r\n", b ? "bright" : "ct", v->valueint);
        const size_t n = strlen(is->did);
        if (b && n < sizeof(is->did) - 5) {
            snprintf(is->did + n, 5, "%d ", v->valueint);
        }
    }
    is->done_ms = clock_ms;
    snprintf(text, sizeof(text), result ? "{\"id\":%d,\"result\":%s}\r\n" : "{\"id\":%d,\"error\":{\"code\":-1,\"message\":\"no\"}}\r\n",
             cJSON_GetObjectItem(o, "id")->valueint, result);
    says(l, text);
    if (is->tells) {
        says(l, news);
    }
    l->out_ms = clock_ms + 60;
}

ssize_t sim_send(int fd, const void *data, size_t n, int flags)
{
    (void)flags;
    line_t *l = of(fd);
    CHECK(l->open);
    if (l->ended) {
        errno = ECONNRESET;
        return -1;
    }
    if (l->deaf || l->to->gone) {
        return (ssize_t)n;
    }
    if (l->to->cut) {
        l->to->cut--;
        l->ended = true;
        l->to->ended_ms = clock_ms;
        return (ssize_t)n;
    }
    char *text = strndup(data, n), *more = text;
    for (char *end; (end = strstr(more, "\r\n")); more = end + 2) {
        *end = 0;
        cJSON *o = cJSON_Parse(more);
        CHECK(o != NULL);
        takes(l, o);
        cJSON_Delete(o);
    }
    free(text);
    l->last_ms = clock_ms;
    return (ssize_t)n;
}

ssize_t sim_recv(int fd, void *data, size_t n, int flags)
{
    (void)flags;
    line_t *l = of(fd);
    if (l->n && (int32_t)(clock_ms - l->out_ms) >= 0) {
        n = n < l->n ? n : l->n;
        memcpy(data, l->out, n);
        memmove(l->out, l->out + n, l->n -= n);
        return (ssize_t)n;
    }
    if (l->open && l->to && l->to->idle_ms && !l->ended && clock_ms - l->last_ms >= l->to->idle_ms) {
        l->ended = true;
        l->to->ended_ms = clock_ms;
    }
    if (l->ended) {
        return 0;
    }
    errno = EAGAIN;
    return -1;
}

static const lamp_t *asked_is;

ssize_t sim_sendto(int fd, const void *data, size_t n, int flags, const struct sockaddr *to, socklen_t len)
{
    (void)fd;
    (void)data;
    (void)flags;
    (void)len;
    asked_is = at_address(to);
    return (ssize_t)n;
}

ssize_t sim_recvfrom(int fd, void *data, size_t n, int flags, struct sockaddr *from, socklen_t *len)
{
    (void)fd;
    (void)flags;
    (void)len;
    const lamp_t *is = asked_is;
    asked_is = NULL;
    if (!is || is->gone) {
        errno = EAGAIN;
        return -1;
    }
    inet_pton(AF_INET, is->host, &((struct sockaddr_in *)(void *)from)->sin_addr);
    return snprintf(data, n, "HTTP/1.1 200 OK\r\nLocation: yeelight://%s:55443\r\nid: 0x000000000000000%d\r\nmodel: desklamp\r\n"
                             "support: get_prop set_power set_ct_abx set_bright\r\npower: %s\r\nbright: %d\r\ncolor_mode: 2\r\nct: %d\r\n",
                    is->host, (int)(is - lamp) + 1, is->on ? "on" : "off", is->bright, is->ct);
}

int sim_close(int fd)
{
    line_t *l = of(fd);
    CHECK(l->used);
    if (l->to && !l->deaf && !l->ended) {
        l->to->ended_ms = clock_ms;
    }
    l->used = false;
    return 0;
}

// ---- The bridge around it ----------------------------------------------------------------

static char said[60][120];      // to MQTT, the newest last
static int n_said;

uint32_t bridge_ms(void) { return clock_ms; }
int64_t bridge_utc(void) { return 1700000000 + clock_ms / 1000; }
void bridge_lock(void) {}
void bridge_unlock(void) {}
void bridge_touch(zb_dev_t *d) { (void)d; }
void bridge_shown(zb_dev_t *d) { (void)d; }
void bridge_heard(zb_dev_t *d) { (void)d; }
void bridge_values(zb_dev_t *d, uint8_t ep, const cJSON *v, bool command) { (void)d; (void)ep; (void)v; (void)command; }
void sensors_name(zb_dev_t *d, const char *name) { (void)d; (void)name; }
bool sensors_add(zb_dev_t *d) { return yeelights_add(d); }

void sensors_message(zb_dev_t *d, uint8_t ep, const cJSON *v)
{
    (void)ep;
    if (n_said < 60) {
        snprintf(said[n_said++], 120, "%c%d:%d", d == lamp[0].d ? 'A' : 'B', cJSON_GetObjectItem(v, "Power")->valueint,
                 cJSON_GetObjectItem(v, "Dimmer")->valueint);
    }
}

zb_dev_t *sensors_by_ieee(const uint8_t ieee[8])
{
    for (int i = 0; i < 2; i++) {
        if (lamp[i].d && !memcmp(lamp[i].d->ieee, ieee, 8)) {
            return lamp[i].d;
        }
    }
    return NULL;
}

static void run(uint32_t ms)
{
    for (const uint32_t end = clock_ms + ms; clock_ms != end; clock_ms += STEP_MS) {
        yeelights_tick();
        yeelights_poll();
    }
}

static int open_now(void)
{
    int n = 0;
    for (int i = 0; i < 8; i++) {
        n += line[i].used && !line[i].udp;
    }
    return n;
}

static void home(void)
{
    for (int i = 0; i < 2; i++) {
        lamp_t *l = &lamp[i];
        if (l->d) {
            yeelights_remove(l->d);
            zb_dev_free(l->d);
        }
        *l = (lamp_t){.on = true, .bright = 60, .ct = 4000, .ended_ms = clock_ms - 60000};
        snprintf(l->host, sizeof(l->host), "10.9.0.%c", '1' + i);
        found_t f = {.is = {.on = true, .bright = 60, .kelvin = 4000, .dims = true, .warms = true}};
        snprintf(f.is.id, sizeof(f.is.id), "00000000000%c", '1' + i);
        strlcpy(f.host, l->host, sizeof(f.host));
        uint8_t ieee[8];
        ieee_of(ieee, f.is.id);
        CHECK(!add(&f, ieee));
        l->d = s.lamp[s.n - 1].d;
    }
    run(KEEP_MS + 1000);
    CHECK(open_now() == 0);
    for (int i = 0; i < 2; i++) {
        lamp[i].links = lamp[i].lines = lamp[i].most = 0;
        lamp[i].did[0] = 0;
    }
    n_said = 0;
}

static void tell_it(int i, const char *cmd, uint32_t x)
{
    const uint32_t v[3] = {x};
    CHECK(!yeelights_command(lamp[i].d, cmd, v, 1));
}

// ---- The tests -----------------------------------------------------------------------------

static void one_command(void)
{
    home();
    tell_it(0, "Power", 0);
    run(300);
    CHECK(!lamp[0].on && n_said == 1 && open_now() == 1);
    run(KEEP_MS);
    CHECK(open_now() == 0 && lamp[0].links == 1 && lamp[0].lines == 1);
    CHECK(!strcmp(said[0], "A0:152"));
    run(60000);
    CHECK(lamp[0].links == 1 && n_said == 1);
}

// A real desk lamp: 102, and some seconds later 102, 193 and 254 at
// once. It took 6 seconds for the last.
static void slider(uint32_t rest_ms, bool tells)
{
    home();
    lamp[0].rest_ms = rest_ms;
    lamp[0].tells = tells;
    tell_it(0, "Dimmer", 102);
    run(KEEP_MS + 2000);
    lamp[0].links = 0;
    tell_it(0, "Dimmer", 102);
    run(120);
    tell_it(0, "Dimmer", 193);
    run(200);
    const uint32_t last = clock_ms;
    tell_it(0, "Dimmer", 254);
    run(8000);
    CHECK(lamp[0].bright == 100 && lamp[0].done_ms - last <= 1000 && lamp[0].links == 1);
    CHECK_STR(said[n_said - 1], "A1:254");
    CHECK(open_now() == 0);
    // Half a minute without lifting the finger: more than it takes on one connection.
    lamp[0].links = lamp[0].most = 0;
    for (int i = 0; i < 300; i++) {
        tell_it(0, "Dimmer", (uint32_t)(20 + i % 200));
        run(140);
    }
    run(6000);
    CHECK(lamp[0].bright == yl_percent(20 + 299 % 200) && !lamp[0].refused && lamp[0].most <= 60 && lamp[0].links <= 6);
    CHECK(open_now() == 0 && !lamp[0].d->failed);
}

// It has ended the connection that was kept, before the next command or as it came.
static void ended_by_it(void)
{
    home();
    lamp[0].idle_ms = 600;
    tell_it(0, "Dimmer", 102);
    run(1200);
    CHECK(open_now() == 0);
    lamp[0].idle_ms = 0;
    tell_it(0, "Dimmer", 127);
    run(600);
    CHECK(lamp[0].bright == 50);
    lamp[0].cut = 1;
    const uint32_t t = clock_ms;
    tell_it(0, "Dimmer", 254);
    run(3000);
    CHECK(lamp[0].bright == 100 && lamp[0].done_ms - t <= 1400);
    CHECK(s.lamp[0].tries == 0); // that said nothing of the lamp
}

// One lamp's slider doesn't keep the other one waiting.
static void two(void)
{
    home();
    for (int i = 0; i < 40; i++) {
        tell_it(0, "Dimmer", (uint32_t)(20 + 5 * i));
        if (i == 20) {
            tell_it(1, "Power", 0);
            lamp[1].done_ms = clock_ms;
        }
        run(100);
        if (i == 30) {
            CHECK(!lamp[1].on);
        }
    }
    run(5000);
    CHECK(lamp[0].bright == yl_percent(20 + 5 * 39) && open_now() == 0);
    // One that is gone doesn't either.
    lamp[0].gone = true;
    tell_it(0, "Power", 0);
    run(300);
    const uint32_t t = clock_ms;
    tell_it(1, "Power", 1);
    run(4000);
    CHECK(lamp[1].on && lamp[1].done_ms - t <= 3500);
    run(16000);
    CHECK(lamp[0].d->failed && open_now() == 0);
}

// The other way, on a connection that is still there.
static void other_way(void)
{
    home();
    tell_it(0, "Dimmer", 127);
    run(700);
    tell_it(0, "Power", 2);
    run(700);
    CHECK(!lamp[0].on && lamp[0].links == 1);
    lamp[0].on = true; // at its knob
    tell_it(0, "Power", 2);
    run(700);
    CHECK(!lamp[0].on && lamp[0].links == 1);
}

// Anything, to two lamps with every habit: each ends as if it had got every
// command in its turn.
static void many(void)
{
    int wrong = 0, late = 0;
    for (int seed = 0; seed < 1500; seed++) {
        srand((unsigned)seed);
        home();
        struct {
            bool on;
            int bright, ct;
        } is[2];
        for (int i = 0; i < 2; i++) {
            lamp[i].rest_ms = (uint32_t)(rand() % 3 * 700);
            lamp[i].idle_ms = (uint32_t)(rand() % 3 * 500);
            lamp[i].tells = rand() % 2;
            is[i].on = true;
            is[i].bright = 60;
            is[i].ct = 4000;
        }
        for (int k = 3 + rand() % 20; k; k--) {
            const int i = rand() % 4 == 0;
            const uint32_t x = (uint32_t)(1 + rand() % 254);
            lamp[i].cut = rand() % 8 == 0;
            switch (rand() % 6) {
            case 0:
                is[i].on = x % 2;
                tell_it(i, "Power", x % 2);
                break;
            case 1:
                is[i].ct = yl_kelvin(153 + (int)x % 217);
                tell_it(i, "CT", 153 + x % 217);
                break;
            default:
                is[i].on = true;
                is[i].bright = yl_percent((int)x);
                tell_it(i, "Dimmer", x);
            }
            run((uint32_t)(rand() % 4 ? STEP_MS * (rand() % 20) : STEP_MS * (rand() % 200)));
        }
        run(GIVE_UP_MS);
        for (int i = 0; i < 2; i++) {
            const bool ok = lamp[i].on == is[i].on && (!is[i].on || (lamp[i].bright == is[i].bright && abs(lamp[i].ct - is[i].ct) <= 1));
            if (!ok && wrong++ < 5) {
                printf("seed %d lamp %d: on %d bright %d ct %d, wanted %d %d %d\n", seed, i, lamp[i].on, lamp[i].bright, lamp[i].ct, is[i].on, is[i].bright, is[i].ct);
            }
            late += lamp[i].d->failed;
        }
        CHECK(open_now() == 0);
    }
    CHECK(!wrong && !late);
}

int main(void)
{
    one_command();
    slider(0, false);
    slider(1500, false);
    slider(1500, true);
    ended_by_it();
    two();
    other_way();
    many();
    return report("test_yeelamps");
}
