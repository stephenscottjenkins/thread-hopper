/*
 * Recovery from being cut off or hung, and a record of why this firmware restarted itself.
 */
#pragma once

#include <stdbool.h>

/** Read what the previous run left behind. Call once, early in boot. */
void recovery_init(void);

/** Call every couple of seconds from the health task. May restart Thread or the chip. */
void recovery_poll(bool cut_off);

/** Restart because OpenThread stopped responding. Does not return. */
void recovery_restart_hung(void);

/** Why the firmware restarted itself last time, or NULL if it didn't. */
const char *recovery_last_cause(void);
