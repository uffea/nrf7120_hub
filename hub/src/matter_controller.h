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

/* Initialize the CHIP stack (Matter over Wi-Fi, commissioned over BLE). Must be
 * called after the BR has started. */
CHIP_ERROR Init();

/* The functions below may be called from any thread (e.g. the shell); the work
 * is scheduled on the Matter thread and the result is logged. */

/* (Re)open the commissioning window (BLE + DNS-SD). */
CHIP_ERROR OpenCommissioningWindow();

/* Fabric whose nodes 'mctl' talks to (default: first). */
CHIP_ERROR SelectFabric(chip::FabricIndex fabricIndex);

/* Remove a fabric from the hub (other settings are kept). */
CHIP_ERROR LeaveFabric(chip::FabricIndex fabricIndex);

/* Send an On/Off cluster command. */
CHIP_ERROR OnOff(chip::NodeId nodeId, chip::EndpointId endpoint, OnOffAction action);

/* Read the OnOff attribute. */
CHIP_ERROR ReadOnOff(chip::NodeId nodeId, chip::EndpointId endpoint);

/* Log fabric / node information. */
void PrintInfo();

} // namespace MatterController
