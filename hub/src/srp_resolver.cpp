/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * Matter operational address resolution for nodes that registered with the
 * hub's own SRP server.
 *
 * Matter's resolver on the hub is minimal mDNS on the Wi-Fi interface. Thread
 * devices on the hub's Thread network register their _matter._tcp services with
 * the hub's SRP server, and the Border Router's advertising proxy publishes them
 * on Wi-Fi with OpenThread's mDNS. The hub does not receive its own multicast
 * answers, so minimal mDNS never resolves these nodes and CASE to them times out.
 *
 * This wrapper answers ResolveNodeId() from the SRP server table when the node
 * is registered there and forwards everything else (and all discovery) to the
 * minimal mDNS resolver.
 */

#include "srp_resolver.h"

#include <lib/dnssd/Resolver.h>
#include <lib/support/CodeUtils.h>
#include <platform/CHIPDeviceLayer.h>

#include <openthread/dns.h>
#include <openthread/srp_server.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/openthread.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>

LOG_MODULE_REGISTER(hub_srp, CONFIG_CHIP_APP_LOG_LEVEL);

using namespace chip;
using namespace chip::Dnssd;

namespace {

/* Parse a decimal TXT value of at most 10 digits. */
bool TxtNumber(const otDnsTxtEntry &entry, uint32_t &out)
{
	char text[11];

	VerifyOrReturnValue(entry.mValue != nullptr && entry.mValueLength > 0 && entry.mValueLength < sizeof(text),
			    false);
	memcpy(text, entry.mValue, entry.mValueLength);
	text[entry.mValueLength] = '\0';
	out = strtoul(text, nullptr, 10);
	return true;
}

void ApplyTxt(const otSrpServerService *service, CommonResolutionData &data)
{
	uint16_t length = 0;
	const uint8_t *txt = otSrpServerServiceGetTxtData(service, &length);
	otDnsTxtEntryIterator iterator;
	otDnsTxtEntry entry;

	VerifyOrReturn(txt != nullptr && length > 0);
	otDnsInitTxtEntryIterator(&iterator, txt, length);
	while (otDnsGetNextTxtEntry(&iterator, &entry) == OT_ERROR_NONE) {
		uint32_t value;

		if (entry.mKey == nullptr || !TxtNumber(entry, value)) {
			continue;
		}
		if (strcmp(entry.mKey, "SII") == 0) {
			data.mrpRetryIntervalIdle = System::Clock::Milliseconds32(value);
		} else if (strcmp(entry.mKey, "SAI") == 0) {
			data.mrpRetryIntervalActive = System::Clock::Milliseconds32(value);
		} else if (strcmp(entry.mKey, "SAT") == 0) {
			data.mrpRetryActiveThreshold = System::Clock::Milliseconds16(static_cast<uint16_t>(value));
		} else if (strcmp(entry.mKey, "T") == 0) {
			data.supportsTcpServer = (value & 0x4) != 0;
		} else if (strcmp(entry.mKey, "ICD") == 0) {
			data.isICDOperatingAsLIT = std::make_optional(value != 0);
		}
	}
}

/* Look the node up in the SRP server; fills nodeData and returns true when it is registered. */
bool LookupSrp(const PeerId &peerId, ResolvedNodeData &nodeData)
{
	char instance[34];
	bool found = false;

	snprintf(instance, sizeof(instance), "%016llX-%016llX",
		 static_cast<unsigned long long>(peerId.GetCompressedFabricId()),
		 static_cast<unsigned long long>(peerId.GetNodeId()));

	openthread_mutex_lock();
	otInstance *ot = openthread_get_default_instance();
	const otSrpServerHost *host = nullptr;

	while (!found && (host = otSrpServerGetNextHost(ot, host)) != nullptr) {
		const otSrpServerService *service = nullptr;

		if (otSrpServerHostIsDeleted(host)) {
			continue;
		}
		while ((service = otSrpServerHostGetNextService(host, service)) != nullptr) {
			const char *name = otSrpServerServiceGetInstanceName(service);

			if (otSrpServerServiceIsDeleted(service) || name == nullptr ||
			    strncasecmp(name, instance, strlen(instance)) != 0 || name[strlen(instance)] != '.' ||
			    strstr(name, "._matter._tcp") == nullptr) {
				continue;
			}

			CommonResolutionData &data = nodeData.resolutionData;
			uint8_t numAddresses = 0;
			const otIp6Address *addresses = otSrpServerHostGetAddresses(host, &numAddresses);
			const char *hostName = otSrpServerHostGetFullName(host);

			data = CommonResolutionData();
			data.port = otSrpServerServiceGetPort(service);
			data.interfaceId = Inet::InterfaceId::Null();
			for (uint8_t i = 0; i < numAddresses && data.numIPs < CommonResolutionData::kMaxIPAddresses; i++) {
				Inet::IPAddress address;

				memcpy(address.Addr, addresses[i].mFields.m8, sizeof(address.Addr));
				if (!address.IsIPv6LinkLocal()) {
					data.ipAddress[data.numIPs++] = address;
				}
			}
			if (hostName != nullptr) {
				/* "<host>.default.service.arpa." -> "<host>" */
				size_t n = strcspn(hostName, ".");

				n = std::min(n, sizeof(data.hostName) - 1);
				memcpy(data.hostName, hostName, n);
				data.hostName[n] = '\0';
			}
			ApplyTxt(service, data);
			nodeData.operationalData.peerId = peerId;
			found = data.numIPs > 0;
			break;
		}
	}
	openthread_mutex_unlock();
	return found;
}

void sResolverDeliver(uint8_t slot);

class SrpFirstResolver : public Resolver {
public:
	void SetInner(Resolver &inner) { mInner = &inner; }

	CHIP_ERROR Init(Inet::EndPointManager<Inet::UDPEndPoint> *endPointManager) override
	{
		return mInner->Init(endPointManager);
	}
	bool IsInitialized() override { return mInner->IsInitialized(); }
	void Shutdown() override { mInner->Shutdown(); }

	void SetOperationalDelegate(OperationalResolveDelegate *delegate) override
	{
		mDelegate = delegate;
		mInner->SetOperationalDelegate(delegate);
	}

	CHIP_ERROR ResolveNodeId(const PeerId &peerId) override
	{
		ResolvedNodeData nodeData;

		if (mDelegate == nullptr || !LookupSrp(peerId, nodeData)) {
			return mInner->ResolveNodeId(peerId);
		}
		/* Deliver asynchronously, as the mDNS resolver does. A lambda event may
		 * not capture a PeerId (8-byte alignment), so pass a slot index. */
		uint8_t slot = mNextSlot;

		mNextSlot = (mNextSlot + 1) % kPendingSlots;
		mPending[slot] = peerId;
		return DeviceLayer::SystemLayer().ScheduleLambda([slot] { sResolverDeliver(slot); });
	}

	void Deliver(uint8_t slot)
	{
		const PeerId peerId = mPending[slot];
		ResolvedNodeData nodeData;

		if (mDelegate != nullptr && LookupSrp(peerId, nodeData)) {
			nodeData.LogNodeIdResolved();
			mDelegate->OnOperationalNodeResolved(nodeData);
		} else {
			(void)mInner->ResolveNodeId(peerId);
		}
	}

	void NodeIdResolutionNoLongerNeeded(const PeerId &peerId) override
	{
		mInner->NodeIdResolutionNoLongerNeeded(peerId);
	}
	CHIP_ERROR StartDiscovery(DiscoveryType type, DiscoveryFilter filter, DiscoveryContext &context) override
	{
		return mInner->StartDiscovery(type, filter, context);
	}
	CHIP_ERROR StopDiscovery(DiscoveryContext &context) override { return mInner->StopDiscovery(context); }
	CHIP_ERROR ReconfirmRecord(const char *hostname, Inet::IPAddress address, Inet::InterfaceId interfaceId) override
	{
		return mInner->ReconfirmRecord(hostname, address, interfaceId);
	}

private:
	static constexpr uint8_t kPendingSlots = 8;

	Resolver *mInner = nullptr;
	PeerId mPending[kPendingSlots];
	uint8_t mNextSlot = 0;
	OperationalResolveDelegate *mDelegate = nullptr;
};

SrpFirstResolver sResolver;

void sResolverDeliver(uint8_t slot)
{
	sResolver.Deliver(slot);
}

} /* namespace */

void HubInstallSrpResolver()
{
	sResolver.SetInner(Resolver::Instance());
	Resolver::SetInstance(sResolver);
	LOG_INF("Operational resolution: hub SRP server first, then mDNS");
}
