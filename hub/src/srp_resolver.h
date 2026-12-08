/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#pragma once

/* Make Matter resolve operational nodes from the hub's own SRP server first
 * (Thread devices on the hub's network), then over mDNS. Call before the
 * Matter server is initialized. */
void HubInstallSrpResolver();
