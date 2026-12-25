/*
 * SPDX-License-Identifier: CC0-1.0
 *
 * OpenThread platform configuration for chips with a native IEEE 802.15.4 radio.
 */
#pragma once

#include "soc/soc_caps.h"
#include "esp_openthread_types.h"

#if !SOC_IEEE802154_SUPPORTED
#error "This firmware needs a chip with an 802.15.4 radio (ESP32-C6, ESP32-H2, ESP32-C5)."
#endif

#define ESP_OPENTHREAD_DEFAULT_RADIO_CONFIG()   \
    {                                           \
        .radio_mode = RADIO_MODE_NATIVE,        \
    }

#define ESP_OPENTHREAD_DEFAULT_HOST_CONFIG()                    \
    {                                                           \
        .host_connection_mode = HOST_CONNECTION_MODE_NONE,      \
    }

#define ESP_OPENTHREAD_DEFAULT_PORT_CONFIG()    \
    {                                           \
        .storage_partition_name = "nvs",        \
        .netif_queue_size = 10,                 \
        .task_queue_size = 10,                  \
    }
