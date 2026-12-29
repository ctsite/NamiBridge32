// SPDX-License-Identifier: GPL-3.0-or-later
//
// GET devices?since=&wait=: a request that is answered when there is news of
// the devices, or when its time is up (docs/http-api.md, "Waiting for news").
//
// The server has one task and seven connections. A request that waits is put
// aside with its connection and holds up nobody. ESP-IDF doesn't look at such a
// connection until it was answered and never closes it to make room, so there
// are two places and no more: with all seven put aside the server would take
// no new connection, and ask itself for one without a pause.
//
// The bridge's task sees that it is time (on_turn()) and only says so. All that
// is done with a request is done in the server's task (serve()), like any other.
//
// What goes through the server's queue comes between its own steps: see
// CONFIG_HTTPD_QUEUE_WORK_BLOCKING in sdkconfig.defaults before it is used for more.

#include <errno.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "lwip/sockets.h"
#include "nb_web_news.h"
#include "nb_web_priv.h"

#define PLACES 2
#define LOOK_MS 1000                // how often it is seen whether they are still there
#define SPARE_BYTES (24 * 1024)     // of internal memory; below that nobody is kept

typedef struct {
    httpd_req_t *req;               // ESP-IDF's copy, or NULL: nobody waits here
    news_t news;
    bool due;
} place_t;

static struct {
    place_t place[PLACES];          // filled and emptied by the server's task only
    uint32_t looked_ms;
    volatile bool queued;           // serve() is on its way, or runs
} s;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

bool web_wait(httpd_req_t *req, uint32_t since, uint32_t seconds)
{
    place_t *p = NULL;
    for (int i = 0; i < PLACES; i++) {
        p = s.place[i].req ? p : &s.place[i];
    }
    httpd_req_t *kept;
    // A body, which no GET should have, would be read as the next request.
    if (!p || req->content_len || heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < SPARE_BYTES ||
        httpd_req_async_handler_begin(req, &kept) != ESP_OK) {
        return false;
    }
    taskENTER_CRITICAL(&s_mux);
    p->due = false;
    news_begin(&p->news, since, seconds, now_ms());
    p->req = kept;
    taskEXIT_CRITICAL(&s_mux);
    return true;
}

static bool gone(httpd_req_t *req)
{
    char c;
    const int n = recv(httpd_req_to_sockfd(req), &c, 1, MSG_PEEK | MSG_DONTWAIT);
    return !n || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK);
}

static void end(place_t *p, bool answer)
{
    httpd_req_t *req = p->req;
    const uint32_t since = p->news.since;
    taskENTER_CRITICAL(&s_mux);
    p->req = NULL;
    taskEXIT_CRITICAL(&s_mux);
    if (answer) {
        // The password may be another one by now.
        bool bad_host;
        const bool session = web_who(req, &bad_host)->session;
        const esp_err_t err = session ? web_devices(req, since, NB_WAITED)
                                      : web_error(req, bad_host ? 403 : 401, bad_host ? "host" : "login_required");
        if (err != ESP_OK) {
            // Half an answer. The server closes what it can't read from.
            shutdown(httpd_req_to_sockfd(req), SHUT_RDWR);
        }
    }
    httpd_req_async_handler_complete(req);
}

static void serve(void *arg)
{
    (void)arg;
    for (int i = 0; i < PLACES; i++) {
        place_t *p = &s.place[i];
        if (p->req && gone(p->req)) {
            end(p, false);
        } else if (p->req && p->due) {
            end(p, true);
        }
    }
    // Last, so that there is never more than one: ending a request waits for
    // room in the same short queue, which only this task empties.
    s.queued = false;
}

static void on_turn(const nb_bridge_news_t *is)
{
    const uint32_t now = now_ms();
    bool any = false, due = false;
    taskENTER_CRITICAL(&s_mux);
    for (int i = 0; i < PLACES; i++) {
        place_t *p = &s.place[i];
        if (p->req) {
            p->due = p->due || news_due(&p->news, is, now);
            due |= p->due;
            any = true;
        }
    }
    taskEXIT_CRITICAL(&s_mux);
    if ((due || (any && now - s.looked_ms >= LOOK_MS)) && !s.queued) {
        s.looked_ms = now;
        s.queued = true;
        if (httpd_queue_work(g_web, serve, NULL) != ESP_OK) {
            s.queued = false; // the next turn tries again
        }
    }
}

void web_wait_start(void)
{
    nb_bridge_on_turn(on_turn);
}
