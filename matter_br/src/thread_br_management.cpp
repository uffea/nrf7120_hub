/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * Thread Border Router Management cluster (0x0452) on endpoint 1 (device type
 * Thread Border Router, 0x0091).
 *
 * Lets an administrator of the BR's fabric read the BR's Border Agent ID and
 * the active operational dataset of the Thread network (GetActiveDatasetRequest).
 * The nRF Matter Android app uses this to hand the Thread network credentials
 * to Google Play Services, which then commissions Thread devices over BLE onto
 * the same network.
 *
 * The delegate is CHIP's generic OpenThread implementation; the nrfconnect
 * platform does not build it, so it is compiled into the application.
 */

#include "thread_br_management.h"

#include <app/clusters/thread-border-router-management-server/thread-border-router-management-server.h>
#include <app/server/Server.h>
#include <platform/OpenThread/GenericThreadBorderRouterDelegate.h>

#include <zephyr/logging/log.h>

#include <optional>

LOG_MODULE_DECLARE(matter_controller, CONFIG_CHIP_APP_LOG_LEVEL);

using namespace chip;
using namespace chip::app::Clusters;

namespace {
constexpr EndpointId kThreadBrManagementEndpoint = 1;
constexpr char kBorderRouterName[] = "nRF7120 Border Router";

std::optional<ThreadBorderRouterManagement::GenericOpenThreadBorderRouterDelegate> sDelegate;
std::optional<ThreadBorderRouterManagement::ServerInstance> sServer;
} // namespace

CHIP_ERROR ThreadBrManagementInit()
{
	sDelegate.emplace(&Server::GetInstance().GetPersistentStorage());
	sDelegate->SetThreadBorderRouterName(CharSpan::fromCharString(kBorderRouterName));
	sServer.emplace(kThreadBrManagementEndpoint, &sDelegate.value(), Server::GetInstance().GetFailSafeContext());

	CHIP_ERROR err = sServer->Init();
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Thread Border Router Management cluster init failed: %" CHIP_ERROR_FORMAT, err.Format());
	}
	return err;
}
