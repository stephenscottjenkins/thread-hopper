// Run: cc -Wall -Wextra -Imain test/recovery_policy_test.c -o /tmp/rpt && /tmp/rpt
#include <assert.h>
#include <stdio.h>

#include "recovery_policy.h"

#define AFTER 1800
#define DAY   86400

/* Run for `secs` seconds, 2 s at a time. On a chip restart the clock starts again and only the streak survives. */
static void run(recovery_state_t *st, int64_t *now, bool cut_off, int64_t secs, uint32_t after, int *threads, int *chips)
{
    for (int64_t t = 0; t < secs; t += 2, *now += 2) {
        recovery_action_t a = recovery_step(st, cut_off, *now, after);
        *threads += a == RECOVERY_RESTART_THREAD;
        if (a == RECOVERY_RESTART_CHIP) {
            uint32_t streak = st->streak;
            *st = (recovery_state_t)RECOVERY_STATE_INIT;
            st->streak = streak;
            *now = 0;
            (*chips)++;
        }
    }
}

#define CHECK(name, st0, cut, secs, after, want_threads, want_chips) do { \
    int64_t now = 0; int th = 0, ch = 0; \
    run(&st0, &now, cut, secs, after, &th, &ch); \
    printf("%-46s Thread restarts %d, chip restarts %d\n", name, th, ch); \
    assert(th == (want_threads) && ch == (want_chips)); } while (0)

int main(void)
{
    recovery_state_t a = RECOVERY_STATE_INIT, b = RECOVERY_STATE_INIT, c = RECOVERY_STATE_INIT, d = RECOVERY_STATE_INIT;
    CHECK("10 years connected", a, false, 3650LL * DAY, AFTER, 0, 0);
    CHECK("9 min outage (router reboot)", b, true, 540, AFTER, 0, 0);
    CHECK("recovery off, cut off a year", c, true, 365LL * DAY, 0, 0, 0);
    // Home network off for 30 days: 0.5+1+2+4 h, then one restart every 8 h. The last wait is cut short.
    CHECK("cut off for 30 days", d, true, 30LL * DAY, AFTER, 94, 93);

    int64_t now = 0; int th = 0, ch = 0;
    run(&d, &now, false, RECOVERY_SETTLED_S - 10, AFTER, &th, &ch);
    assert(d.streak > 0);    // a brief connection doesn't shorten the wait
    run(&d, &now, false, 20, AFTER, &th, &ch);
    assert(d.streak == 0);   // a lasting one does
    puts("all passed");
    return 0;
}
