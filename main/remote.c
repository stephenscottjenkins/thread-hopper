/*
 * Remote monitoring over the Thread network. See remote.h.
 *
 * The UDP receive callback runs in the OpenThread task with the OpenThread lock held; it
 * only records who asked and wakes the health task. The health task builds the report
 * without the lock and then sends it with remote_serve(), so the OpenThread task never
 * does the formatting work.
 */
#include "remote.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "openthread/link.h"
#include "openthread/message.h"
#include "openthread/srp_client.h"
#include "openthread/thread.h"
#include "openthread/udp.h"

static const char *TAG = "remote";

#if CONFIG_REPEATER_REMOTE_HEALTH

#define MAX_PENDING         2
#define MIN_REQUEST_GAP_US  500000   // at most 2 requests per second are answered
#define CHUNK_MAX           1000     // fits one IPv6 packet (1280 bytes) with headers to spare
#define MIN_FREE_BUFFERS    24       // leave message buffers for traffic to and from children
#define SERVICE_TYPE        "_repeater-health._udp"

typedef struct {
    otIp6Address peer;
    otIp6Address local;
    uint16_t port;
} pending_t;

// All of these are guarded by the OpenThread lock (the receive callback runs with it held).
static otUdpSocket s_sock;
static bool s_open;
static pending_t s_pending[MAX_PENDING];
static uint8_t s_pending_count;
static int64_t s_last_request_us = -MIN_REQUEST_GAP_US;

static volatile bool s_have_pending;
static void (*s_on_request)(void);

#if CONFIG_REPEATER_REMOTE_NAME
static char s_host[64];
static otSrpClientService s_service;
static bool s_registered;
static otError s_srp_error = OT_ERROR_NONE;
static volatile bool s_name_taken;
static uint8_t s_name_suffix = 1;        // 1 = no suffix

#define MAX_NAME_SUFFIX 9
#endif

static bool is_health_request(const char *buf, uint16_t len)
{
    if (len < 6 || strncasecmp(buf, "health", 6) != 0) {
        return false;
    }
    for (uint16_t i = 6; i < len; i++) {
        if (!isspace((unsigned char)buf[i])) {
            return false;
        }
    }
    return true;
}

static void on_udp_receive(void *ctx, otMessage *msg, const otMessageInfo *info)
{
    (void)ctx;
    char buf[16];
    uint16_t offset = otMessageGetOffset(msg);
    uint16_t len = otMessageGetLength(msg) - offset;
    if (len > sizeof(buf) || otMessageRead(msg, offset, buf, len) != len || !is_health_request(buf, len)) {
        return;   // not ours: ignore silently
    }

    int64_t now = esp_timer_get_time();
    if (now - s_last_request_us < MIN_REQUEST_GAP_US || s_pending_count >= MAX_PENDING) {
        return;
    }
    s_last_request_us = now;

    pending_t *p = &s_pending[s_pending_count++];
    p->peer = info->mPeerAddr;
    p->port = info->mPeerPort;
    // Reply from the address that was asked, unless it was a multicast address.
    if (info->mSockAddr.mFields.m8[0] == 0xff) {
        memset(&p->local, 0, sizeof(p->local));
    } else {
        p->local = info->mSockAddr;
    }
    s_have_pending = true;
    if (s_on_request) {
        s_on_request();
    }
}

static bool send_chunk(otInstance *ot, const pending_t *p, const char *data, uint16_t len)
{
    otBufferInfo bi;
    otMessageGetBufferInfo(ot, &bi);
    if (bi.mFreeBuffers != 0xffff && bi.mFreeBuffers < MIN_FREE_BUFFERS) {
        ESP_LOGW(TAG, "Message buffers low (%u free); health reply skipped", bi.mFreeBuffers);
        return false;
    }

    otMessage *msg = otUdpNewMessage(ot, NULL);
    if (msg == NULL) {
        return false;
    }
    otMessageInfo info;
    memset(&info, 0, sizeof(info));
    info.mPeerAddr = p->peer;
    info.mPeerPort = p->port;
    info.mSockAddr = p->local;
    if (otMessageAppend(msg, data, len) != OT_ERROR_NONE || otUdpSend(ot, &s_sock, msg, &info) != OT_ERROR_NONE) {
        otMessageFree(msg);
        return false;
    }
    return true;
}

bool remote_pending(void)
{
    return s_have_pending;
}

void remote_serve(const char *text, size_t len)
{
    otInstance *ot = esp_openthread_get_instance();
    if (ot == NULL || !esp_openthread_lock_acquire(pdMS_TO_TICKS(1000))) {
        return;   // the request stays pending and is retried on the next cycle
    }
    for (uint8_t i = 0; i < s_pending_count; i++) {
        size_t pos = 0;
        while (pos < len) {
            size_t n = len - pos;
            if (n > CHUNK_MAX) {
                // Split after the last complete line that fits.
                n = CHUNK_MAX;
                while (n > 1 && text[pos + n - 1] != '\n') {
                    n--;
                }
                if (n <= 1) {
                    n = CHUNK_MAX;
                }
            }
            if (!send_chunk(ot, &s_pending[i], text + pos, (uint16_t)n)) {
                break;
            }
            pos += n;
        }
    }
    s_pending_count = 0;
    s_have_pending = false;
    esp_openthread_lock_release();
}

#if CONFIG_REPEATER_REMOTE_NAME
static void on_srp_update(otError err, const otSrpClientHostInfo *host, const otSrpClientService *services,
                          const otSrpClientService *removed, void *ctx)
{
    (void)services;
    (void)removed;
    (void)ctx;
    bool registered = err == OT_ERROR_NONE && host != NULL && host->mState == OT_SRP_CLIENT_ITEM_STATE_REGISTERED;
    if (registered && !s_registered) {
        ESP_LOGI(TAG, "Registered name %s.local with the border router", s_host);
    } else if (err != OT_ERROR_NONE && err != s_srp_error) {
        ESP_LOGW(TAG, "Name registration failed: %s (will retry)", otThreadErrorToString(err));
    }
    s_registered = registered;
    s_srp_error = err;
    if (err == OT_ERROR_DUPLICATED) {
        s_name_taken = true;   // handled in remote_poll(): not safe to change the name in this callback
    }
}

static void start_name_registration(otInstance *ot)
{
    otExtAddress eui;
    otLinkGetFactoryAssignedIeeeEui64(ot, &eui);
    int n = snprintf(s_host, sizeof(s_host), "%s-%02x%02x", CONFIG_REPEATER_REMOTE_NAME_PREFIX, eui.m8[6], eui.m8[7]);
    if (s_name_suffix > 1 && n > 0 && (size_t)n < sizeof(s_host)) {
        snprintf(s_host + n, sizeof(s_host) - n, "-%u", s_name_suffix);
    }

    otSrpClientSetCallback(ot, on_srp_update, NULL);
    otError err = otSrpClientSetHostName(ot, s_host);
    if (err == OT_ERROR_NONE) {
        err = otSrpClientEnableAutoHostAddress(ot);
    }
    if (err == OT_ERROR_NONE) {
        memset(&s_service, 0, sizeof(s_service));
        s_service.mName = SERVICE_TYPE;
        s_service.mInstanceName = s_host;
        s_service.mPort = CONFIG_REPEATER_REMOTE_HEALTH_PORT;
        err = otSrpClientAddService(ot, &s_service);
    }
    if (err != OT_ERROR_NONE) {
        ESP_LOGW(TAG, "Name registration not started: %s", otThreadErrorToString(err));
        return;
    }
    // Finds the SRP server in the network data (the Apple border router runs one).
    otSrpClientEnableAutoStartMode(ot, NULL, NULL);
}
#endif

/*
 * The border router keeps a name for the key that registered it, for up to 14 days. Erasing the board or
 * changing network makes a new key, so its own old name is refused: use "-2" and so on instead.
 */
void remote_poll(void)
{
#if CONFIG_REPEATER_REMOTE_NAME
    if (!s_name_taken || s_name_suffix >= MAX_NAME_SUFFIX) {
        return;
    }
    otInstance *ot = esp_openthread_get_instance();
    if (ot == NULL || !esp_openthread_lock_acquire(pdMS_TO_TICKS(1000))) {
        return;   // tried again on the next cycle
    }
    s_name_taken = false;
    s_name_suffix++;
    otSrpClientClearHostAndServices(ot);   // the client keeps pointers to s_host and s_service until now
    start_name_registration(ot);
    ESP_LOGW(TAG, "That name is still reserved on the network; trying %s.local", s_host);
    esp_openthread_lock_release();
#endif
}

void remote_start(void (*on_request)(void))
{
    otInstance *ot = esp_openthread_get_instance();
    s_on_request = on_request;
    esp_openthread_lock_acquire(portMAX_DELAY);

    otSockAddr addr;
    memset(&addr, 0, sizeof(addr));
    addr.mPort = CONFIG_REPEATER_REMOTE_HEALTH_PORT;
    otError err = otUdpOpen(ot, &s_sock, on_udp_receive, NULL);
    if (err == OT_ERROR_NONE) {
        err = otUdpBind(ot, &s_sock, &addr, OT_NETIF_THREAD_INTERNAL);
        if (err != OT_ERROR_NONE) {
            otUdpClose(ot, &s_sock);
        }
    }
    s_open = err == OT_ERROR_NONE;
    if (s_open) {
        ESP_LOGI(TAG, "Health service on UDP port %d (read-only)", CONFIG_REPEATER_REMOTE_HEALTH_PORT);
    } else {
        ESP_LOGE(TAG, "Health service could not open UDP port %d: %s", CONFIG_REPEATER_REMOTE_HEALTH_PORT,
                 otThreadErrorToString(err));
    }

#if CONFIG_REPEATER_REMOTE_NAME
    start_name_registration(ot);
#endif
    esp_openthread_lock_release();
}

void remote_status(otInstance *ot, char *buf, size_t len)
{
    const char *service = s_open ? "" : " (UDP service failed to open)";
#if CONFIG_REPEATER_REMOTE_NAME
    const char *name_state;
    char err_text[48];
    if (s_registered) {
        name_state = "name registered";
    } else if (!otSrpClientIsRunning(ot)) {
        name_state = "waiting for the border router's SRP server";
    } else if (s_srp_error != OT_ERROR_NONE) {
        snprintf(err_text, sizeof(err_text), "registration failed: %s", otThreadErrorToString(s_srp_error));
        name_state = err_text;
    } else {
        name_state = "registering name";
    }
    snprintf(buf, len, "%s.local, UDP %d, %s%s", s_host, CONFIG_REPEATER_REMOTE_HEALTH_PORT, name_state, service);
#else
    (void)ot;
    snprintf(buf, len, "UDP %d, no name registration%s", CONFIG_REPEATER_REMOTE_HEALTH_PORT, service);
#endif
}

#else // !CONFIG_REPEATER_REMOTE_HEALTH

void remote_start(void (*on_request)(void))
{
    (void)on_request;
    ESP_LOGI(TAG, "Remote health service disabled in menuconfig");
}

void remote_poll(void)
{
}

bool remote_pending(void)
{
    return false;
}

void remote_serve(const char *text, size_t len)
{
    (void)text;
    (void)len;
}

void remote_status(otInstance *ot, char *buf, size_t len)
{
    (void)ot;
    snprintf(buf, len, "disabled in menuconfig");
}

#endif
