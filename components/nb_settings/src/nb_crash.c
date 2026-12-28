// SPDX-License-Identifier: GPL-3.0-or-later
//
// The panic text goes to the serial port only and the log is lost with the RAM,
// so a bridge without a cable would tell nothing but "crash". The panic handler
// notes the task, the reason and the addresses in RTC memory, which the restart
// keeps; the next start reads them once.

#include "nb_crash.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "xtensa_context.h"

#define MAGIC 0x4e42c0deu

extern bool g_panic_abort; // esp_system: abort() and failed checks, with their text
extern char *g_panic_abort_details;

static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    uint32_t check; // ~magic, as RTC memory holds anything after a power-on
    nb_crash_t c;
} s_left;

void __real_esp_panic_handler(panic_info_t *info);
void __wrap_esp_panic_handler(panic_info_t *info);

void __wrap_esp_panic_handler(panic_info_t *info)
{
    // Plain copies first: what follows can fault if memory is damaged, and
    // these are then still kept.
    nb_crash_t *c = &s_left.c;
    s_left.magic = 0;
    memset(c, 0, sizeof(*c));
    c->trace[0] = (uint32_t)(uintptr_t)info->addr;
    c->uptime_s = (uint32_t)(esp_timer_get_time() / 1000000);
    const char *why = g_panic_abort ? g_panic_abort_details : info->reason;
    strlcpy(c->why, why ? why : "abort", sizeof(c->why));
    s_left.check = ~MAGIC;
    s_left.magic = MAGIC;
    const TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(info->core);
    strlcpy(c->task, t ? pcTaskGetName(t) : "none", sizeof(c->task));
    if (info->frame) {
        const XtExcFrame *f = info->frame;
        esp_backtrace_frame_t b = {.pc = (uint32_t)f->pc, .sp = (uint32_t)f->a1, .next_pc = (uint32_t)f->a0, .exc_frame = f};
        for (int i = 0; i < NB_CRASH_TRACE; i++) {
            c->trace[i] = esp_cpu_process_stack_pc(b.pc);
            if (!b.next_pc || !esp_backtrace_get_next_frame(&b)) {
                break;
            }
        }
    }
    __real_esp_panic_handler(info);
}

bool nb_crash_take(nb_crash_t *out)
{
    const bool have = s_left.magic == MAGIC && s_left.check == ~MAGIC;
    s_left.magic = 0;
    if (have) {
        *out = s_left.c;
        out->task[sizeof(out->task) - 1] = out->why[sizeof(out->why) - 1] = 0;
    }
    return have;
}
