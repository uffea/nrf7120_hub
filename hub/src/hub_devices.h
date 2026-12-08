/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Device manager of the nRF7120 Hub: finds the other nodes of the hub's
 * fabric (operational DNS-SD browse on the LAN and the hub's own SRP server),
 * subscribes to their state and events with the hub's own operational
 * identity, and sends commands. The fabric administrator must grant the hub
 * access in the nodes' ACLs (the nRF Matter app does).
 *
 * All functions may be called from any thread.
 */

/* Start discovery and the periodic refresh (call once the Matter server runs). */
void hub_devices_start(void);

/* JSON documents for the web UI. Return the length written, or -1 if the
 * buffer is too small. */
int hub_json_status(char *buf, size_t size);
int hub_json_devices(char *buf, size_t size);
/* Events with a sequence number greater than since. */
int hub_json_events(char *buf, size_t size, uint32_t since);

/* Commands: "on", "off", "toggle", or "level" (value 0-254). */
int hub_command(uint64_t node_id, uint16_t endpoint, const char *command, int value);

/* Forget a node (it is added again if it is discovered again). */
int hub_remove_node(uint64_t node_id);

/* Restart discovery now. */
void hub_rescan(void);

#ifdef __cplusplus
}
#endif
