/*
 * Board-specific GPIO: antenna RF switch and status LED.
 */
#include "board.h"

#include "sdkconfig.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "board";

// A Kconfig bool that is off is not defined at all, so map it to 0/1 here.
#if CONFIG_REPEATER_STATUS_LED_ACTIVE_LOW
#define LED_ACTIVE_LOW 1
#else
#define LED_ACTIVE_LOW 0
#endif

static void configure_output(int gpio, int level)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << gpio,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    // Set the level before switching to output so the pin never glitches.
    ESP_ERROR_CHECK(gpio_set_level(gpio, level));
    ESP_ERROR_CHECK(gpio_config(&cfg));
    ESP_ERROR_CHECK(gpio_set_level(gpio, level));
}

#if CONFIG_REPEATER_ANT_SWITCH
#if CONFIG_REPEATER_ANTENNA_EXTERNAL
static volatile bool s_antenna_external = true;
#else
static volatile bool s_antenna_external = false;
#endif
#endif

#if CONFIG_REPEATER_ANT_SWITCH
#define NVS_NAMESPACE   "repeater"
#define NVS_KEY_ANTENNA "ant_ext"   // 1 = external, 0 = ceramic; absent = menuconfig choice

static void load_saved_antenna(void)
{
    nvs_handle_t h;
    uint8_t external;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, NVS_KEY_ANTENNA, &external) == ESP_OK) {
            s_antenna_external = external != 0;
        }
        nvs_close(h);
    }
}
#endif

bool board_antenna_save(void)
{
#if CONFIG_REPEATER_ANT_SWITCH
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    bool ok = nvs_set_u8(h, NVS_KEY_ANTENNA, s_antenna_external ? 1 : 0) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
#else
    return false;
#endif
}

void board_init(void)
{
#if CONFIG_REPEATER_ANT_SWITCH
    load_saved_antenna();
    // Power the RF switch (active LOW), then select the antenna.
    configure_output(CONFIG_REPEATER_RF_SWITCH_EN_GPIO, 0);
    configure_output(CONFIG_REPEATER_ANT_SELECT_GPIO, s_antenna_external ? 1 : 0);
    ESP_LOGI(TAG, "%s antenna selected (RF switch GPIO%d=LOW, select GPIO%d=%s)",
             s_antenna_external ? "External" : "Internal (ceramic)", CONFIG_REPEATER_RF_SWITCH_EN_GPIO,
             CONFIG_REPEATER_ANT_SELECT_GPIO, s_antenna_external ? "HIGH" : "LOW");
#else
    ESP_LOGI(TAG, "Using the board's default antenna");
#endif

#if CONFIG_REPEATER_STATUS_LED
    configure_output(CONFIG_REPEATER_STATUS_LED_GPIO, LED_ACTIVE_LOW ? 1 : 0);   // start with the LED off
#endif
}

bool board_antenna_switchable(void)
{
#if CONFIG_REPEATER_ANT_SWITCH
    return true;
#else
    return false;
#endif
}

bool board_antenna_set_external(bool external)
{
#if CONFIG_REPEATER_ANT_SWITCH
    // The switch stays powered (GPIO3 LOW); only the select line changes.
    if (gpio_set_level(CONFIG_REPEATER_ANT_SELECT_GPIO, external ? 1 : 0) != ESP_OK) {
        return false;
    }
    s_antenna_external = external;
    ESP_LOGW(TAG, "Antenna switched to %s (GPIO%d=%s)", external ? "EXTERNAL (U.FL)" : "INTERNAL (ceramic)",
             CONFIG_REPEATER_ANT_SELECT_GPIO, external ? "HIGH" : "LOW");
    return true;
#else
    (void)external;
    return false;
#endif
}

static int8_t s_uncapped_tx_dbm = BOARD_TX_NOT_CAPPED;

void board_set_uncapped_tx_dbm(int8_t dbm)
{
    s_uncapped_tx_dbm = dbm;
}

int8_t board_get_uncapped_tx_dbm(void)
{
    return s_uncapped_tx_dbm;
}

bool board_antenna_is_external(void)
{
#if CONFIG_REPEATER_ANT_SWITCH
    return s_antenna_external;
#else
    return false;
#endif
}

const char *board_antenna_name(void)
{
#if CONFIG_REPEATER_ANT_SWITCH
    return s_antenna_external ? "external (U.FL)" : "internal (ceramic)";
#else
    return "board default (switch not configured)";
#endif
}

void board_status_led_set(bool on)
{
#if CONFIG_REPEATER_STATUS_LED
    bool level = LED_ACTIVE_LOW ? !on : on;
    gpio_set_level(CONFIG_REPEATER_STATUS_LED_GPIO, level);
#else
    (void)on;
#endif
}
