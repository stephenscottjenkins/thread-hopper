/*
 * Remote monitoring over the Thread network.
 *
 *  - A read-only UDP service: send the text "health" to UDP port
 *    CONFIG_REPEATER_REMOTE_HEALTH_PORT and the repeater answers with the same report as
 *    the `health` console command. It accepts no other requests and changes nothing.
 *  - Registers a stable name (<prefix>-<last 4 hex digits of the chip's EUI-64>) with the
 *    network's SRP server (on Apple border routers this makes <name>.local resolvable
 *    from the home Wi-Fi/Ethernet network) and advertises the service as
 *    _repeater-health._udp so tools/repeater-health can find every repeater.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "openthread/instance.h"

/**
 * Open the UDP service and start name registration. Call after esp_openthread_start().
 *
 * @param on_request Called (from the OpenThread task) when a valid request arrives; it should
 *                   wake the task that builds the report and calls remote_serve().
 */
void remote_start(void (*on_request)(void));

/** True if a request is waiting for a reply. */
bool remote_pending(void);

/** Send `text` to every waiting requester. Takes the OpenThread lock itself. */
void remote_serve(const char *text, size_t len);

/** Call every couple of seconds: picks another network name if this one is taken. */
void remote_poll(void);

/** One-line status for reports ("thread-repeater-9ee8.local, UDP 4747, name registered").
 *  Call with the OpenThread lock held. */
void remote_status(otInstance *ot, char *buf, size_t len);
