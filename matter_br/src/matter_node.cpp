/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * Matter "fabric member" role of the nRF7120 Border Router.
 *
 * The BR runs a regular Matter server (Nrf::Matter::PrepareServer/StartServer
 * from the Matter add-on). A commissioner, for example the nRF Matter Android
 * app, adds it to its fabric over the network the BR is already on. The BR
 * then acts as a client on that fabric: the server's CASESessionManager opens
 * CASE sessions with the BR's own operational credentials, and the Interaction
 * Model client sends commands/reads to the other nodes of the fabric. The
 * fabric administrator must grant the BR's node ID access in those nodes' ACLs.
 */

#include "matter_controller.h"
#include "thread_br_management.h"

#include "app/matter_init.h"

#include <app-common/zap-generated/cluster-objects.h>
#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <controller/InvokeInteraction.h>
#include <controller/ReadInteraction.h>
#include <platform/CHIPDeviceLayer.h>
#include <setup_payload/OnboardingCodesUtil.h>

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(matter_controller, CONFIG_CHIP_APP_LOG_LEVEL);

using namespace chip;
using namespace chip::DeviceLayer;
using namespace chip::app::Clusters;

namespace MatterController {
namespace {

/* Commissioning window opened on boot (if not commissioned) and by 'mctl window'. */
constexpr System::Clock::Seconds32 kCommissioningWindowTimeout{ 15 * 60 };

FabricIndex sSelectedFabric = kUndefinedFabricIndex;
bool sInitialized;

FabricIndex ActiveFabric()
{
	const FabricTable &fabrics = Server::GetInstance().GetFabricTable();

	if (sSelectedFabric != kUndefinedFabricIndex && fabrics.FindFabricWithIndex(sSelectedFabric) != nullptr) {
		return sSelectedFabric;
	}
	for (const FabricInfo &fabric : fabrics) {
		return fabric.GetFabricIndex();
	}
	return kUndefinedFabricIndex;
}

/* ---- Operational (CASE) connection + command helpers ---- */

struct OperationContext {
	enum class Op : uint8_t { kOnOff, kReadOnOff } op;
	NodeId nodeId;
	EndpointId endpoint;
	OnOffAction action;
	Callback::Callback<OnDeviceConnected> onConnected;
	Callback::Callback<OnDeviceConnectionFailure> onFailure;

	OperationContext() : onConnected(OnConnected, this), onFailure(OnFailure, this) {}

	static void OnConnected(void *context, Messaging::ExchangeManager &exchangeMgr,
				const SessionHandle &sessionHandle);
	static void OnFailure(void *context, const ScopedNodeId &peerId, CHIP_ERROR error);
};

/* One operation at a time is enough for a shell-driven controller. */
OperationContext sOperation;
bool sOperationBusy;

void OperationContext::OnConnected(void *context, Messaging::ExchangeManager &exchangeMgr,
				   const SessionHandle &sessionHandle)
{
	auto *ctx = static_cast<OperationContext *>(context);
	CHIP_ERROR err = CHIP_NO_ERROR;

	auto onCommandSuccess = [](const app::ConcreteCommandPath &path, const app::StatusIB &status,
				   const auto &dataResponse) {
		LOG_INF("OnOff command on endpoint %u succeeded", path.mEndpointId);
		sOperationBusy = false;
	};
	auto onCommandFailure = [](CHIP_ERROR error) {
		LOG_ERR("OnOff command failed: %" CHIP_ERROR_FORMAT, error.Format());
		sOperationBusy = false;
	};

	if (ctx->op == Op::kOnOff) {
		switch (ctx->action) {
		case OnOffAction::kOn:
			err = Controller::InvokeCommandRequest(&exchangeMgr, sessionHandle, ctx->endpoint,
							       OnOff::Commands::On::Type(), onCommandSuccess,
							       onCommandFailure);
			break;
		case OnOffAction::kOff:
			err = Controller::InvokeCommandRequest(&exchangeMgr, sessionHandle, ctx->endpoint,
							       OnOff::Commands::Off::Type(), onCommandSuccess,
							       onCommandFailure);
			break;
		case OnOffAction::kToggle:
			err = Controller::InvokeCommandRequest(&exchangeMgr, sessionHandle, ctx->endpoint,
							       OnOff::Commands::Toggle::Type(), onCommandSuccess,
							       onCommandFailure);
			break;
		}
	} else {
		err = Controller::ReadAttribute<OnOff::Attributes::OnOff::TypeInfo>(
			&exchangeMgr, sessionHandle, ctx->endpoint,
			[](const app::ConcreteDataAttributePath &path, const bool &value) {
				LOG_INF("Node OnOff (endpoint %u) = %s", path.mEndpointId, value ? "on" : "off");
				sOperationBusy = false;
			},
			[](const app::ConcreteDataAttributePath *path, CHIP_ERROR error) {
				LOG_ERR("Read OnOff failed: %" CHIP_ERROR_FORMAT, error.Format());
				sOperationBusy = false;
			});
	}

	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Failed to send request: %" CHIP_ERROR_FORMAT, err.Format());
		sOperationBusy = false;
	}
}

void OperationContext::OnFailure(void *context, const ScopedNodeId &peerId, CHIP_ERROR error)
{
	LOG_ERR("CASE session to node 0x" ChipLogFormatX64 " (fabric %u) failed: %" CHIP_ERROR_FORMAT,
		ChipLogValueX64(peerId.GetNodeId()), peerId.GetFabricIndex(), error.Format());
	sOperationBusy = false;
}

void DoOperation(intptr_t)
{
	FabricIndex fabricIndex = ActiveFabric();

	if (fabricIndex == kUndefinedFabricIndex) {
		LOG_ERR("The Border Router is not commissioned into any fabric yet");
		sOperationBusy = false;
		return;
	}

	Server::GetInstance().GetCASESessionManager()->FindOrEstablishSession(
		ScopedNodeId(sOperation.nodeId, fabricIndex), &sOperation.onConnected, &sOperation.onFailure);
}

CHIP_ERROR StartOperation(AsyncWorkFunct work)
{
	VerifyOrReturnError(sInitialized, CHIP_ERROR_INCORRECT_STATE);
	VerifyOrReturnError(!sOperationBusy, CHIP_ERROR_BUSY);
	sOperationBusy = true;
	CHIP_ERROR err = PlatformMgr().ScheduleWork(work);
	if (err != CHIP_NO_ERROR) {
		sOperationBusy = false;
	}
	return err;
}

/* ---- Commissioning window (runs on the Matter thread) ---- */

void PrintOnNetworkOnboardingCodes()
{
	PrintOnboardingCodes(RendezvousInformationFlags(RendezvousInformationFlag::kOnNetwork));
}

void DoOpenWindow(intptr_t)
{
	CommissioningWindowManager &windowMgr = Server::GetInstance().GetCommissioningWindowManager();

	if (windowMgr.IsCommissioningWindowOpen()) {
		LOG_INF("Commissioning window is already open");
	} else {
		CHIP_ERROR err = windowMgr.OpenBasicCommissioningWindow(kCommissioningWindowTimeout,
									CommissioningWindowAdvertisement::kDnssdOnly);
		if (err != CHIP_NO_ERROR) {
			LOG_ERR("Opening the commissioning window failed: %" CHIP_ERROR_FORMAT, err.Format());
			return;
		}
		LOG_INF("Commissioning window open for %u s (on-network, DNS-SD)",
			static_cast<unsigned>(kCommissioningWindowTimeout.count()));
	}
	PrintOnNetworkOnboardingCodes();
}

void DoPrintInfo(intptr_t)
{
	const FabricTable &fabrics = Server::GetInstance().GetFabricTable();
	FabricIndex active = ActiveFabric();

	LOG_INF("Matter node: %u fabric(s), commissioning window %s", fabrics.FabricCount(),
		Server::GetInstance().GetCommissioningWindowManager().IsCommissioningWindowOpen() ? "open"
												   : "closed");
	for (const FabricInfo &fabric : fabrics) {
		CharSpan label = fabric.GetFabricLabel();

		LOG_INF("%c fabric index %u: fabric ID 0x" ChipLogFormatX64 ", node ID 0x" ChipLogFormatX64
			", vendor 0x%04x, compressed fabric ID 0x" ChipLogFormatX64 ", label \"%.*s\"",
			fabric.GetFabricIndex() == active ? '*' : ' ', fabric.GetFabricIndex(),
			ChipLogValueX64(fabric.GetFabricId()), ChipLogValueX64(fabric.GetNodeId()),
			static_cast<unsigned>(fabric.GetVendorId()), ChipLogValueX64(fabric.GetCompressedFabricId()),
			static_cast<int>(label.size()), label.data());
	}
	if (fabrics.FabricCount() == 0) {
		LOG_INF("Not commissioned: add the BR with 'mctl window' and one of these codes");
		PrintOnNetworkOnboardingCodes();
	}
}

CHIP_ERROR PostServerInit()
{
	sInitialized = true;

	/* Shares the Border Agent ID and the active dataset with fabric administrators. */
	ReturnErrorOnFailure(ThreadBrManagementInit());

	/* Without BLE the server does not open a window by itself: commission over the network. */
	if (Server::GetInstance().GetFabricTable().FabricCount() == 0) {
		DoOpenWindow(0);
	}
	DoPrintInfo(0);
	return CHIP_NO_ERROR;
}

} // namespace

CHIP_ERROR Init()
{
	Nrf::Matter::InitData initData;
	initData.mPostServerInitClbk = PostServerInit;

	ReturnErrorOnFailure(Nrf::Matter::PrepareServer(initData));
	return Nrf::Matter::StartServer();
}

CHIP_ERROR OpenCommissioningWindow()
{
	VerifyOrReturnError(sInitialized, CHIP_ERROR_INCORRECT_STATE);
	return PlatformMgr().ScheduleWork(DoOpenWindow);
}

CHIP_ERROR SelectFabric(FabricIndex fabricIndex)
{
	VerifyOrReturnError(sInitialized, CHIP_ERROR_INCORRECT_STATE);
	PlatformMgr().LockChipStack();
	bool known = Server::GetInstance().GetFabricTable().FindFabricWithIndex(fabricIndex) != nullptr;
	if (known) {
		sSelectedFabric = fabricIndex;
	}
	PlatformMgr().UnlockChipStack();
	return known ? CHIP_NO_ERROR : CHIP_ERROR_INVALID_FABRIC_INDEX;
}

CHIP_ERROR LeaveFabric(FabricIndex fabricIndex)
{
	VerifyOrReturnError(sInitialized, CHIP_ERROR_INCORRECT_STATE);
	PlatformMgr().LockChipStack();
	FabricTable &fabrics = Server::GetInstance().GetFabricTable();
	CHIP_ERROR err = fabrics.FindFabricWithIndex(fabricIndex) != nullptr ? fabrics.Delete(fabricIndex)
									    : CHIP_ERROR_INVALID_FABRIC_INDEX;
	bool noFabricsLeft = fabrics.FabricCount() == 0;
	PlatformMgr().UnlockChipStack();

	if (err == CHIP_NO_ERROR) {
		LOG_INF("Left fabric index %u", fabricIndex);
		if (noFabricsLeft) {
			err = OpenCommissioningWindow();
		}
	}
	return err;
}

CHIP_ERROR OnOff(NodeId nodeId, EndpointId endpoint, OnOffAction action)
{
	VerifyOrReturnError(!sOperationBusy, CHIP_ERROR_BUSY);
	sOperation.op = OperationContext::Op::kOnOff;
	sOperation.nodeId = nodeId;
	sOperation.endpoint = endpoint;
	sOperation.action = action;
	return StartOperation(DoOperation);
}

CHIP_ERROR ReadOnOff(NodeId nodeId, EndpointId endpoint)
{
	VerifyOrReturnError(!sOperationBusy, CHIP_ERROR_BUSY);
	sOperation.op = OperationContext::Op::kReadOnOff;
	sOperation.nodeId = nodeId;
	sOperation.endpoint = endpoint;
	return StartOperation(DoOperation);
}

void PrintInfo()
{
	if (!sInitialized) {
		LOG_INF("Matter stack not initialized");
		return;
	}
	(void)PlatformMgr().ScheduleWork(DoPrintInfo);
}

} // namespace MatterController
