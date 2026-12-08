/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include "border_router.h"
#include "hub_web.h"
#include "matter_controller.h"

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(app, CONFIG_CHIP_APP_LOG_LEVEL);

int main()
{
	/* mDNS name of the Border Router's responder (before Wi-Fi comes up). */
	hub_web_set_host_name();

	/* Wi-Fi backbone + Thread network (Zephyr OpenThread Border Router). */
	border_router_start();

	/* Matter over Wi-Fi; shares the BR's OpenThread instance for the HRAP clusters. */
	CHIP_ERROR err = MatterController::Init();
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Matter failed to start: %" CHIP_ERROR_FORMAT, err.Format());
		return -1;
	}

	/* Web UI at http://nRF7120-Hub.local/ */
	(void)hub_web_start();

	LOG_INF("Matter ready, use the 'mctl' shell commands");
	return 0;
}
