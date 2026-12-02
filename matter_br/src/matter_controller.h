/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

#pragma once

#include <lib/core/CHIPError.h>
#include <lib/core/DataModelTypes.h>
#include <lib/core/NodeId.h>

namespace MatterController {

enum class OnOffAction : uint8_t { kOff, kOn, kToggle };

/* Initialize the CHIP stack (Thread backend shared with the Border Router) and
 * the controller's own fabric. Must be called after the BR has started. */
CHIP_ERROR Init();

/* The functions below may be called from any thread (e.g. the shell); the work
 * is scheduled on the Matter thread and the result is logged. */

/* Commission a device that is already attached to the Thread network
 * ("on-network" commissioning, discovery of _matterc._udp via DNS-SD). */
#ifdef CONFIG_MATTER_BR_STANDALONE_COMMISSIONER
CHIP_ERROR Pair(chip::NodeId nodeId, const char *setupCode);

/* Remove the device from our fabric (RemoveFabric on the device). */
CHIP_ERROR Unpair(chip::NodeId nodeId);
#else
/* Fabric member role: (re)open the on-network commissioning window. */
CHIP_ERROR OpenCommissioningWindow();

/* Fabric member role: fabric whose nodes 'mctl' talks to (default: first). */
CHIP_ERROR SelectFabric(chip::FabricIndex fabricIndex);

/* Fabric member role: remove a fabric from the BR (other settings are kept). */
CHIP_ERROR LeaveFabric(chip::FabricIndex fabricIndex);
#endif

/* Send an On/Off cluster command. */
CHIP_ERROR OnOff(chip::NodeId nodeId, chip::EndpointId endpoint, OnOffAction action);

/* Read the OnOff attribute. */
CHIP_ERROR ReadOnOff(chip::NodeId nodeId, chip::EndpointId endpoint);

/* Log fabric / node information. */
void PrintInfo();

} // namespace MatterController
