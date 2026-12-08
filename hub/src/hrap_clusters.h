/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#pragma once

/* Publish the Wi-Fi network the hub is connected to in the Wi-Fi Network
 * Management cluster. Call on the Matter thread after (re)commissioning. */
void HrapUpdateWiFiCredentials();
