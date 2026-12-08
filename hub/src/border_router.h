/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Wait for the Wi-Fi driver and resume a stored Thread network. The Wi-Fi
 * connection itself is managed by Matter (Network Commissioning). */
void border_router_start(void);

#ifdef __cplusplus
}
#endif
