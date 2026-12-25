/*
 * Health monitoring: answers "is the repeater working?"
 *
 *  - Status LED blink pattern (see Kconfig help / README)
 *  - One-line heartbeat log every CONFIG_REPEATER_HEARTBEAT_INTERVAL_S seconds
 *  - Immediate log on every role change
 *  - `health` console command with a full report and a plain-language verdict
 *  - The same report over the network on request (remote.h)
 *  - Restarts the chip if the OpenThread task stops responding
 */
#pragma once

#include <stdint.h>

/**
 * Start the health and LED tasks, the remote health service, and register the `health`
 * console command.
 * Call after esp_openthread_start() and before thread_net_start().
 *
 * @param boot_count Number of boots recorded in NVS (shown in reports).
 */
void health_start(uint32_t boot_count);
