/*
 * Board-specific GPIO: antenna RF switch and status LED.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Configure antenna switch and status LED. Call after NVS is ready and before the radio starts. */
void board_init(void);

/** True when the firmware controls the XIAO RF switch (REPEATER_ANT_SWITCH). */
bool board_antenna_switchable(void);

/**
 * Select the external (U.FL) or internal (ceramic) antenna at runtime. Not saved unless
 * board_antenna_save() is called. Returns false if not switchable.
 */
bool board_antenna_set_external(bool external);

/** Save the antenna in use, so every boot starts on it instead of the menuconfig choice. */
bool board_antenna_save(void);

/**
 * Transmit power to restore when leaving the ceramic antenna's power cap.
 * BOARD_TX_NOT_CAPPED when no cap is in force. Call only while holding the OpenThread lock.
 */
#define BOARD_TX_NOT_CAPPED INT8_MIN
void board_set_uncapped_tx_dbm(int8_t dbm);
int8_t board_get_uncapped_tx_dbm(void);

/** True when the XIAO switch is controlled and set to the external (U.FL) antenna. */
bool board_antenna_is_external(void);

/** Human-readable name of the antenna in use. */
const char *board_antenna_name(void);

/** Turn the status LED on or off (no-op when the LED is disabled in Kconfig). */
void board_status_led_set(bool on);
