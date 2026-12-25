/*
 * SPDX-License-Identifier: CC0-1.0
 *
 * Thread Router Repeater
 *
 * Joins an existing Thread network (e.g. one formed by an Apple TV / HomePod) as a
 * router-eligible Full Thread Device to extend mesh coverage. Health is reported on the
 * status LED, as a periodic one-line log, and via the `health` console command.
 */
#include <inttypes.h>

#include "sdkconfig.h"
#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_openthread.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_types.h"
#include "esp_system.h"
#include "esp_vfs_eventfd.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "ot_examples_common.h"
#include "esp_openthread_lock.h"
#include "openthread/instance.h"
#include "openthread/logging.h"

#if CONFIG_OPENTHREAD_CLI_ESP_EXTENSION
#include "esp_ot_cli_extension.h"
#endif

#include "board.h"
#include "esp_ot_config.h"
#include "health.h"
#include "recovery.h"
#include "thread_net.h"

static const char *TAG = "repeater";

static void init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // NVS layout changed or is full: erasing also erases stored Thread credentials,
        // which are then re-provisioned from thread_dataset.h (if present).
        ESP_LOGW(TAG, "NVS needs erasing (%s)", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

/* Count boots in NVS so a reboot loop is visible in `health`. */
static uint32_t bump_boot_count(void)
{
    nvs_handle_t h;
    uint32_t count = 0;
    if (nvs_open("repeater", NVS_READWRITE, &h) == ESP_OK) {
        nvs_get_u32(h, "boots", &count);
        count++;
        nvs_set_u32(h, "boots", count);
        nvs_commit(h);
        nvs_close(h);
    }
    return count;
}

void app_main(void)
{
    // The antenna choice is stored in NVS, and must be applied before the radio is initialised.
    recovery_init();
    init_nvs();
    board_init();
    uint32_t boots = bump_boot_count();

    const esp_app_desc_t *app = esp_app_get_description();
    esp_reset_reason_t reset = esp_reset_reason();
    ESP_LOGI(TAG, "Thread Router Repeater %s (ESP-IDF %s), boot #%" PRIu32, app->version, app->idf_ver, boots);
    if (reset == ESP_RST_PANIC || reset == ESP_RST_TASK_WDT || reset == ESP_RST_INT_WDT || reset == ESP_RST_WDT ||
        reset == ESP_RST_CPU_LOCKUP) {
        ESP_LOGE(TAG, "Previous run crashed (reset reason %d). Run `idf.py coredump-info` for details.",
                 (int)reset);
    } else if (reset == ESP_RST_BROWNOUT || reset == ESP_RST_PWR_GLITCH) {
        ESP_LOGE(TAG, "Previous run lost power (reset reason %d). Use a better USB supply or cable.", (int)reset);
    }

    if (recovery_last_cause()) {
        ESP_LOGW(TAG, "The firmware restarted itself: %s", recovery_last_cause());
    }

    // eventfds used: netif, OpenThread task queue, radio driver.
    esp_vfs_eventfd_config_t eventfd_config = {
        .max_fds = 3,
    };
    ESP_ERROR_CHECK(esp_event_loop_create_default());
#if CONFIG_OPENTHREAD_PLATFORM_NETIF
    ESP_ERROR_CHECK(esp_netif_init());
#endif
    ESP_ERROR_CHECK(esp_vfs_eventfd_register(&eventfd_config));

#if CONFIG_OPENTHREAD_CLI
    ot_console_start();
    ot_register_external_commands();
    thread_net_register_commands();
#endif

    static esp_openthread_config_t config = {
#if CONFIG_OPENTHREAD_PLATFORM_NETIF
        .netif_config = ESP_NETIF_DEFAULT_OPENTHREAD(),
#endif
        .platform_config = {
            .radio_config = ESP_OPENTHREAD_DEFAULT_RADIO_CONFIG(),
            .host_config = ESP_OPENTHREAD_DEFAULT_HOST_CONFIG(),
            .port_config = ESP_OPENTHREAD_DEFAULT_PORT_CONFIG(),
        },
    };
    ESP_ERROR_CHECK(esp_openthread_start(&config));

    // Keep OpenThread's own logs to warnings and above. Set at the OpenThread level (not with
    // esp_log_level_set) so `ot log level 4` can still turn on info logs while debugging.
#if CONFIG_OPENTHREAD_LOG_LEVEL_DYNAMIC
    esp_openthread_lock_acquire(portMAX_DELAY);
    otLoggingSetLevel(OT_LOG_LEVEL_WARN);
    esp_openthread_lock_release();
#else
    esp_log_level_set("OPENTHREAD", ESP_LOG_WARN);
#endif

#if CONFIG_OPENTHREAD_CLI_ESP_EXTENSION
    esp_cli_custom_command_init();
#endif

    // Start monitoring before joining so the first role changes are captured.
    health_start(boots);
    thread_net_start();

    ESP_LOGI(TAG, "Running. Type `health` for a status report, `help` for all commands.");
}
