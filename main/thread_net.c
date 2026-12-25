/*
 * Thread network provisioning and start-up.
 *
 * Credentials come from main/thread_dataset.h (git-ignored, see thread_dataset.h.example).
 * They are written to flash only when the device has no stored dataset. After that the
 * stored dataset wins, so changes the network pushes over the air (channel migration,
 * new pending dataset) survive a reboot.
 */
#include "thread_net.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "esp_console.h"
#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "openthread/dataset.h"
#include "openthread/error.h"
#include "openthread/instance.h"
#include "openthread/ip6.h"
#include "openthread/thread.h"
#include "openthread/thread_ftd.h"
#include "openthread/platform/radio.h"

#include "board.h"

// Release builds (tools/build-release) must never contain anyone's credentials.
#if !defined(REPEATER_NO_EMBEDDED_DATASET) && __has_include("thread_dataset.h")
#include "thread_dataset.h"
#endif

static const char *TAG = "thread_net";

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_dataset_hex(const char *hex, otOperationalDatasetTlvs *out)
{
    size_t len = strlen(hex);
    if (len == 0 || (len % 2) != 0 || len / 2 > sizeof(out->mTlvs)) {
        ESP_LOGE(TAG, "The dataset has invalid length %u (must be even, 2..%u chars)",
                 (unsigned)len, (unsigned)(2 * sizeof(out->mTlvs)));
        return false;
    }
    for (size_t i = 0; i < len / 2; i++) {
        int hi = hex_nibble(hex[2 * i]);
        int lo = hex_nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            ESP_LOGE(TAG, "The dataset has a non-hex character at position %u", (unsigned)(2 * i));
            return false;
        }
        out->mTlvs[i] = (uint8_t)((hi << 4) | lo);
    }
    out->mLength = (uint8_t)(len / 2);

    otOperationalDataset parsed;
    if (otDatasetParseTlvs(out, &parsed) != OT_ERROR_NONE || !parsed.mComponents.mIsNetworkKeyPresent ||
        !parsed.mComponents.mIsExtendedPanIdPresent || !parsed.mComponents.mIsChannelPresent) {
        ESP_LOGE(TAG, "This is not a complete active dataset (needs network key, ext PAN ID, channel)");
        return false;
    }
    return true;
}

#ifdef THREAD_DATASET_HEX

/* Warn when the stored network is not the one compiled into the firmware. */
static void compare_with_stored(otInstance *ot, const otOperationalDatasetTlvs *fw_tlvs)
{
    otOperationalDataset fw, stored;
    if (otDatasetParseTlvs(fw_tlvs, &fw) != OT_ERROR_NONE || otDatasetGetActive(ot, &stored) != OT_ERROR_NONE) {
        return;
    }
    if (stored.mComponents.mIsExtendedPanIdPresent &&
        memcmp(stored.mExtendedPanId.m8, fw.mExtendedPanId.m8, sizeof(fw.mExtendedPanId.m8)) != 0) {
        ESP_LOGW(TAG, "Stored network '%s' differs from the firmware dataset; keeping the stored one.",
                 stored.mComponents.mIsNetworkNamePresent ? stored.mNetworkName.m8 : "?");
        ESP_LOGW(TAG, "To switch networks run `ot factoryreset` (erases stored Thread settings).");
    }
}

#endif // THREAD_DATASET_HEX

/* Bring the interface and Thread up. Call with the OpenThread lock held. */
static otError start_thread(otInstance *ot)
{
    otError err = otIp6SetEnabled(ot, true);
    if (err != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to bring up the Thread interface: %s", otThreadErrorToString(err));
        return err;
    }
    err = otThreadSetEnabled(ot, true);
    if (err != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to start Thread: %s", otThreadErrorToString(err));
    }
    return err;
}

void thread_net_start(void)
{
    otInstance *ot = esp_openthread_get_instance();
    otError err;

    esp_openthread_lock_acquire(portMAX_DELAY);

#if CONFIG_REPEATER_ANT_SWITCH
    // Full power through the XIAO's ceramic antenna caused brownout resets in testing.
    int8_t power;
    if (!board_antenna_is_external() && otPlatRadioGetTransmitPower(ot, &power) == OT_ERROR_NONE &&
        power > CONFIG_REPEATER_INTERNAL_ANT_MAX_TX_DBM &&
        otPlatRadioSetTransmitPower(ot, CONFIG_REPEATER_INTERNAL_ANT_MAX_TX_DBM) == OT_ERROR_NONE) {
        board_set_uncapped_tx_dbm(power);
        ESP_LOGW(TAG, "Ceramic antenna in use: transmit power capped at %d dBm",
                 CONFIG_REPEATER_INTERNAL_ANT_MAX_TX_DBM);
    }
#endif

    // Set router behaviour first so it also applies if credentials are provisioned later
    // over the CLI (`ot dataset set active ...` then `ot thread start`).
    otThreadSetRouterSelectionJitter(ot, CONFIG_REPEATER_ROUTER_SELECTION_JITTER_S);
    err = otThreadSetRouterEligible(ot, true);
    if (err != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Could not make device router-eligible: %s", otThreadErrorToString(err));
    }

    bool commissioned = otDatasetIsCommissioned(ot);

#ifdef THREAD_DATASET_HEX
    otOperationalDatasetTlvs fw_dataset;
    if (parse_dataset_hex(THREAD_DATASET_HEX, &fw_dataset)) {
        if (!commissioned) {
            err = otDatasetSetActiveTlvs(ot, &fw_dataset);
            if (err == OT_ERROR_NONE) {
                commissioned = true;
                ESP_LOGI(TAG, "Provisioned network credentials from firmware (first boot)");
            } else {
                ESP_LOGE(TAG, "Failed to store dataset: %s", otThreadErrorToString(err));
            }
        } else {
            compare_with_stored(ot, &fw_dataset);
            ESP_LOGI(TAG, "Using stored network credentials");
        }
    }
#else
    if (commissioned) {
        ESP_LOGI(TAG, "Using stored network credentials");
    }
#endif

    if (!commissioned) {
        ESP_LOGW(TAG, "No Thread network credentials. Provision with:");
        ESP_LOGW(TAG, "  provision begin ; provision add <hex> (repeat for long datasets) ; provision commit");
        ESP_LOGW(TAG, "or create main/thread_dataset.h (see thread_dataset.h.example) and reflash.");
        esp_openthread_lock_release();
        return;
    }

    if (start_thread(ot) == OT_ERROR_NONE) {
        ESP_LOGI(TAG, "Thread started; attaching to the network (router selection jitter %d s)",
                 CONFIG_REPEATER_ROUTER_SELECTION_JITTER_S);
    }

    esp_openthread_lock_release();
}

void thread_net_restart(void)
{
    otInstance *ot = esp_openthread_get_instance();
    if (ot == NULL || !esp_openthread_lock_acquire(pdMS_TO_TICKS(2000))) {
        return;
    }
    if (otDatasetIsCommissioned(ot)) {
        otThreadSetEnabled(ot, false);
        otIp6SetEnabled(ot, false);
        start_thread(ot);
    }
    esp_openthread_lock_release();
}

#if CONFIG_OPENTHREAD_CLI

/*
 * `provision`: set the network over the console. The console line is limited to 256 characters
 * and a dataset can be 508, so it is sent in pieces. Replies start with "PROVISION" so the web
 * flasher can read them. Never print the dataset: it contains the network key.
 */
static char s_prov_hex[2 * OT_OPERATIONAL_DATASET_MAX_LENGTH + 1];
static size_t s_prov_len;

static void provision_clear(void)
{
    memset(s_prov_hex, 0, sizeof(s_prov_hex));
    s_prov_len = 0;
}

/* Leave any current network and forget it, so nothing from it mixes with the new one, then join. */
static otError switch_network(const otOperationalDatasetTlvs *tlvs)
{
    otInstance *ot = esp_openthread_get_instance();
    if (ot == NULL || !esp_openthread_lock_acquire(pdMS_TO_TICKS(2000))) {
        return OT_ERROR_BUSY;
    }
    otError err = otThreadSetEnabled(ot, false);
    if (err == OT_ERROR_NONE) {
        err = otIp6SetEnabled(ot, false);
    }
    if (err == OT_ERROR_NONE) {
        err = otInstanceErasePersistentInfo(ot);
    }
    if (err == OT_ERROR_NONE) {
        err = otDatasetSetActiveTlvs(ot, tlvs);
    }
    if (err == OT_ERROR_NONE) {
        err = start_thread(ot);
    }
    esp_openthread_lock_release();
    return err;
}

typedef struct {
    otOperationalDatasetTlvs tlvs;
    otError err;
    SemaphoreHandle_t done;
} provision_job_t;

static void provision_task(void *arg)
{
    provision_job_t *job = arg;
    job->err = switch_network(&job->tlvs);
    xSemaphoreGive(job->done);
    vTaskDelete(NULL);
}

static int provision_commit(void)
{
    // In its own task: the console task's 4 KB stack is too tight for Thread start-up plus flash writes.
    provision_job_t *job = calloc(1, sizeof(*job));
    if (job == NULL) {
        printf("PROVISION ERROR out of memory\n");
        return 1;
    }
    bool valid = parse_dataset_hex(s_prov_hex, &job->tlvs);
    provision_clear();
    const char *problem = NULL;
    if (!valid) {
        problem = "invalid dataset";
    } else if ((job->done = xSemaphoreCreateBinary()) == NULL ||
               xTaskCreate(provision_task, "provision", 8192, job, 3, NULL) != pdPASS) {
        problem = "out of memory";
    } else {
        xSemaphoreTake(job->done, portMAX_DELAY);   // the task always finishes: its only wait has a time limit
        if (job->err != OT_ERROR_NONE) {
            problem = otThreadErrorToString(job->err);
        }
    }
    if (job->done != NULL) {
        vSemaphoreDelete(job->done);
    }
    memset(job, 0, sizeof(*job));
    free(job);

    if (problem != NULL) {
        printf("PROVISION ERROR %s\n", problem);
        return 1;
    }
    printf("PROVISION OK\n");
    return 0;
}

static int cmd_provision(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "begin") == 0) {
        provision_clear();
        printf("PROVISION READY\n");
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "add") == 0) {
        size_t n = strlen(argv[2]);
        if (s_prov_len + n >= sizeof(s_prov_hex)) {
            provision_clear();
            printf("PROVISION ERROR dataset too long\n");
            return 1;
        }
        memcpy(s_prov_hex + s_prov_len, argv[2], n + 1);
        s_prov_len += n;
        printf("PROVISION ADDED %u\n", (unsigned)s_prov_len);
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "commit") == 0) {
        return provision_commit();
    }
    printf("Usage: provision begin | provision add <hex> | provision commit\n");
    return 1;
}

void thread_net_register_commands(void)
{
    const esp_console_cmd_t cmd = {
        .command = "provision",
        .help = "Join a Thread network: provision begin, provision add <hex> (repeat), provision commit",
        .func = &cmd_provision,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}

#else

void thread_net_register_commands(void)
{
}

#endif // CONFIG_OPENTHREAD_CLI
