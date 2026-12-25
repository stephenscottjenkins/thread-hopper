/*
 * When to act on losing the home network. Pure logic with no ESP-IDF dependencies, so
 * test/recovery_policy_test.c can run years of it on a computer.
 *
 * OpenThread keeps searching by itself and rejoins as soon as it hears the network. This is for
 * the case where it never does because something is stuck: first restart Thread, then the chip.
 * If the network is simply switched off, the wait between chip restarts doubles up to 16 times.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define RECOVERY_MAX_DOUBLINGS 4          // 30 min -> 8 h
#define RECOVERY_SETTLED_S     (10 * 60)  // connected this long: forget earlier restarts

typedef enum {
    RECOVERY_NONE,
    RECOVERY_RESTART_THREAD,
    RECOVERY_RESTART_CHIP,
} recovery_action_t;

typedef struct {
    int64_t lost_since_s;    // -1 while connected
    int64_t ok_since_s;      // -1 while cut off
    bool thread_restarted;   // once per outage
    uint32_t streak;         // chip restarts in a row without a lasting connection
} recovery_state_t;

#define RECOVERY_STATE_INIT {.lost_since_s = -1, .ok_since_s = -1}

/* Call regularly. `restart_after_s` is the first wait before restarting the chip; 0 turns recovery off. */
static inline recovery_action_t recovery_step(recovery_state_t *st, bool cut_off, int64_t now_s, uint32_t restart_after_s)
{
    if (!cut_off) {
        st->lost_since_s = -1;
        st->thread_restarted = false;
        if (st->ok_since_s < 0) {
            st->ok_since_s = now_s;
        } else if (now_s - st->ok_since_s >= RECOVERY_SETTLED_S) {
            st->streak = 0;
        }
        return RECOVERY_NONE;
    }
    st->ok_since_s = -1;
    if (st->lost_since_s < 0) {
        st->lost_since_s = now_s;
    }
    if (restart_after_s == 0) {
        return RECOVERY_NONE;
    }
    int64_t lost_s = now_s - st->lost_since_s;
    uint32_t doublings = st->streak < RECOVERY_MAX_DOUBLINGS ? st->streak : RECOVERY_MAX_DOUBLINGS;
    if (lost_s >= ((int64_t)restart_after_s << doublings)) {
        if (st->streak < UINT32_MAX) {
            st->streak++;
        }
        return RECOVERY_RESTART_CHIP;
    }
    if (!st->thread_restarted && lost_s >= restart_after_s / 3) {
        st->thread_restarted = true;
        return RECOVERY_RESTART_THREAD;
    }
    return RECOVERY_NONE;
}
