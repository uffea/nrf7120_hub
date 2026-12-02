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

/* Devices being commissioned at the same time (PASE proxies). The default (64,
 * sized for desktop controllers) makes DeviceCommissioner ~169 KB, which pushes
 * RAM use past 0x200C0000 where the nRF7120 Wi-Fi IPC shared memory lives
 * (see README: the board devicetree does not carve it out of SRAM). */
#define CHIP_CONFIG_CONTROLLER_MAX_ACTIVE_DEVICES 4
