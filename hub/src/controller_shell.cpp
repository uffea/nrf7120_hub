/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * "mctl" shell commands for the on-device Matter controller.
 *
 *   mctl info
 *   mctl window                           open the commissioning window (BLE + DNS-SD)
 *   mctl fabric <index> / leave <index>
 *   mctl on|off|toggle <node-id> [endpoint]
 *   mctl read <node-id> [endpoint]        read OnOff attribute
 */

#include "matter_controller.h"

#include <zephyr/shell/shell.h>

#include <cstdlib>

using namespace chip;

namespace {

bool ParseNodeId(const struct shell *sh, const char *arg, NodeId &nodeId)
{
	char *end = nullptr;
	unsigned long long value = strtoull(arg, &end, 0);

	if (end == arg || *end != '\0' || value == 0) {
		shell_error(sh, "Invalid node ID: %s", arg);
		return false;
	}
	nodeId = static_cast<NodeId>(value);
	return true;
}

EndpointId ParseEndpoint(size_t argc, char **argv, size_t index)
{
	return argc > index ? static_cast<EndpointId>(strtoul(argv[index], nullptr, 0)) : 1;
}

int Report(const struct shell *sh, CHIP_ERROR err)
{
	if (err != CHIP_NO_ERROR) {
		shell_error(sh, "Error: %" CHIP_ERROR_FORMAT, err.Format());
		return -EINVAL;
	}
	return 0;
}

int CmdInfo(const struct shell *sh, size_t argc, char **argv)
{
	MatterController::PrintInfo();
	return 0;
}

int CmdWindow(const struct shell *sh, size_t argc, char **argv)
{
	return Report(sh, MatterController::OpenCommissioningWindow());
}

bool ParseFabricIndex(const struct shell *sh, const char *arg, FabricIndex &fabricIndex)
{
	char *end = nullptr;
	unsigned long index = strtoul(arg, &end, 0);

	if (end == arg || *end != '\0' || index == 0 || index > 254) {
		shell_error(sh, "Invalid fabric index: %s", arg);
		return false;
	}
	fabricIndex = static_cast<FabricIndex>(index);
	return true;
}

int CmdFabric(const struct shell *sh, size_t argc, char **argv)
{
	FabricIndex index;

	if (!ParseFabricIndex(sh, argv[1], index)) {
		return -EINVAL;
	}
	return Report(sh, MatterController::SelectFabric(index));
}

int CmdLeave(const struct shell *sh, size_t argc, char **argv)
{
	FabricIndex index;

	if (!ParseFabricIndex(sh, argv[1], index)) {
		return -EINVAL;
	}
	return Report(sh, MatterController::LeaveFabric(index));
}

int CmdOnOff(const struct shell *sh, size_t argc, char **argv, MatterController::OnOffAction action)
{
	NodeId nodeId;

	if (!ParseNodeId(sh, argv[1], nodeId)) {
		return -EINVAL;
	}
	return Report(sh, MatterController::OnOff(nodeId, ParseEndpoint(argc, argv, 2), action));
}

int CmdOn(const struct shell *sh, size_t argc, char **argv)
{
	return CmdOnOff(sh, argc, argv, MatterController::OnOffAction::kOn);
}

int CmdOff(const struct shell *sh, size_t argc, char **argv)
{
	return CmdOnOff(sh, argc, argv, MatterController::OnOffAction::kOff);
}

int CmdToggle(const struct shell *sh, size_t argc, char **argv)
{
	return CmdOnOff(sh, argc, argv, MatterController::OnOffAction::kToggle);
}

int CmdRead(const struct shell *sh, size_t argc, char **argv)
{
	NodeId nodeId;

	if (!ParseNodeId(sh, argv[1], nodeId)) {
		return -EINVAL;
	}
	return Report(sh, MatterController::ReadOnOff(nodeId, ParseEndpoint(argc, argv, 2)));
}

} // namespace

SHELL_STATIC_SUBCMD_SET_CREATE(
	mctl_cmds, SHELL_CMD_ARG(info, NULL, "Show fabric information", CmdInfo, 1, 0),
	SHELL_CMD_ARG(window, NULL, "Open the commissioning window, BLE + DNS-SD (15 min)", CmdWindow, 1, 0),
	SHELL_CMD_ARG(fabric, NULL, "Select the fabric used by on/off/read: fabric <index>", CmdFabric, 2, 0),
	SHELL_CMD_ARG(leave, NULL, "Remove a fabric from the hub (keeps Wi-Fi/Thread settings): leave <index>",
		      CmdLeave, 2, 0),
	SHELL_CMD_ARG(on, NULL, "OnOff On: on <node-id> [endpoint]", CmdOn, 2, 1),
	SHELL_CMD_ARG(off, NULL, "OnOff Off: off <node-id> [endpoint]", CmdOff, 2, 1),
	SHELL_CMD_ARG(toggle, NULL, "OnOff Toggle: toggle <node-id> [endpoint]", CmdToggle, 2, 1),
	SHELL_CMD_ARG(read, NULL, "Read OnOff attribute: read <node-id> [endpoint]", CmdRead, 2, 1),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(mctl, &mctl_cmds, "Matter controller commands", NULL);
