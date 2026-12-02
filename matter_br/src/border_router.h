/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Bring up the Wi-Fi backbone (stored credentials) and resume a stored Thread
 * network. Blocks until the Wi-Fi driver is ready. */
void border_router_start(void);

#ifdef __cplusplus
}
#endif
