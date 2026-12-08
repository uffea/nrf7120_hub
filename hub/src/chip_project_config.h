/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * CHIP project configuration for the nRF7120 Border Router Matter controller.
 */

#pragma once

/* Room for several CASE sessions to commissioned devices plus PASE.
 * (Max fabrics comes from CONFIG_CHIP_MAX_FABRICS.) */
#define CHIP_CONFIG_SECURE_SESSION_POOL_SIZE 16

