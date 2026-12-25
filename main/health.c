/*
 * Health monitoring: answers "is the repeater working?"
 *
 * All OpenThread reads happen in take_snapshot() while holding the OpenThread lock;
 * logging and printing happen afterwards from the copied snapshot so the OpenThread
 * task is never blocked on console output.
 */
#include "health.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdkconfig.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_types.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "openthread/dataset.h"
#include "openthread/instance.h"
#include "openthread/link.h"
#include "openthread/netdata.h"
#include "openthread/platform/radio.h"
#include "openthread/thread.h"
#include "openthread/thread_ftd.h"

#if CONFIG_OPENTHREAD_CLI
#include "esp_console.h"
#endif

#include "board.h"
#include "recovery.h"
#include "remote.h"

static const char *TAG = "health";

#define MAX_NEIGHBORS       24
#define SNAPSHOT_PERIOD_MS  2000
#define LOCK_WAIT_MS        2000
#define STARTUP_GRACE_S     10
#define ROUTER_SETTLE_S     30  // a new router needs a few seconds to link to its neighbor routers
#define REPORT_MAX          4096

// ----------------------------------------------------------------------------
// Types
// ----------------------------------------------------------------------------

typedef enum {
    HEALTH_STARTING,
    HEALTH_NO_DATASET,
    HEALTH_SEARCHING,
    HEALTH_JOINING,
    HEALTH_OK,
    HEALTH_DEGRADED,
} health_state_t;

typedef struct {
    uint16_t rloc16;
    int8_t avg_rssi;
    int8_t last_rssi;
    uint8_t lqi;
    uint32_t age_s;
    bool is_child;
    bool rx_on_when_idle;
} neighbor_t;

typedef struct {
    bool commissioned;
    otDeviceRole role;
    uint16_t rloc16;
    uint8_t leader_id;
    uint32_t partition_id;
    uint8_t channel;
    uint16_t panid;
    char netname[OT_NETWORK_NAME_MAX_SIZE + 1];
    otExtAddress ext_addr;
    bool tx_power_ok;
    int8_t tx_power;

    uint8_t router_count;       // allocated router IDs (only known as router/leader)
    uint16_t neighbor_total;
    uint16_t router_neighbors;
    uint16_t children;
    uint16_t max_children;
    bool have_router_link;
    int8_t best_router_rssi;
    uint8_t neighbor_count;     // entries stored in neighbors[]
    neighbor_t neighbors[MAX_NEIGHBORS];

    bool border_router;         // the network data lists a way out of the Thread network

    bool parent_ok;
    uint16_t parent_rloc16;
    int8_t parent_avg_rssi;
    int8_t parent_last_rssi;

    otMleCounters mle;
    uint32_t mac_tx_total, mac_tx_retry, mac_tx_err_cca, mac_tx_no_ack_drop;
    uint32_t mac_rx_total, mac_rx_err_fcs;

    char remote[112];           // remote monitoring status line
} snapshot_t;

/* Problem codes, shown on the LED as that many flashes on a dark background. */
enum {
    LED_PROBLEM_NONE = 0,
    LED_PROBLEM_WEAK_LINK = 1,      // linked to the mesh, but the best router link is weak
    LED_PROBLEM_NOT_REPEATING = 2,  // stuck as a child (REED) or a router with no router neighbors
    LED_PROBLEM_SPLIT = 3,          // no border router: alone in its own partition, or the border router is gone
    LED_PROBLEM_NO_CREDENTIALS = 4, // no Thread network dataset stored
};

typedef struct {
    health_state_t state;
    uint8_t led_problem;        // LED_PROBLEM_* (only for DEGRADED / NO_DATASET)
    char reason[160];
} verdict_t;

// ----------------------------------------------------------------------------
// State
// ----------------------------------------------------------------------------

static TaskHandle_t s_health_task;
static SemaphoreHandle_t s_role_mtx;            // guards s_role / s_role_since_us
static otDeviceRole s_role = OT_DEVICE_ROLE_DISABLED;
static int64_t s_role_since_us;
static volatile health_state_t s_led_state = HEALTH_STARTING;
static volatile uint16_t s_led_children;     // healthy pattern shows how many devices use this router
static volatile uint8_t s_led_problem;       // problem pattern shows which problem
static uint32_t s_boot_count;
static snapshot_t s_task_snapshot;              // used only by the health task

// ----------------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------------

static const char *state_name(health_state_t s)
{
    switch (s) {
    case HEALTH_STARTING:   return "STARTING";
    case HEALTH_NO_DATASET: return "NO-CREDENTIALS";
    case HEALTH_SEARCHING:  return "SEARCHING";
    case HEALTH_JOINING:    return "JOINING";
    case HEALTH_OK:         return "OK";
    case HEALTH_DEGRADED:   return "DEGRADED";
    default:                return "?";
    }
}

static const char *reset_reason_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:   return "power-on";
    case ESP_RST_EXT:       return "external pin";
    case ESP_RST_SW:        return "software restart";
    case ESP_RST_PANIC:     return "CRASH (panic)";
    case ESP_RST_INT_WDT:   return "CRASH (interrupt watchdog)";
    case ESP_RST_TASK_WDT:  return "CRASH (task watchdog)";
    case ESP_RST_WDT:       return "CRASH (other watchdog)";
    case ESP_RST_CPU_LOCKUP: return "CRASH (CPU lockup)";
    case ESP_RST_PWR_GLITCH: return "POWER GLITCH (weak power supply)";
    case ESP_RST_EFUSE:     return "eFuse error";
    case ESP_RST_DEEPSLEEP: return "deep sleep wake";
    case ESP_RST_BROWNOUT:  return "BROWNOUT (weak power supply)";
    case ESP_RST_SDIO:      return "SDIO";
    case ESP_RST_USB:       return "USB";
    case ESP_RST_JTAG:      return "JTAG";
    default:                return "unknown";
    }
}

static void fmt_duration(char *buf, size_t len, int64_t secs)
{
    if (secs < 0) secs = 0;
    if (secs >= 86400) {
        snprintf(buf, len, "%" PRId64 "d%02" PRId64 "h", secs / 86400, (secs % 86400) / 3600);
    } else if (secs >= 3600) {
        snprintf(buf, len, "%" PRId64 "h%02" PRId64 "m", secs / 3600, (secs % 3600) / 60);
    } else if (secs >= 60) {
        snprintf(buf, len, "%" PRId64 "m%02" PRId64 "s", secs / 60, secs % 60);
    } else {
        snprintf(buf, len, "%" PRId64 "s", secs);
    }
}

static int64_t uptime_s(void)
{
    return esp_timer_get_time() / 1000000;
}

static bool is_attached(otDeviceRole role)
{
    return role == OT_DEVICE_ROLE_CHILD || role == OT_DEVICE_ROLE_ROUTER || role == OT_DEVICE_ROLE_LEADER;
}

static bool is_router(otDeviceRole role)
{
    return role == OT_DEVICE_ROLE_ROUTER || role == OT_DEVICE_ROLE_LEADER;
}

/* Seconds spent in the current role, or 0 if `role` is not the tracked role. */
static int64_t seconds_in_role(otDeviceRole role)
{
    int64_t secs = 0;
    xSemaphoreTake(s_role_mtx, portMAX_DELAY);
    if (role == s_role) {
        secs = (esp_timer_get_time() - s_role_since_us) / 1000000;
    }
    xSemaphoreGive(s_role_mtx);
    return secs;
}

/* True when another device in this Thread network is a border router (prefix or route to elsewhere). */
static bool has_border_router(otInstance *ot)
{
    uint16_t self = otThreadGetRloc16(ot);
    otNetworkDataIterator it = OT_NETWORK_DATA_ITERATOR_INIT;
    otBorderRouterConfig prefix;
    while (otNetDataGetNextOnMeshPrefix(ot, &it, &prefix) == OT_ERROR_NONE) {
        if (prefix.mRloc16 != self) {
            return true;
        }
    }
    it = OT_NETWORK_DATA_ITERATOR_INIT;
    otExternalRouteConfig route;
    while (otNetDataGetNextRoute(ot, &it, &route) == OT_ERROR_NONE) {
        if (route.mRloc16 != self) {
            return true;
        }
    }
    return false;
}

// ----------------------------------------------------------------------------
// Snapshot (the only place OpenThread is touched)
// ----------------------------------------------------------------------------

static bool take_snapshot(snapshot_t *s, TickType_t wait)
{
    otInstance *ot = esp_openthread_get_instance();
    if (ot == NULL || !esp_openthread_lock_acquire(wait)) {
        return false;
    }

    memset(s, 0, sizeof(*s));
    s->commissioned = otDatasetIsCommissioned(ot);
    s->role = otThreadGetDeviceRole(ot);
    s->rloc16 = otThreadGetRloc16(ot);
    s->channel = otLinkGetChannel(ot);
    s->panid = otLinkGetPanId(ot);
    const char *name = otThreadGetNetworkName(ot);
    strlcpy(s->netname, name ? name : "", sizeof(s->netname));
    const otExtAddress *ext = otLinkGetExtendedAddress(ot);
    if (ext) {
        s->ext_addr = *ext;
    }
    s->tx_power_ok = otPlatRadioGetTransmitPower(ot, &s->tx_power) == OT_ERROR_NONE;
    s->max_children = otThreadGetMaxAllowedChildren(ot);

    if (is_attached(s->role)) {
        s->leader_id = otThreadGetLeaderRouterId(ot);
        s->partition_id = otThreadGetPartitionId(ot);
        s->border_router = has_border_router(ot);
    }

    if (is_router(s->role)) {
        uint8_t max_id = otThreadGetMaxRouterId(ot);
        for (uint16_t id = 0; id <= max_id; id++) {
            otRouterInfo ri;
            if (otThreadGetRouterInfo(ot, id, &ri) == OT_ERROR_NONE && ri.mAllocated) {
                s->router_count++;
            }
        }
    }

    otNeighborInfoIterator it = OT_NEIGHBOR_INFO_ITERATOR_INIT;
    otNeighborInfo ni;
    while (otThreadGetNextNeighborInfo(ot, &it, &ni) == OT_ERROR_NONE) {
        s->neighbor_total++;
        if (ni.mIsChild) {
            s->children++;
        } else {
            s->router_neighbors++;
            // 127 (OT_RADIO_RSSI_INVALID) means no average yet; it must not count as a strong link.
            if (ni.mAverageRssi != OT_RADIO_RSSI_INVALID &&
                (!s->have_router_link || ni.mAverageRssi > s->best_router_rssi)) {
                s->best_router_rssi = ni.mAverageRssi;
                s->have_router_link = true;
            }
        }
        if (s->neighbor_count < MAX_NEIGHBORS) {
            neighbor_t *n = &s->neighbors[s->neighbor_count++];
            n->rloc16 = ni.mRloc16;
            n->avg_rssi = ni.mAverageRssi;
            n->last_rssi = ni.mLastRssi;
            n->lqi = ni.mLinkQualityIn;
            n->age_s = ni.mAge;
            n->is_child = ni.mIsChild;
            n->rx_on_when_idle = ni.mRxOnWhenIdle;
        }
    }

    if (s->role == OT_DEVICE_ROLE_CHILD) {
        otRouterInfo parent;
        if (otThreadGetParentInfo(ot, &parent) == OT_ERROR_NONE) {
            s->parent_ok = true;
            s->parent_rloc16 = parent.mRloc16;
            otThreadGetParentAverageRssi(ot, &s->parent_avg_rssi);
            otThreadGetParentLastRssi(ot, &s->parent_last_rssi);
        }
    }

    const otMleCounters *mle = otThreadGetMleCounters(ot);
    if (mle) {
        s->mle = *mle;
    }
    const otMacCounters *mac = otLinkGetCounters(ot);
    if (mac) {
        s->mac_tx_total = mac->mTxTotal;
        s->mac_tx_retry = mac->mTxRetry;
        s->mac_tx_err_cca = mac->mTxErrCca;
        s->mac_tx_no_ack_drop = mac->mTxDirectMaxRetryExpiry;
        s->mac_rx_total = mac->mRxTotal;
        s->mac_rx_err_fcs = mac->mRxErrFcs;
    }

    remote_status(ot, s->remote, sizeof(s->remote));

    esp_openthread_lock_release();
    return true;
}

// ----------------------------------------------------------------------------
// Verdict
// ----------------------------------------------------------------------------

/*
 * Not connected to the rest of the network, so restarting costs nothing and might help. Being a
 * child is fine (the network may have enough routers), and so is a mesh whose border router is off.
 */
static bool is_cut_off(const snapshot_t *s)
{
    if (!s->commissioned || s->role == OT_DEVICE_ROLE_CHILD) {
        return false;
    }
    if (s->role == OT_DEVICE_ROLE_LEADER && s->router_count <= 1) {
        return !s->border_router;   // a border router can briefly be our child after it restarts
    }
    return !is_router(s->role) || s->router_neighbors == 0;
}

static void evaluate(const snapshot_t *s, int64_t in_role_s, verdict_t *v)
{
    char dur[16];
    fmt_duration(dur, sizeof(dur), in_role_s);
    v->led_problem = LED_PROBLEM_NONE;

    if (!s->commissioned) {
        v->state = HEALTH_NO_DATASET;
        v->led_problem = LED_PROBLEM_NO_CREDENTIALS;
        snprintf(v->reason, sizeof(v->reason),
                 "no network credentials; provision with `ot dataset set active <hex>` or thread_dataset.h");
        return;
    }

    switch (s->role) {
    case OT_DEVICE_ROLE_DISABLED:
        if (uptime_s() < STARTUP_GRACE_S) {
            v->state = HEALTH_STARTING;
            snprintf(v->reason, sizeof(v->reason), "starting up");
        } else {
            v->state = HEALTH_SEARCHING;
            snprintf(v->reason, sizeof(v->reason), "Thread is not running; check the boot log for start errors");
        }
        return;

    case OT_DEVICE_ROLE_DETACHED:
        v->state = HEALTH_SEARCHING;
        snprintf(v->reason, sizeof(v->reason),
                 "detached for %s, looking for the network (check credentials, antenna, distance to other Thread devices)",
                 dur);
        return;

    case OT_DEVICE_ROLE_CHILD: {
        char parent[24] = "parent RSSI unknown";
        if (s->parent_ok) {
            snprintf(parent, sizeof(parent), "parent %d dBm", s->parent_avg_rssi);
        }
        if (in_role_s < CONFIG_REPEATER_CHILD_GRACE_S) {
            v->state = HEALTH_JOINING;
            snprintf(v->reason, sizeof(v->reason),
                     "attached as child for %s (%s); will request router role shortly", dur, parent);
        } else {
            v->state = HEALTH_DEGRADED;
            v->led_problem = LED_PROBLEM_NOT_REPEATING;
            snprintf(v->reason, sizeof(v->reason),
                     "still a child after %s (%s); the network may already have enough routers, "
                     "so this device is a REED and is not repeating", dur, parent);
        }
        return;
    }

    case OT_DEVICE_ROLE_ROUTER:
    case OT_DEVICE_ROLE_LEADER:
        if (s->role == OT_DEVICE_ROLE_ROUTER && in_role_s < ROUTER_SETTLE_S &&
            (s->router_neighbors == 0 || !s->have_router_link)) {
            // Just promoted: link requests to neighbor routers are still being answered.
            v->state = HEALTH_JOINING;
            snprintf(v->reason, sizeof(v->reason), "became a router %s ago; linking to neighbor routers", dur);
        } else if (s->role == OT_DEVICE_ROLE_LEADER && s->router_count <= 1 && s->border_router) {
            v->state = HEALTH_JOINING;
            snprintf(v->reason, sizeof(v->reason),
                     "the border router is attached to this repeater; waiting for it to become a router");
        } else if (s->role == OT_DEVICE_ROLE_LEADER && s->router_count <= 1) {
            // Checked first: a repeater alone in its own network has no router neighbors either.
            v->state = HEALTH_DEGRADED;
            v->led_problem = LED_PROBLEM_SPLIT;
            snprintf(v->reason, sizeof(v->reason),
                     "leader of a one-router partition; split from your home network");
        } else if (s->router_neighbors == 0) {
            v->state = HEALTH_DEGRADED;
            v->led_problem = LED_PROBLEM_NOT_REPEATING;
            snprintf(v->reason, sizeof(v->reason),
                     "router with no router neighbors; not linked to the rest of the mesh");
        } else if (!s->border_router) {
            v->state = HEALTH_DEGRADED;
            v->led_problem = LED_PROBLEM_SPLIT;
            snprintf(v->reason, sizeof(v->reason),
                     "no border router in the Thread network; check that your Apple TV, HomePod or hub is on");
        } else if (!s->have_router_link) {
            v->state = HEALTH_JOINING;
            snprintf(v->reason, sizeof(v->reason), "router; measuring link quality to %u neighbor router(s)",
                     s->router_neighbors);
        } else if (s->best_router_rssi < CONFIG_REPEATER_WEAK_RSSI_DBM) {
            v->state = HEALTH_DEGRADED;
            v->led_problem = LED_PROBLEM_WEAK_LINK;
            snprintf(v->reason, sizeof(v->reason),
                     "best router link is weak (%d dBm); move closer or check the antenna", s->best_router_rssi);
        } else {
            v->state = HEALTH_OK;
            snprintf(v->reason, sizeof(v->reason),
                     "repeating: %s linked to %u router(s) (best %d dBm), serving %u child(ren)",
                     s->role == OT_DEVICE_ROLE_LEADER ? "leader" : "router", s->router_neighbors,
                     s->best_router_rssi, s->children);
        }
        return;

    default:
        v->state = HEALTH_DEGRADED;
        v->led_problem = LED_PROBLEM_NOT_REPEATING;
        snprintf(v->reason, sizeof(v->reason), "unknown role %d", (int)s->role);
        return;
    }
}

// ----------------------------------------------------------------------------
// Output
// ----------------------------------------------------------------------------

static void log_heartbeat(const snapshot_t *s, const verdict_t *v)
{
    char up[16];
    fmt_duration(up, sizeof(up), uptime_s());
    unsigned heap_k = (unsigned)(esp_get_free_heap_size() / 1024);
    unsigned min_heap_k = (unsigned)(esp_get_minimum_free_heap_size() / 1024);

    char detail[96];
    if (is_router(s->role)) {
        char best[16] = "none";
        if (s->have_router_link) {
            snprintf(best, sizeof(best), "%d dBm", s->best_router_rssi);
        }
        snprintf(detail, sizeof(detail), "routers %u | links %u (best %s) | children %u/%u", s->router_count,
                 s->router_neighbors, best, s->children, s->max_children);
    } else if (s->role == OT_DEVICE_ROLE_CHILD && s->parent_ok) {
        snprintf(detail, sizeof(detail), "parent 0x%04x %d dBm", s->parent_rloc16, s->parent_avg_rssi);
    } else {
        snprintf(detail, sizeof(detail), "attach attempts %u", s->mle.mAttachAttempts);
    }

    esp_log_level_t lvl = (v->state == HEALTH_OK || v->state == HEALTH_JOINING || v->state == HEALTH_STARTING)
                          ? ESP_LOG_INFO : ESP_LOG_WARN;
    ESP_LOG_LEVEL(lvl, TAG, "HEALTH %s | %s 0x%04x | %s | ch %u | up %s | heap %uk (min %uk)", state_name(v->state),
                  otThreadDeviceRoleToString(s->role), s->rloc16, detail, s->channel, up, heap_k, min_heap_k);
}

typedef struct {
    char *buf;
    size_t cap;   // > 0
    size_t len;
} textbuf_t;

static void tb_printf(textbuf_t *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void tb_printf(textbuf_t *t, const char *fmt, ...)
{
    if (t->len + 1 >= t->cap) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t->buf + t->len, t->cap - t->len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        t->len += (size_t)n;
        if (t->len >= t->cap) {
            t->len = t->cap - 1;   // truncated
        }
    }
}

/* The full report shown by `health` and sent to remote requesters. Returns its length. */
static size_t build_report(char *buf, size_t cap, const snapshot_t *s, const verdict_t *v, int64_t in_role_s)
{
    textbuf_t tb = {.buf = buf, .cap = cap, .len = 0};
    textbuf_t *t = &tb;
    buf[0] = '\0';
    char up[16], in_role[16];
    fmt_duration(up, sizeof(up), uptime_s());
    fmt_duration(in_role, sizeof(in_role), in_role_s);
    const esp_app_desc_t *app = esp_app_get_description();

    tb_printf(t, "=== Thread Router Repeater health ===\n");
    tb_printf(t, "Verdict   : %s: %s\n", state_name(v->state), v->reason);
    tb_printf(t, "Firmware  : %s (ESP-IDF %s)\n", app->version, app->idf_ver);
    tb_printf(t, "OpenThread: %s\n", otGetVersionString());
    tb_printf(t, "Uptime    : %s   boots: %" PRIu32 "   last reset: %s\n", up, s_boot_count,
           reset_reason_name(esp_reset_reason()));
    if (recovery_last_cause()) {
        tb_printf(t, "Restarted : by itself, %s\n", recovery_last_cause());
    }
    tb_printf(t, "Heap      : %u KB free, %u KB lowest since boot\n", (unsigned)(esp_get_free_heap_size() / 1024),
           (unsigned)(esp_get_minimum_free_heap_size() / 1024));

    tb_printf(t, "--- Thread ---\n");
    tb_printf(t, "Role      : %s for %s   RLOC16 0x%04x", otThreadDeviceRoleToString(s->role), in_role, s->rloc16);
    if (is_router(s->role)) {
        tb_printf(t, " (router id %u)", s->rloc16 >> 10);
    }
    tb_printf(t, "\n");
    tb_printf(t, "Network   : '%s'  channel %u  PAN 0x%04x", s->netname, s->channel, s->panid);
    if (is_attached(s->role)) {
        tb_printf(t, "  partition 0x%08" PRIx32 "  leader id %u", s->partition_id, s->leader_id);
    }
    tb_printf(t, "\n");
    tb_printf(t, "Ext addr  : ");
    for (size_t i = 0; i < sizeof(s->ext_addr.m8); i++) {
        tb_printf(t, "%02x", s->ext_addr.m8[i]);
    }
    tb_printf(t, "   (find this in your border router's `router table`)\n");
    if (s->tx_power_ok) {
        tb_printf(t, "TX power  : %d dBm\n", s->tx_power);
    }
    tb_printf(t, "Antenna   : %s\n", board_antenna_name());
    tb_printf(t, "Remote    : %s\n", s->remote);
    if (is_router(s->role)) {
        tb_printf(t, "Routers   : %u in network, %u linked to this one\n", s->router_count, s->router_neighbors);
        tb_printf(t, "Children  : %u / %u\n", s->children, s->max_children);
    }
    if (s->role == OT_DEVICE_ROLE_CHILD && s->parent_ok) {
        tb_printf(t, "Parent    : 0x%04x  avg %d dBm  last %d dBm\n", s->parent_rloc16, s->parent_avg_rssi,
               s->parent_last_rssi);
    }

    if (s->neighbor_count > 0) {
        tb_printf(t, "--- Neighbors (%u) ---\n", s->neighbor_total);
        tb_printf(t, "RLOC16  Type          AvgRSSI  LastRSSI  LQI  Age\n");
        for (uint8_t i = 0; i < s->neighbor_count; i++) {
            const neighbor_t *n = &s->neighbors[i];
            const char *type = !n->is_child ? "router" : (n->rx_on_when_idle ? "child" : "child(sleepy)");
            tb_printf(t, "0x%04x  %-13s %4d     %4d      %u   %" PRIu32 "s\n", n->rloc16, type, n->avg_rssi,
                   n->last_rssi, n->lqi, n->age_s);
        }
        if (s->neighbor_total > s->neighbor_count) {
            tb_printf(t, "... %u more not shown\n", s->neighbor_total - s->neighbor_count);
        }
    }

    tb_printf(t, "--- Counters since boot ---\n");
    tb_printf(t, "Roles     : detached %u, child %u, router %u, leader %u times; attach attempts %u; "
           "partition changes %u\n",
           s->mle.mDetachedRole, s->mle.mChildRole, s->mle.mRouterRole, s->mle.mLeaderRole, s->mle.mAttachAttempts,
           s->mle.mPartitionIdChanges);
    tb_printf(t, "Radio TX  : %" PRIu32 " frames, %" PRIu32 " retries, %" PRIu32 " CCA failures, %" PRIu32
           " dropped after max retries\n",
           s->mac_tx_total, s->mac_tx_retry, s->mac_tx_err_cca, s->mac_tx_no_ack_drop);
    tb_printf(t, "Radio RX  : %" PRIu32 " frames, %" PRIu32 " bad checksum\n", s->mac_rx_total, s->mac_rx_err_fcs);
    tb_printf(t, "=====================================\n");
    return tb.len;
}

#if CONFIG_OPENTHREAD_CLI

static int cmd_health(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    snapshot_t *s = malloc(sizeof(*s));
    char *report = malloc(REPORT_MAX);
    if (s == NULL || report == NULL) {
        printf("out of memory\n");
        free(s);
        free(report);
        return 1;
    }
    if (!take_snapshot(s, pdMS_TO_TICKS(1000))) {
        printf("OpenThread is busy; try again\n");
        free(s);
        free(report);
        return 1;
    }
    int64_t in_role = seconds_in_role(s->role);
    verdict_t v;
    evaluate(s, in_role, &v);
    build_report(report, REPORT_MAX, s, &v, in_role);
    printf("\n%s\n", report);
    free(s);
    free(report);
    return 0;
}

static int cmd_antenna(int argc, char **argv)
{
    if (argc == 1) {
        printf("Antenna: %s\n", board_antenna_name());
        return 0;
    }
    if (!board_antenna_switchable()) {
        printf("Antenna switching is off (menuconfig > Thread Router Repeater > Board)\n");
        return 1;
    }
    bool save = argc == 3 && strcmp(argv[2], "save") == 0;
    if (argc > 3 || (argc == 3 && !save)) {
        printf("Usage: antenna [external|internal] [save]\n");
        return 1;
    }
    bool external;
    if (strcmp(argv[1], "external") == 0 || strcmp(argv[1], "ext") == 0) {
        external = true;
    } else if (strcmp(argv[1], "internal") == 0 || strcmp(argv[1], "int") == 0) {
        external = false;
    } else {
        printf("Usage: antenna [external|internal] [save]\n");
        return 1;
    }
#if CONFIG_REPEATER_ANT_SWITCH
    // Full power through the ceramic antenna caused brownout resets, so cap it. Order matters:
    // lower the power before switching to ceramic; switch to U.FL before raising it again.
    const int8_t cap = CONFIG_REPEATER_INTERNAL_ANT_MAX_TX_DBM;
    otInstance *ot = esp_openthread_get_instance();
    if (ot == NULL || !esp_openthread_lock_acquire(pdMS_TO_TICKS(1000))) {
        printf("OpenThread is busy; try again\n");
        return 1;
    }
    bool ok = true;
    int8_t power = 0;
    if (!external) {
        if (otPlatRadioGetTransmitPower(ot, &power) == OT_ERROR_NONE && power > cap) {
            if (otPlatRadioSetTransmitPower(ot, cap) == OT_ERROR_NONE) {
                if (board_get_uncapped_tx_dbm() == BOARD_TX_NOT_CAPPED) {
                    board_set_uncapped_tx_dbm(power);
                }
                printf("Transmit power capped at %d dBm for the ceramic antenna (was %d dBm)\n", cap, power);
            } else {
                ok = false;
            }
        }
        ok = ok && board_antenna_set_external(false);
    } else {
        ok = board_antenna_set_external(true);
        int8_t restore = board_get_uncapped_tx_dbm();
        if (ok && restore != BOARD_TX_NOT_CAPPED) {
            otPlatRadioSetTransmitPower(ot, restore);
            printf("Transmit power restored to %d dBm\n", restore);
            board_set_uncapped_tx_dbm(BOARD_TX_NOT_CAPPED);
        }
    }
    esp_openthread_lock_release();
    if (!ok) {
        printf("Failed to switch antenna\n");
        return 1;
    }
#else
    if (!board_antenna_set_external(external)) {
        printf("Failed to switch antenna\n");
        return 1;
    }
#endif
    if (save) {
        if (!board_antenna_save()) {
            printf("Antenna switched, but saving the choice failed\n");
            return 1;
        }
        printf("Antenna: %s. Saved.\n", board_antenna_name());
        return 0;
    }
    printf("Antenna: %s. Not saved; add `save` to keep it after a reboot.\n", board_antenna_name());
    printf("Signal averages take ~30 s to settle. Speed it up with `ot ping ff02::1 32 10 0.2`,\n"
           "then compare AvgRSSI in `health` or `ot neighbor table`.\n");
    return 0;
}

static void register_console_command(void)
{
    const esp_console_cmd_t health_cmd = {
        .command = "health",
        .help = "Show whether the repeater is working: verdict, role, links, children, counters",
        .func = &cmd_health,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&health_cmd));

    const esp_console_cmd_t antenna_cmd = {
        .command = "antenna",
        .help = "Show or switch the antenna: antenna [external|internal] [save]",
        .hint = "[external|internal] [save]",
        .func = &cmd_antenna,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&antenna_cmd));
}

#endif // CONFIG_OPENTHREAD_CLI

// ----------------------------------------------------------------------------
// Tasks
// ----------------------------------------------------------------------------

/* Status LED (single yellow LED on the XIAO ESP32-C6):
 *   healthy:  solid ON; one 0.5 s blink OFF per child device, then a 3 s steady pause
 *   problem:  solid OFF; N 0.5 s flashes ON (N = LED_PROBLEM_*), then a 3 s dark pause
 *   joining:  slow even blink; searching: fast flicker
 * Lit means fine, dark means look closer; count the blinks between pauses. */
#define BLINK_MS      500    // each counted blink
#define GAP_MS        500    // between blinks in a group
#define PAUSE_MS      3000   // between groups
#define MAX_COUNT     9      // more children than this still show 9 blinks
#define SOLID_POLL_MS 250    // how often a solid LED rechecks the state

static void led_hold(bool on, uint32_t ms)
{
    board_status_led_set(on);
    vTaskDelay(pdMS_TO_TICKS(ms));
}

/* One counted group on a steady background: `count` blinks of the opposite level, then the pause. */
static void led_count(bool background_on, unsigned count)
{
    if (count > MAX_COUNT) {
        count = MAX_COUNT;
    }
    for (unsigned i = 0; i < count; i++) {
        led_hold(!background_on, BLINK_MS);
        led_hold(background_on, i + 1 < count ? GAP_MS : PAUSE_MS);
    }
}

static void led_task(void *arg)
{
    (void)arg;
    for (;;) {
        switch (s_led_state) {
        case HEALTH_OK:
            if (s_led_children == 0) {
                led_hold(true, SOLID_POLL_MS);           // solid: online, no devices on it
            } else {
                led_count(true, s_led_children);         // ends with the 3 s steady pause
            }
            break;
        case HEALTH_DEGRADED:
        case HEALTH_NO_DATASET:
            led_count(false, s_led_problem ? s_led_problem : LED_PROBLEM_NOT_REPEATING);
            break;
        case HEALTH_JOINING:
            led_hold(true, 500);
            led_hold(false, 500);
            break;
        case HEALTH_STARTING:
        case HEALTH_SEARCHING:
        default:
            led_hold(true, 100);
            led_hold(false, 100);
            break;
        }
    }
}

static void on_role_changed(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)id;
    (void)data;
    if (s_health_task) {
        xTaskNotifyGive(s_health_task);   // re-evaluate immediately
    }
}

static void on_remote_request(void)
{
    if (s_health_task) {
        xTaskNotifyGive(s_health_task);   // answer with a fresh snapshot right away
    }
}

static void health_task(void *arg)
{
    (void)arg;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));

    snapshot_t *s = &s_task_snapshot;
    int64_t last_heartbeat_us = 0;
    int64_t stall_since_us = 0;
    int last_state = -1;

    for (;;) {
        esp_task_wdt_reset();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(SNAPSHOT_PERIOD_MS));
        esp_task_wdt_reset();

        int64_t now = esp_timer_get_time();
        if (!take_snapshot(s, pdMS_TO_TICKS(LOCK_WAIT_MS))) {
            if (stall_since_us == 0) {
                stall_since_us = now;
            }
            int64_t stalled_s = (now - stall_since_us) / 1000000;
            ESP_LOGW(TAG, "OpenThread lock busy for %" PRId64 " s", stalled_s);
            if (stalled_s >= CONFIG_REPEATER_OT_STALL_RESTART_S) {
                ESP_LOGE(TAG, "OpenThread task unresponsive for %" PRId64 " s; restarting", stalled_s);
                recovery_restart_hung();
            }
            continue;
        }
        stall_since_us = 0;
        now = esp_timer_get_time();

        // Track role changes.
        xSemaphoreTake(s_role_mtx, portMAX_DELAY);
        otDeviceRole prev_role = s_role;
        int64_t prev_since = s_role_since_us;
        bool role_changed = s->role != s_role;
        if (role_changed) {
            s_role = s->role;
            s_role_since_us = now;
        }
        int64_t in_role_s = (now - s_role_since_us) / 1000000;
        xSemaphoreGive(s_role_mtx);

        if (role_changed) {
            char was[16];
            fmt_duration(was, sizeof(was), (now - prev_since) / 1000000);
            ESP_LOGW(TAG, "Role changed: %s -> %s (after %s)", otThreadDeviceRoleToString(prev_role),
                     otThreadDeviceRoleToString(s->role), was);
        }

        verdict_t v;
        evaluate(s, in_role_s, &v);
        s_led_children = s->children;
        s_led_problem = v.led_problem;
        s_led_state = v.state;

        bool state_changed = (int)v.state != last_state;
        if (state_changed) {
            esp_log_level_t lvl = (v.state == HEALTH_OK) ? ESP_LOG_INFO : ESP_LOG_WARN;
            ESP_LOG_LEVEL(lvl, TAG, "Health %s -> %s: %s", last_state < 0 ? "-" : state_name(last_state),
                          state_name(v.state), v.reason);
            last_state = v.state;
        }

        if (state_changed || role_changed ||
            now - last_heartbeat_us >= (int64_t)CONFIG_REPEATER_HEARTBEAT_INTERVAL_S * 1000000) {
            log_heartbeat(s, &v);
            last_heartbeat_us = now;
        }

        if (remote_pending()) {
            char *report = malloc(REPORT_MAX);
            if (report != NULL) {
                size_t len = build_report(report, REPORT_MAX, s, &v, in_role_s);
                remote_serve(report, len);
                free(report);
            }
        }

        remote_poll();
        recovery_poll(is_cut_off(s));
    }
}

// ----------------------------------------------------------------------------
// Public
// ----------------------------------------------------------------------------

/* Without these tasks nothing watches the repeater, so failing to start one restarts the chip. */
static void start_task(TaskFunction_t fn, const char *name, uint32_t stack, UBaseType_t priority, TaskHandle_t *handle)
{
    ESP_ERROR_CHECK(xTaskCreate(fn, name, stack, NULL, priority, handle) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

void health_start(uint32_t boot_count)
{
    s_boot_count = boot_count;
    s_role_mtx = xSemaphoreCreateMutex();
    configASSERT(s_role_mtx);
    s_role_since_us = esp_timer_get_time();

#if CONFIG_REPEATER_STATUS_LED
    start_task(led_task, "status_led", 2048, 2, NULL);
#endif
    // Large enough for recovery to start Thread from this task.
    start_task(health_task, "health", 8192, 4, &s_health_task);

    ESP_ERROR_CHECK(esp_event_handler_register(OPENTHREAD_EVENT, OPENTHREAD_EVENT_ROLE_CHANGED, on_role_changed, NULL));
    remote_start(on_remote_request);

#if CONFIG_OPENTHREAD_CLI
    register_console_command();
#endif
}
