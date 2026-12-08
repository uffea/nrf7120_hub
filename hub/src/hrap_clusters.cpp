/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * Matter HRAP clusters of the hub (endpoint 1, device types Network
 * Infrastructure Manager 0x0090 and Thread Border Router 0x0091):
 *
 *  - Thread Border Router Management (0x0452): an administrator reads the
 *    Border Agent ID / active dataset, and sets the Thread network the BR
 *    joins (SetActiveDatasetRequest, under an armed fail-safe). CHIP's generic
 *    OpenThread delegate is used; the nrfconnect platform does not build it,
 *    so it is compiled into the application (see CMakeLists.txt).
 *  - Thread Network Directory (0x0453): datasets stored by administrators.
 *  - Wi-Fi Network Management (0x0451): SSID and passphrase of the Wi-Fi
 *    network the hub was commissioned onto.
 */

#include "hrap_clusters.h"

#include <app/clusters/thread-border-router-management-server/thread-border-router-management-server.h>
#include <app/clusters/thread-network-directory-server/CodegenIntegration.h>
#include <app/clusters/wifi-network-management-server/CodegenIntegration.h>
#include <app/server/Server.h>
#include <app/util/attribute-storage.h>
#include <platform/KeyValueStoreManager.h>
#include <platform/OpenThread/GenericThreadBorderRouterDelegate.h>

#include <zephyr/logging/log.h>

#include <optional>

LOG_MODULE_DECLARE(hub, CONFIG_CHIP_APP_LOG_LEVEL);

using namespace chip;
using namespace chip::app::Clusters;
using namespace chip::DeviceLayer::PersistedStorage;

namespace {
constexpr char kBorderRouterName[] = "nRF7120-Hub";

/* Keys used by the nrfconnect Matter Wi-Fi driver (NrfWiFiDriver.h). */
constexpr char kWiFiSsidKey[] = "g/wi/s";
constexpr char kWiFiPassKey[] = "g/wi/p";

/*
 * Device types of the HRAP endpoint. ZAP cannot put both on one endpoint (the
 * Thread Border Router device type locks its cluster list), so the list from
 * the .zap file (Network Infrastructure Manager only) is replaced at runtime.
 */
constexpr EmberAfDeviceType kHubDeviceTypes[] = {
	{ .deviceTypeId = 0x0090, .deviceTypeRevision = 2 }, /* Network Infrastructure Manager */
	{ .deviceTypeId = 0x0091, .deviceTypeRevision = 1 }, /* Thread Border Router */
};

std::optional<ThreadBorderRouterManagement::GenericOpenThreadBorderRouterDelegate> sTbrmDelegate;
std::optional<ThreadBorderRouterManagement::ServerInstance> sTbrmServer;
std::optional<DefaultThreadNetworkDirectoryServer> sThreadNetworkDirectory;
std::optional<WiFiNetworkManagementServer> sWiFiNetworkManagement;
} // namespace

void emberAfThreadBorderRouterManagementClusterInitCallback(EndpointId endpoint)
{
	VerifyOrReturn(!sTbrmServer);

	CHIP_ERROR err = emberAfSetDeviceTypeList(endpoint, Span<const EmberAfDeviceType>(kHubDeviceTypes));
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Setting the device types of endpoint %u failed: %" CHIP_ERROR_FORMAT, endpoint, err.Format());
	}

	sTbrmDelegate.emplace(&Server::GetInstance().GetPersistentStorage());
	sTbrmDelegate->SetThreadBorderRouterName(CharSpan::fromCharString(kBorderRouterName));
	sTbrmServer.emplace(endpoint, &sTbrmDelegate.value(), Server::GetInstance().GetFailSafeContext());

	err = sTbrmServer->Init();
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Thread Border Router Management init failed: %" CHIP_ERROR_FORMAT, err.Format());
	}
}

void emberAfThreadNetworkDirectoryClusterInitCallback(EndpointId endpoint)
{
	VerifyOrReturn(!sThreadNetworkDirectory);
	CHIP_ERROR err = sThreadNetworkDirectory.emplace(endpoint).Init();
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Thread Network Directory init failed: %" CHIP_ERROR_FORMAT, err.Format());
	}
}

void emberAfWiFiNetworkManagementClusterInitCallback(EndpointId endpoint)
{
	VerifyOrReturn(!sWiFiNetworkManagement);
	CHIP_ERROR err = sWiFiNetworkManagement.emplace(endpoint).Init();
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Wi-Fi Network Management init failed: %" CHIP_ERROR_FORMAT, err.Format());
	}
}

void HrapUpdateWiFiCredentials()
{
	VerifyOrReturn(sWiFiNetworkManagement);

	uint8_t ssid[32];
	uint8_t pass[64];
	size_t ssidLen = 0;
	size_t passLen = 0;

	if (KeyValueStoreMgr().Get(kWiFiSsidKey, ssid, sizeof(ssid), &ssidLen) != CHIP_NO_ERROR ||
	    KeyValueStoreMgr().Get(kWiFiPassKey, pass, sizeof(pass), &passLen) != CHIP_NO_ERROR) {
		TEMPORARY_RETURN_IGNORED sWiFiNetworkManagement->ClearNetworkCredentials();
		return;
	}

	CHIP_ERROR err = sWiFiNetworkManagement->SetNetworkCredentials(ByteSpan(ssid, ssidLen), ByteSpan(pass, passLen));
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Wi-Fi Network Management update failed: %" CHIP_ERROR_FORMAT, err.Format());
	}
}
