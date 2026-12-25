/*
 * Recovery from being cut off or hung. The policy is in recovery_policy.h.
 */
#include "recovery.h"

#include <inttypes.h>
#include <stdint.h>

#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "recovery_policy.h"
#include "thread_net.h"

static const char *TAG = "recovery";

#define RTC_MAGIC 0x52505431u

typedef enum {
    CAUSE_NONE,
    CAUSE_HUNG,
    CAUSE_CUT_OFF,
} cause_t;

// Kept across a software restart, random after power-on, hence the magic and check values.
typedef struct {
    uint32_t magic;
    uint32_t cause;
    uint32_t streak;
    uint32_t check;
} rtc_record_t;

static RTC_NOINIT_ATTR rtc_record_t s_rtc;
static cause_t s_last_cause = CAUSE_NONE;
static recovery_state_t s_state = RECOVERY_STATE_INIT;

static uint32_t record_check(const rtc_record_t *r)
{
    return ~(r->magic ^ (r->cause << 8) ^ r->streak);
}

static void write_record(cause_t cause)
{
    s_rtc.magic = RTC_MAGIC;
    s_rtc.cause = cause;
    s_rtc.streak = s_state.streak;
    s_rtc.check = record_check(&s_rtc);
}

void recovery_init(void)
{
    if (esp_reset_reason() == ESP_RST_SW && s_rtc.magic == RTC_MAGIC && s_rtc.check == record_check(&s_rtc)) {
        s_last_cause = (cause_t)s_rtc.cause;
        s_state.streak = s_rtc.streak;
    }
    write_record(CAUSE_NONE);   // so a later `restart` command isn't blamed on recovery
}

const char *recovery_last_cause(void)
{
    switch (s_last_cause) {
    case CAUSE_HUNG:    return "OpenThread stopped responding";
    case CAUSE_CUT_OFF: return "cut off from the home network for too long";
    default:            return NULL;
    }
}

static void restart_chip(cause_t cause)
{
    write_record(cause);
    vTaskDelay(pdMS_TO_TICKS(100));   // let the log drain
    esp_restart();
}

void recovery_restart_hung(void)
{
    restart_chip(CAUSE_HUNG);
}

void recovery_poll(bool cut_off)
{
    uint32_t streak = s_state.streak;
    int64_t now_s = esp_timer_get_time() / 1000000;
    switch (recovery_step(&s_state, cut_off, now_s, CONFIG_REPEATER_RECOVERY_RESTART_MIN * 60)) {
    case RECOVERY_RESTART_THREAD:
        ESP_LOGW(TAG, "Cut off from the home network for %" PRId64 " min; restarting Thread",
                 (now_s - s_state.lost_since_s) / 60);
        thread_net_restart();
        break;
    case RECOVERY_RESTART_CHIP:
        ESP_LOGE(TAG, "Cut off from the home network for %" PRId64 " min; restarting",
                 (now_s - s_state.lost_since_s) / 60);
        restart_chip(CAUSE_CUT_OFF);
        break;
    default:
        break;
    }
    if (s_state.streak != streak) {
        write_record(CAUSE_NONE);   // connected long enough: start from the short wait next time
    }
}
