/*
 * Thread network provisioning and start-up.
 */
#pragma once

/**
 * Provision the active dataset (only if the device has none stored) and start Thread
 * as a router-eligible FTD. Must be called after esp_openthread_start().
 */
void thread_net_start(void);

/** Stop and start Thread, keeping the stored network. Does nothing without credentials. */
void thread_net_restart(void);

/** Register the `provision` console command. Call after the console has started. */
void thread_net_register_commands(void);
