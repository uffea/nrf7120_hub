/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Use "nRF7120-Hub" as the mDNS host name of the Border Router's mDNS
 * responder. Call before the Wi-Fi interface comes up. */
void hub_web_set_host_name(void);

/* Start the HTTP server (port 80) and publish it as _http._tcp. */
int hub_web_start(void);

#ifdef __cplusplus
}
#endif
