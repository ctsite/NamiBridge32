// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "nb_bridge.h"

#define WEB_MAX_JSON_BODY 4096
#define WEB_MAX_BACKUP (48 * 1024)

typedef struct {
    httpd_req_t *req;
    uint32_t client_ip;   // IPv4, network byte order; 0 when unknown
    bool hotspot;         // the client is on the setup hotspot
    bool session;         // a valid admin session
    bool setup;           // setup mode
    const char *path;     // after "/api/", without the query
    char cookie[96];      // Set-Cookie value, kept until the response is sent
    char update[32];      // X-Nami-Update, likewise: a newer version there is, or ""
} web_ctx_t;

extern httpd_handle_t g_web;

// Responses. web_json takes ownership of `body` (NULL sends "{}").
esp_err_t web_json(httpd_req_t *req, int status, cJSON *body);
// The same for JSON that is written already; NULL says "memory".
esp_err_t web_json_text(httpd_req_t *req, int status, char *text);
// One part of a chunked JSON reply: `before`, then `body` printed and
// deleted, then `after`. The caller sets the type and ends the reply.
esp_err_t web_json_part(httpd_req_t *req, const char *before, cJSON *body, const char *after);
esp_err_t web_error(httpd_req_t *req, int status, const char *code);
esp_err_t web_text(httpd_req_t *req, const char *text);
const char *web_status_line(int status);

// Request bodies. NULL when missing, too large or malformed.
char *web_read_body(httpd_req_t *req, size_t max, size_t *len);
cJSON *web_read_json(httpd_req_t *req);

bool web_setup_mode(void);
// Whether a request counts as signed in: a session cookie, or without a
// password, a home-network request naming the bridge in its Host header.
// `*bad_host` is set when the Host header names something else.
bool web_signed_in(httpd_req_t *req, bool hotspot, bool *bad_host);
// Mark setup finished (needs the admin password): turns the setup
// endpoints off and the hotspot off after 5 minutes. `why` is logged.
esp_err_t web_finish_setup(const char *why);
uint32_t web_client_ip(httpd_req_t *req);

// Admin password and sessions (nb_web_auth.c).
typedef enum {
    WEB_ADMIN_UNSET,    // no password and no choice yet
    WEB_ADMIN_SET,
    WEB_ADMIN_DECLINED, // the person chose to go without one
} web_admin_t;
web_admin_t auth_admin(void);
const char *auth_admin_name(web_admin_t a);
bool auth_admin_set(void);
void auth_admin_forget(void); // the "admin" document changed behind auth's back
esp_err_t auth_decline(void);  // go without a password, removing any
bool auth_check_password(const char *password);
esp_err_t auth_set_password(const char *password);
bool auth_session_valid(httpd_req_t *req);
void auth_new_session(web_ctx_t *ctx);  // fills ctx->cookie
void auth_end_session(web_ctx_t *ctx);  // fills ctx->cookie with an expired one
void auth_end_all(void);
int auth_locked_s(uint32_t ip);
void auth_failed(uint32_t ip);
void auth_succeeded(uint32_t ip);

// JSON shapes (nb_web_json.c).
cJSON *json_info(const web_ctx_t *ctx);
cJSON *json_bridge_info(void);

// The API (nb_web_api.c).
esp_err_t api_dispatch(web_ctx_t *ctx);
// Who asks, and whether that is still so when an answer comes later
// (nb_web_wait.c). There is one of these, for the request that is served now;
// its headers' texts stay where they are, since such an answer has them, too.
web_ctx_t *web_who(httpd_req_t *req, bool *bad_host);
void web_restart_later(const char *reason); // once the answer is out
// nb_web_wait.c: keeps a request for the devices until there is news. False
// when there is no room for it: it has to be answered at once.
bool web_wait(httpd_req_t *req, uint32_t since, uint32_t seconds);
void web_wait_start(void);
esp_err_t web_devices(httpd_req_t *req, uint32_t since, nb_bridge_asked_t how);
// nb_web_zigbee.c: true when the path is one of its own, answered then.
bool api_zigbee(web_ctx_t *ctx, esp_err_t *result);
// home… (nb_web_home.c), only with USE_HOME.
bool api_home(web_ctx_t *ctx, esp_err_t *result);
// NULL is fine; else one of our codes, with the HTTP status that goes with it.
esp_err_t web_answer(web_ctx_t *ctx, const char *why);
