/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#include "border_router.h"
#include "matter_controller.h"

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(app, CONFIG_CHIP_APP_LOG_LEVEL);

int main()
{
	/* Wi-Fi backbone + Thread network (Zephyr OpenThread Border Router). */
	border_router_start();

	/* Matter stack sharing the BR's OpenThread instance. */
	CHIP_ERROR err = MatterController::Init();
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Matter controller failed to start: %" CHIP_ERROR_FORMAT, err.Format());
		return -1;
	}

	LOG_INF("Matter ready, use the 'mctl' shell commands");
	return 0;
}
