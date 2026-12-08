/*
 * Copyright (c) 2026 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
 */

/*
 * Device manager of the nRF7120 Hub (see hub_devices.h).
 *
 * Discovery: the nodes of the hub's fabric advertise _matter._tcp with the
 * _I<compressed fabric ID> subtype, either directly on the LAN (Wi-Fi nodes) or
 * through the advertising proxy of a Thread Border Router (Thread nodes). The
 * hub browses for them with CHIP's minimal mDNS, and also reads its own SRP
 * server (Thread nodes on its own network, which its advertising proxy publishes
 * with OpenThread's mDNS and minimal mDNS does not see).
 *
 * State: one wildcard subscription (all attributes, all events) per node, with
 * CHIP's auto-resubscribe (the ReadClient also sets up CASE itself). Values of
 * interest for the web UI are picked out of the reports.
 */

#include "hub_devices.h"

#include <app-common/zap-generated/cluster-objects.h>
#include <app-common/zap-generated/ids/Clusters.h>
#include <app/InteractionModelEngine.h>
#include <app/ReadClient.h>
#include <app/server/Server.h>
#include <controller/InvokeInteraction.h>
#include <lib/dnssd/Resolver.h>
#include <lib/support/CodeUtils.h>
#include <platform/CHIPDeviceLayer.h>

#include <openthread/srp_server.h>
#include <openthread/thread.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/linker/section_tags.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/openthread.h>

#include <cstdio>
#include <cstring>
#include <strings.h>

LOG_MODULE_REGISTER(hub_devices, CONFIG_CHIP_APP_LOG_LEVEL);

using namespace chip;
using namespace chip::app;
using namespace chip::app::Clusters;
using namespace chip::DeviceLayer;

/* RAM above the Wi-Fi IPC shared memory (see the board overlay). NOLOAD: zeroed in Init(). */
/* Section of the sram_hi devicetree node (zephyr,memory-region = "SRAM_HI"). */
#define HUB_SRAM_HI __attribute__((section("SRAM_HI")))

namespace {

constexpr size_t kMaxDevices = 16;
constexpr size_t kMaxEndpoints = 8;
constexpr size_t kMaxEvents = 48;
constexpr size_t kMaxCommands = 4;
constexpr uint16_t kMinIntervalSeconds = 0;
constexpr uint16_t kMaxIntervalSeconds = 60;
constexpr System::Clock::Seconds32 kRefreshInterval{ 60 };

/* Bits of EndpointState::clusters: which clusters were seen on the endpoint. */
enum ClusterBit : uint16_t {
	kOnOffBit = BIT(0),
	kLevelBit = BIT(1),
	kTemperatureBit = BIT(2),
	kHumidityBit = BIT(3),
	kIlluminanceBit = BIT(4),
	kPressureBit = BIT(5),
	kOccupancyBit = BIT(6),
	kBooleanStateBit = BIT(7),
	kSwitchBit = BIT(8),
	kBatteryBit = BIT(9),
};

struct EndpointState {
	EndpointId id;
	uint32_t deviceType;
	uint16_t clusters;
	bool onOff;
	uint8_t level;
	int16_t temperature; /* 0.01 degC */
	uint16_t humidity;   /* 0.01 % */
	uint16_t illuminance;
	int16_t pressure; /* 0.1 kPa */
	uint8_t occupancy;
	bool booleanState;
	uint8_t switchPosition;
	uint8_t switchPositions;
	uint8_t battery; /* 0.5 % */
	uint32_t lastPress; /* event sequence of the last Switch event */
};

enum class DeviceState : uint8_t { kUnused, kConnecting, kOnline, kOffline };

struct DeviceRecord {
	DeviceState state;
	NodeId nodeId;
	int64_t lastReportMs;
	uint16_t vendorId;
	uint16_t productId;
	char vendorName[33];
	char productName[33];
	char nodeLabel[33];
	char softwareVersion[65];
	uint8_t endpointCount;
	EndpointState endpoints[kMaxEndpoints];
};

struct EventRecord {
	uint32_t seq;
	int64_t timeMs;
	NodeId nodeId;
	EndpointId endpoint;
	char text[56];
};

/* Large, plain data in SRAM_HI. */
DeviceRecord sDevices[kMaxDevices] HUB_SRAM_HI;
EventRecord sEvents[kMaxEvents] HUB_SRAM_HI;

uint32_t sEventSeq;
bool sStarted;
FabricIndex sFabricIndex = kUndefinedFabricIndex;
CompressedFabricId sCompressedFabricId;
NodeId sOwnNodeId;

/* ---- Helpers ---- */

void CopySpan(char *dst, size_t size, const CharSpan &span)
{
	size_t len = std::min(span.size(), size - 1);

	memcpy(dst, span.data(), len);
	dst[len] = '\0';
}

DeviceRecord *FindDevice(NodeId nodeId)
{
	for (DeviceRecord &device : sDevices) {
		if (device.state != DeviceState::kUnused && device.nodeId == nodeId) {
			return &device;
		}
	}
	return nullptr;
}

EndpointState *FindEndpoint(DeviceRecord &device, EndpointId endpoint, bool create)
{
	for (uint8_t i = 0; i < device.endpointCount; i++) {
		if (device.endpoints[i].id == endpoint) {
			return &device.endpoints[i];
		}
	}
	if (!create || endpoint == kRootEndpointId || device.endpointCount >= kMaxEndpoints) {
		return nullptr;
	}
	EndpointState &state = device.endpoints[device.endpointCount++];
	memset(&state, 0, sizeof(state));
	state.id = endpoint;
	return &state;
}

void AddEvent(NodeId nodeId, EndpointId endpoint, const char *fmt, ...) __printf_like(3, 4);

void AddEvent(NodeId nodeId, EndpointId endpoint, const char *fmt, ...)
{
	EventRecord &event = sEvents[sEventSeq % kMaxEvents];
	va_list args;

	event.seq = ++sEventSeq;
	event.timeMs = k_uptime_get();
	event.nodeId = nodeId;
	event.endpoint = endpoint;
	va_start(args, fmt);
	vsnprintf(event.text, sizeof(event.text), fmt, args);
	va_end(args);
	LOG_INF("Node 0x%llx ep %u: %s", static_cast<unsigned long long>(nodeId), endpoint, event.text);
}

/* ---- Subscriptions ---- */

class DeviceSession : public ReadClient::Callback {
public:
	void Start(DeviceRecord &record);
	void Stop();
	bool Active() const { return mReadClient != nullptr; }

private:
	void OnAttributeData(const ConcreteDataAttributePath &aPath, TLV::TLVReader *apData,
			     const StatusIB &aStatus) override;
	void OnEventData(const EventHeader &aEventHeader, TLV::TLVReader *apData, const StatusIB *apStatus) override;
	void OnSubscriptionEstablished(SubscriptionId aSubscriptionId) override;
	CHIP_ERROR OnResubscriptionNeeded(ReadClient *apReadClient, CHIP_ERROR aTerminationCause) override;
	void OnError(CHIP_ERROR aError) override;
	void OnDone(ReadClient *apReadClient) override;
	CHIP_ERROR GetHighestReceivedEventNumber(Optional<EventNumber> &aEventNumber) override;

	void HandleAttribute(DeviceRecord &device, const ConcreteDataAttributePath &path, TLV::TLVReader &reader);
	void HandleEvent(DeviceRecord &device, const EventHeader &header, TLV::TLVReader &reader);

	DeviceRecord *mRecord = nullptr;
	ReadClient *mReadClient = nullptr;
	AttributePathParams mAttributePath;
	EventPathParams mEventPath;
	Optional<EventNumber> mHighestEvent;
	bool mPrimed = false;
};

DeviceSession sSessions[kMaxDevices];

DeviceSession &SessionFor(const DeviceRecord &record)
{
	return sSessions[&record - sDevices];
}

void DeviceSession::Start(DeviceRecord &record)
{
	VerifyOrReturn(mReadClient == nullptr);
	mRecord = &record;
	mPrimed = false;

	InteractionModelEngine *engine = InteractionModelEngine::GetInstance();
	mReadClient = Platform::New<ReadClient>(engine, &Server::GetInstance().GetExchangeManager(), *this,
						ReadClient::InteractionType::Subscribe);
	VerifyOrReturn(mReadClient != nullptr, LOG_ERR("No memory for a subscription"));

	/* Wildcard paths: every attribute and event of the node (always within the spec minima). */
	mAttributePath = AttributePathParams();
	mEventPath = EventPathParams();
	/* Urgent: report events at once. Non-urgent events wait for the next
	 * report (an attribute change or max interval), which delays e.g. a
	 * Switch LongPress, that changes no attribute, until the release. */
	mEventPath.mIsUrgentEvent = true;

	ReadPrepareParams params;
	params.mpAttributePathParamsList = &mAttributePath;
	params.mAttributePathParamsListSize = 1;
	params.mpEventPathParamsList = &mEventPath;
	params.mEventPathParamsListSize = 1;
	params.mMinIntervalFloorSeconds = kMinIntervalSeconds;
	params.mMaxIntervalCeilingSeconds = kMaxIntervalSeconds;
	params.mKeepSubscriptions = true;
	params.mIsFabricFiltered = true;
	if (mHighestEvent.HasValue()) {
		params.mEventNumber.SetValue(mHighestEvent.Value() + 1);
	}

	record.state = DeviceState::kConnecting;
	CHIP_ERROR err =
		mReadClient->SendAutoResubscribeRequest(ScopedNodeId(record.nodeId, sFabricIndex), std::move(params));
	if (err != CHIP_NO_ERROR) {
		LOG_ERR("Subscribing to node 0x%llx failed: %" CHIP_ERROR_FORMAT,
			static_cast<unsigned long long>(record.nodeId), err.Format());
		Platform::Delete(mReadClient);
		mReadClient = nullptr;
		record.state = DeviceState::kOffline;
	}
}

void DeviceSession::Stop()
{
	if (mReadClient != nullptr) {
		Platform::Delete(mReadClient);
		mReadClient = nullptr;
	}
	mRecord = nullptr;
	mHighestEvent.ClearValue();
}

void DeviceSession::OnSubscriptionEstablished(SubscriptionId aSubscriptionId)
{
	VerifyOrReturn(mRecord != nullptr);
	if (mRecord->state != DeviceState::kOnline) {
		AddEvent(mRecord->nodeId, kRootEndpointId, "online");
	}
	mRecord->state = DeviceState::kOnline;
	mRecord->lastReportMs = k_uptime_get();
	mPrimed = true;
}

CHIP_ERROR DeviceSession::OnResubscriptionNeeded(ReadClient *apReadClient, CHIP_ERROR aTerminationCause)
{
	if (mRecord != nullptr && mRecord->state == DeviceState::kOnline) {
		AddEvent(mRecord->nodeId, kRootEndpointId, "offline");
	}
	if (mRecord != nullptr) {
		mRecord->state = DeviceState::kOffline;
	}
	/* Default policy: retry with exponential backoff, re-establishing CASE. */
	return ReadClient::Callback::OnResubscriptionNeeded(apReadClient, aTerminationCause);
}

void DeviceSession::OnError(CHIP_ERROR aError)
{
	if (mRecord != nullptr) {
		LOG_DBG("Subscription to node 0x%llx: %" CHIP_ERROR_FORMAT,
			static_cast<unsigned long long>(mRecord->nodeId), aError.Format());
	}
}

void DeviceSession::OnDone(ReadClient *apReadClient)
{
	/* Only after a non-recoverable error (or Stop()): retried by the refresh timer. */
	if (mReadClient == apReadClient) {
		Platform::Delete(mReadClient);
		mReadClient = nullptr;
	}
	if (mRecord != nullptr) {
		mRecord->state = DeviceState::kOffline;
	}
}

CHIP_ERROR DeviceSession::GetHighestReceivedEventNumber(Optional<EventNumber> &aEventNumber)
{
	aEventNumber = mHighestEvent;
	return CHIP_NO_ERROR;
}

void DeviceSession::OnAttributeData(const ConcreteDataAttributePath &aPath, TLV::TLVReader *apData,
				    const StatusIB &aStatus)
{
	VerifyOrReturn(mRecord != nullptr && apData != nullptr && aStatus.IsSuccess());
	mRecord->lastReportMs = k_uptime_get();
	HandleAttribute(*mRecord, aPath, *apData);
}

void DeviceSession::OnEventData(const EventHeader &aEventHeader, TLV::TLVReader *apData, const StatusIB *apStatus)
{
	VerifyOrReturn(mRecord != nullptr && apData != nullptr && apStatus == nullptr);
	if (!mHighestEvent.HasValue() || aEventHeader.mEventNumber > mHighestEvent.Value()) {
		mHighestEvent.SetValue(aEventHeader.mEventNumber);
	}
	/* Events from before the first subscription (buffered on the node) are not reported. */
	VerifyOrReturn(mPrimed);
	HandleEvent(*mRecord, aEventHeader, *apData);
}

template <typename T> bool DecodeNullable(TLV::TLVReader &reader, T &out)
{
	DataModel::Nullable<T> value;

	if (DataModel::Decode(reader, value) != CHIP_NO_ERROR || value.IsNull()) {
		return false;
	}
	out = value.Value();
	return true;
}

void DeviceSession::HandleAttribute(DeviceRecord &device, const ConcreteDataAttributePath &path,
				    TLV::TLVReader &reader)
{
	CharSpan text;

	switch (path.mClusterId) {
	case BasicInformation::Id:
		switch (path.mAttributeId) {
		case BasicInformation::Attributes::VendorName::Id:
			if (DataModel::Decode(reader, text) == CHIP_NO_ERROR) {
				CopySpan(device.vendorName, sizeof(device.vendorName), text);
			}
			break;
		case BasicInformation::Attributes::VendorID::Id:
			(void)DataModel::Decode(reader, device.vendorId);
			break;
		case BasicInformation::Attributes::ProductName::Id:
			if (DataModel::Decode(reader, text) == CHIP_NO_ERROR) {
				CopySpan(device.productName, sizeof(device.productName), text);
			}
			break;
		case BasicInformation::Attributes::ProductID::Id:
			(void)DataModel::Decode(reader, device.productId);
			break;
		case BasicInformation::Attributes::NodeLabel::Id:
			if (DataModel::Decode(reader, text) == CHIP_NO_ERROR) {
				CopySpan(device.nodeLabel, sizeof(device.nodeLabel), text);
			}
			break;
		case BasicInformation::Attributes::SoftwareVersionString::Id:
			if (DataModel::Decode(reader, text) == CHIP_NO_ERROR) {
				CopySpan(device.softwareVersion, sizeof(device.softwareVersion), text);
			}
			break;
		default:
			break;
		}
		return;
	case Descriptor::Id:
		if (path.mAttributeId == Descriptor::Attributes::DeviceTypeList::Id && path.mEndpointId != kRootEndpointId) {
			DataModel::DecodableList<Descriptor::Structs::DeviceTypeStruct::DecodableType> list;
			EndpointState *ep = FindEndpoint(device, path.mEndpointId, true);

			if (ep != nullptr && DataModel::Decode(reader, list) == CHIP_NO_ERROR) {
				auto it = list.begin();
				if (it.Next()) {
					ep->deviceType = it.GetValue().deviceType;
				}
			}
		}
		return;
	default:
		break;
	}

	EndpointState *ep = FindEndpoint(device, path.mEndpointId, path.mEndpointId != kRootEndpointId);
	VerifyOrReturn(ep != nullptr);

	switch (path.mClusterId) {
	case OnOff::Id:
		if (path.mAttributeId == OnOff::Attributes::OnOff::Id && DataModel::Decode(reader, ep->onOff) == CHIP_NO_ERROR) {
			ep->clusters |= kOnOffBit;
		}
		break;
	case LevelControl::Id:
		if (path.mAttributeId == LevelControl::Attributes::CurrentLevel::Id) {
			ep->clusters |= kLevelBit;
			(void)DecodeNullable(reader, ep->level);
		}
		break;
	case TemperatureMeasurement::Id:
		if (path.mAttributeId == TemperatureMeasurement::Attributes::MeasuredValue::Id) {
			ep->clusters |= kTemperatureBit;
			(void)DecodeNullable(reader, ep->temperature);
		}
		break;
	case RelativeHumidityMeasurement::Id:
		if (path.mAttributeId == RelativeHumidityMeasurement::Attributes::MeasuredValue::Id) {
			ep->clusters |= kHumidityBit;
			(void)DecodeNullable(reader, ep->humidity);
		}
		break;
	case IlluminanceMeasurement::Id:
		if (path.mAttributeId == IlluminanceMeasurement::Attributes::MeasuredValue::Id) {
			ep->clusters |= kIlluminanceBit;
			(void)DecodeNullable(reader, ep->illuminance);
		}
		break;
	case PressureMeasurement::Id:
		if (path.mAttributeId == PressureMeasurement::Attributes::MeasuredValue::Id) {
			ep->clusters |= kPressureBit;
			(void)DecodeNullable(reader, ep->pressure);
		}
		break;
	case OccupancySensing::Id:
		if (path.mAttributeId == OccupancySensing::Attributes::Occupancy::Id) {
			ep->clusters |= kOccupancyBit;
			(void)DataModel::Decode(reader, ep->occupancy);
		}
		break;
	case BooleanState::Id:
		if (path.mAttributeId == BooleanState::Attributes::StateValue::Id) {
			ep->clusters |= kBooleanStateBit;
			(void)DataModel::Decode(reader, ep->booleanState);
		}
		break;
	case Switch::Id:
		if (path.mAttributeId == Switch::Attributes::CurrentPosition::Id) {
			ep->clusters |= kSwitchBit;
			(void)DataModel::Decode(reader, ep->switchPosition);
		} else if (path.mAttributeId == Switch::Attributes::NumberOfPositions::Id) {
			ep->clusters |= kSwitchBit;
			(void)DataModel::Decode(reader, ep->switchPositions);
		}
		break;
	case PowerSource::Id:
		if (path.mAttributeId == PowerSource::Attributes::BatPercentRemaining::Id &&
		    DecodeNullable(reader, ep->battery)) {
			ep->clusters |= kBatteryBit;
		}
		break;
	default:
		break;
	}
}

void DeviceSession::HandleEvent(DeviceRecord &device, const EventHeader &header, TLV::TLVReader &reader)
{
	const ConcreteEventPath &path = header.mPath;

	switch (path.mClusterId) {
	case Switch::Id: {
		EndpointState *ep = FindEndpoint(device, path.mEndpointId, true);
		if (ep != nullptr) {
			ep->clusters |= kSwitchBit;
			ep->lastPress = sEventSeq + 1;
		}
		switch (path.mEventId) {
		case Switch::Events::InitialPress::Id: {
			Switch::Events::InitialPress::DecodableType ev;
			if (DataModel::Decode(reader, ev) == CHIP_NO_ERROR) {
				AddEvent(device.nodeId, path.mEndpointId, "button pressed (position %u)", ev.newPosition);
			}
			break;
		}
		case Switch::Events::LongPress::Id: {
			Switch::Events::LongPress::DecodableType ev;
			if (DataModel::Decode(reader, ev) == CHIP_NO_ERROR) {
				AddEvent(device.nodeId, path.mEndpointId, "button long press (position %u)", ev.newPosition);
			}
			break;
		}
		case Switch::Events::ShortRelease::Id: {
			Switch::Events::ShortRelease::DecodableType ev;
			if (DataModel::Decode(reader, ev) == CHIP_NO_ERROR) {
				AddEvent(device.nodeId, path.mEndpointId, "button short press (released from %u)",
					 ev.previousPosition);
			}
			break;
		}
		case Switch::Events::LongRelease::Id: {
			Switch::Events::LongRelease::DecodableType ev;
			if (DataModel::Decode(reader, ev) == CHIP_NO_ERROR) {
				AddEvent(device.nodeId, path.mEndpointId, "button released after long press (%u)",
					 ev.previousPosition);
			}
			break;
		}
		case Switch::Events::MultiPressComplete::Id: {
			Switch::Events::MultiPressComplete::DecodableType ev;
			if (DataModel::Decode(reader, ev) == CHIP_NO_ERROR) {
				AddEvent(device.nodeId, path.mEndpointId, "button pressed %u times",
					 ev.totalNumberOfPressesCounted);
			}
			break;
		}
		default:
			break;
		}
		break;
	}
	case BooleanState::Id:
		if (path.mEventId == BooleanState::Events::StateChange::Id) {
			BooleanState::Events::StateChange::DecodableType ev;
			if (DataModel::Decode(reader, ev) == CHIP_NO_ERROR) {
				AddEvent(device.nodeId, path.mEndpointId, "state changed to %s",
					 ev.stateValue ? "true" : "false");
			}
		}
		break;
	case OccupancySensing::Id:
		if (path.mEventId == OccupancySensing::Events::OccupancyChanged::Id) {
			OccupancySensing::Events::OccupancyChanged::DecodableType ev;
			if (DataModel::Decode(reader, ev) == CHIP_NO_ERROR) {
				AddEvent(device.nodeId, path.mEndpointId, "occupancy %s",
					 ev.occupancy.Raw() ? "detected" : "cleared");
			}
		}
		break;
	case BasicInformation::Id:
		if (path.mEventId == BasicInformation::Events::StartUp::Id) {
			AddEvent(device.nodeId, path.mEndpointId, "started up");
		} else if (path.mEventId == BasicInformation::Events::ShutDown::Id) {
			AddEvent(device.nodeId, path.mEndpointId, "shutting down");
		}
		break;
	default:
		break;
	}
}

/* ---- Device table (Matter thread) ---- */

void AddNode(NodeId nodeId)
{
	VerifyOrReturn(sFabricIndex != kUndefinedFabricIndex && nodeId != sOwnNodeId && IsOperationalNodeId(nodeId));

	DeviceRecord *device = FindDevice(nodeId);
	if (device != nullptr) {
		return;
	}
	for (DeviceRecord &record : sDevices) {
		if (record.state == DeviceState::kUnused) {
			memset(&record, 0, sizeof(record));
			record.nodeId = nodeId;
			record.state = DeviceState::kConnecting;
			LOG_INF("Found node 0x%llx on the hub's fabric", static_cast<unsigned long long>(nodeId));
			SessionFor(record).Start(record);
			return;
		}
	}
	LOG_WRN("Device table full, node 0x%llx ignored", static_cast<unsigned long long>(nodeId));
}

void RemoveNode(NodeId nodeId)
{
	DeviceRecord *device = FindDevice(nodeId);
	VerifyOrReturn(device != nullptr);
	SessionFor(*device).Stop();
	device->state = DeviceState::kUnused;
}

/* ---- Discovery ---- */

class OperationalBrowser : public Dnssd::DiscoverNodeDelegate {
public:
	void OnNodeDiscovered(const Dnssd::DiscoveredNodeData &nodeData) override
	{
		VerifyOrReturn(nodeData.Is<Dnssd::OperationalNodeBrowseData>());
		const auto &data = nodeData.Get<Dnssd::OperationalNodeBrowseData>();
		if (!data.hasZeroTTL && data.peerId.GetCompressedFabricId() == sCompressedFabricId) {
			AddNode(data.peerId.GetNodeId());
		}
	}
};

OperationalBrowser sBrowser;
Dnssd::DiscoveryContext *sDiscoveryContext;

void BrowseLan()
{
	if (sDiscoveryContext == nullptr) {
		sDiscoveryContext = Platform::New<Dnssd::DiscoveryContext>();
		VerifyOrReturn(sDiscoveryContext != nullptr);
		sDiscoveryContext->SetDiscoveryDelegate(&sBrowser);
	}
	(void)Dnssd::Resolver::Instance().StopDiscovery(*sDiscoveryContext);
	CHIP_ERROR err = Dnssd::Resolver::Instance().StartDiscovery(
		Dnssd::DiscoveryType::kOperational,
		Dnssd::DiscoveryFilter(Dnssd::DiscoveryFilterType::kCompressedFabricId, sCompressedFabricId),
		*sDiscoveryContext);
	if (err != CHIP_NO_ERROR) {
		LOG_WRN("Operational browse failed: %" CHIP_ERROR_FORMAT, err.Format());
	}
}

/* Matter nodes registered with the hub's own SRP server ("<CFID>-<NodeID>._matter._tcp..."). */
void BrowseSrpServer()
{
	NodeId found[kMaxDevices];
	size_t count = 0;
	char prefix[18];

	snprintf(prefix, sizeof(prefix), "%016llX-", static_cast<unsigned long long>(sCompressedFabricId));

	openthread_mutex_lock();
	otInstance *instance = openthread_get_default_instance();
	const otSrpServerHost *host = nullptr;

	while ((host = otSrpServerGetNextHost(instance, host)) != nullptr && count < kMaxDevices) {
		const otSrpServerService *service = nullptr;

		if (otSrpServerHostIsDeleted(host)) {
			continue;
		}
		while ((service = otSrpServerHostGetNextService(host, service)) != nullptr && count < kMaxDevices) {
			const char *name = otSrpServerServiceGetInstanceName(service);

			if (otSrpServerServiceIsDeleted(service) || name == nullptr ||
			    strncasecmp(name, prefix, strlen(prefix)) != 0 || strstr(name, "._matter._tcp") == nullptr) {
				continue;
			}
			found[count++] = strtoull(name + strlen(prefix), nullptr, 16);
		}
	}
	openthread_mutex_unlock();

	for (size_t i = 0; i < count; i++) {
		AddNode(found[i]);
	}
}

/* Fabrics of the big ecosystems, identified by the admin vendor ID given in AddNOC. Their
 * controllers do not grant the hub access to their devices. Google's is also the fabric that
 * the nRF Matter app's + flow (Google Play Services) commissions the hub into first. */
bool IsEcosystemFabric(const FabricInfo &fabric)
{
	switch (static_cast<uint16_t>(fabric.GetVendorId())) {
	case 0x6006: /* Google */
	case 0x1349: /* Apple */
	case 0x1217: /* Amazon */
		return true;
	default:
		return false;
	}
}

bool UpdateFabric()
{
	const FabricTable &fabrics = Server::GetInstance().GetFabricTable();
	const FabricInfo *selected = nullptr;

	/* The hub manages one fabric: the first (oldest) one that is not an ecosystem's, else the
	 * first one. */
	for (const FabricInfo &fabric : fabrics) {
		if (selected == nullptr || (IsEcosystemFabric(*selected) && !IsEcosystemFabric(fabric)) ||
		    (IsEcosystemFabric(*selected) == IsEcosystemFabric(fabric) &&
		     fabric.GetFabricIndex() < selected->GetFabricIndex())) {
			selected = &fabric;
		}
	}

	if (selected != nullptr) {
		const FabricInfo &fabric = *selected;

		if (sFabricIndex != fabric.GetFabricIndex()) {
			/* Nodes of the previously managed fabric are not reachable with this one. */
			for (DeviceRecord &device : sDevices) {
				if (device.state != DeviceState::kUnused) {
					RemoveNode(device.nodeId);
				}
			}
			sFabricIndex = fabric.GetFabricIndex();
			sCompressedFabricId = fabric.GetCompressedFabricId();
			sOwnNodeId = fabric.GetNodeId();
			LOG_INF("Hub device manager on fabric index %u (vendor 0x%04x, compressed fabric ID 0x%016llX)",
				sFabricIndex, static_cast<unsigned>(fabric.GetVendorId()),
				static_cast<unsigned long long>(sCompressedFabricId));
		}
		return true;
	}
	sFabricIndex = kUndefinedFabricIndex;
	return false;
}

void Refresh(System::Layer *, void *)
{
	if (UpdateFabric()) {
		BrowseLan();
		BrowseSrpServer();

		/* Nodes whose subscription ended for good: try again. */
		for (DeviceRecord &device : sDevices) {
			if (device.state != DeviceState::kUnused && !SessionFor(device).Active()) {
				SessionFor(device).Start(device);
			}
		}
	}
	(void)SystemLayer().StartTimer(kRefreshInterval, Refresh, nullptr);
}

/* ---- Commands ---- */

struct CommandOp {
	enum class Kind : uint8_t { kOn, kOff, kToggle, kLevel };

	bool used;
	NodeId nodeId;
	EndpointId endpoint;
	Kind kind;
	uint8_t level;
	Callback::Callback<OnDeviceConnected> onConnected;
	Callback::Callback<OnDeviceConnectionFailure> onFailure;

	CommandOp() : onConnected(OnConnected, this), onFailure(OnFailure, this) {}

	static void OnConnected(void *context, Messaging::ExchangeManager &exchangeMgr, const SessionHandle &session);
	static void OnFailure(void *context, const ScopedNodeId &peerId, CHIP_ERROR error);
};

CommandOp sCommands[kMaxCommands];

void CommandOp::OnConnected(void *context, Messaging::ExchangeManager &exchangeMgr, const SessionHandle &session)
{
	auto *op = static_cast<CommandOp *>(context);
	NodeId nodeId = op->nodeId;
	EndpointId endpoint = op->endpoint;

	auto onSuccess = [op](const ConcreteCommandPath &, const StatusIB &, const auto &) { op->used = false; };
	auto onError = [op, nodeId, endpoint](CHIP_ERROR error) {
		AddEvent(nodeId, endpoint, "command failed: %" CHIP_ERROR_FORMAT, error.Format());
		op->used = false;
	};
	CHIP_ERROR err = CHIP_NO_ERROR;

	switch (op->kind) {
	case Kind::kOn:
		err = Controller::InvokeCommandRequest(&exchangeMgr, session, endpoint, OnOff::Commands::On::Type(),
						       onSuccess, onError);
		break;
	case Kind::kOff:
		err = Controller::InvokeCommandRequest(&exchangeMgr, session, endpoint, OnOff::Commands::Off::Type(),
						       onSuccess, onError);
		break;
	case Kind::kToggle:
		err = Controller::InvokeCommandRequest(&exchangeMgr, session, endpoint, OnOff::Commands::Toggle::Type(),
						       onSuccess, onError);
		break;
	case Kind::kLevel: {
		LevelControl::Commands::MoveToLevelWithOnOff::Type command;
		command.level = op->level;
		command.transitionTime.SetNonNull(static_cast<uint16_t>(5)); /* 0.5 s */
		command.optionsMask.ClearAll();
		command.optionsOverride.ClearAll();
		err = Controller::InvokeCommandRequest(&exchangeMgr, session, endpoint, command, onSuccess, onError);
		break;
	}
	}
	if (err != CHIP_NO_ERROR) {
		onError(err);
	}
}

void CommandOp::OnFailure(void *context, const ScopedNodeId &peerId, CHIP_ERROR error)
{
	auto *op = static_cast<CommandOp *>(context);

	AddEvent(op->nodeId, op->endpoint, "not reachable: %" CHIP_ERROR_FORMAT, error.Format());
	op->used = false;
}

/* ---- JSON ---- */

class JsonWriter {
public:
	JsonWriter(char *buf, size_t size) : mBuf(buf), mSize(size) {}

	void Raw(const char *fmt, ...) __printf_like(2, 3)
	{
		va_list args;

		VerifyOrReturn(mLen < mSize);
		va_start(args, fmt);
		int n = vsnprintf(mBuf + mLen, mSize - mLen, fmt, args);
		va_end(args);
		mLen = (n < 0) ? mSize : mLen + static_cast<size_t>(n);
	}

	void String(const char *key, const char *value)
	{
		Raw("\"%s\":\"", key);
		for (const char *p = value; *p != '\0'; p++) {
			if (*p == '"' || *p == '\\') {
				Raw("\\%c", *p);
			} else if (static_cast<unsigned char>(*p) < 0x20) {
				Raw("\\u%04x", *p);
			} else {
				Raw("%c", *p);
			}
		}
		Raw("\"");
	}

	int Result() const { return mLen < mSize ? static_cast<int>(mLen) : -1; }

private:
	char *mBuf;
	size_t mSize;
	size_t mLen = 0;
};

const char *StateName(DeviceState state)
{
	switch (state) {
	case DeviceState::kConnecting:
		return "connecting";
	case DeviceState::kOnline:
		return "online";
	default:
		return "offline";
	}
}

void WriteEndpoint(JsonWriter &json, const EndpointState &ep)
{
	json.Raw("{\"id\":%u,\"deviceType\":%u", ep.id, static_cast<unsigned>(ep.deviceType));
	if (ep.clusters & kOnOffBit) {
		json.Raw(",\"onOff\":%s", ep.onOff ? "true" : "false");
	}
	if (ep.clusters & kLevelBit) {
		json.Raw(",\"level\":%u", ep.level);
	}
	if (ep.clusters & kTemperatureBit) {
		json.Raw(",\"temperature\":%d.%02d", ep.temperature / 100, abs(ep.temperature % 100));
	}
	if (ep.clusters & kHumidityBit) {
		json.Raw(",\"humidity\":%u.%02u", ep.humidity / 100, ep.humidity % 100);
	}
	if (ep.clusters & kIlluminanceBit) {
		json.Raw(",\"illuminance\":%u", ep.illuminance);
	}
	if (ep.clusters & kPressureBit) {
		json.Raw(",\"pressure\":%d.%d", ep.pressure / 10, abs(ep.pressure % 10));
	}
	if (ep.clusters & kOccupancyBit) {
		json.Raw(",\"occupied\":%s", (ep.occupancy & 1) ? "true" : "false");
	}
	if (ep.clusters & kBooleanStateBit) {
		json.Raw(",\"state\":%s", ep.booleanState ? "true" : "false");
	}
	if (ep.clusters & kSwitchBit) {
		json.Raw(",\"switchPosition\":%u,\"switchPositions\":%u,\"lastPress\":%u", ep.switchPosition,
			 ep.switchPositions, static_cast<unsigned>(ep.lastPress));
	}
	if (ep.clusters & kBatteryBit) {
		json.Raw(",\"battery\":%u", ep.battery / 2);
	}
	json.Raw("}");
}

int WriteDevices(char *buf, size_t size)
{
	JsonWriter json(buf, size);
	bool first = true;
	int64_t now = k_uptime_get();

	json.Raw("[");
	for (const DeviceRecord &device : sDevices) {
		if (device.state == DeviceState::kUnused) {
			continue;
		}
		json.Raw("%s{\"node\":%llu,\"status\":\"%s\",\"vendorId\":%u,\"productId\":%u,", first ? "" : ",",
			 static_cast<unsigned long long>(device.nodeId), StateName(device.state), device.vendorId,
			 device.productId);
		json.String("vendor", device.vendorName);
		json.Raw(",");
		json.String("product", device.productName);
		json.Raw(",");
		json.String("label", device.nodeLabel);
		json.Raw(",");
		json.String("softwareVersion", device.softwareVersion);
		json.Raw(",\"lastReportAgo\":%lld,\"endpoints\":[",
			 device.lastReportMs ? static_cast<long long>((now - device.lastReportMs) / 1000) : -1LL);
		for (uint8_t i = 0; i < device.endpointCount; i++) {
			if (i > 0) {
				json.Raw(",");
			}
			WriteEndpoint(json, device.endpoints[i]);
		}
		json.Raw("]}");
		first = false;
	}
	json.Raw("]");
	return json.Result();
}

int WriteEvents(char *buf, size_t size, uint32_t since)
{
	JsonWriter json(buf, size);
	bool first = true;
	int64_t now = k_uptime_get();
	uint32_t oldest = sEventSeq > kMaxEvents ? sEventSeq - kMaxEvents + 1 : 1;

	json.Raw("{\"last\":%u,\"events\":[", static_cast<unsigned>(sEventSeq));
	for (uint32_t seq = std::max(oldest, since + 1); seq <= sEventSeq; seq++) {
		const EventRecord &event = sEvents[(seq - 1) % kMaxEvents];

		json.Raw("%s{\"seq\":%u,\"ago\":%lld,\"node\":%llu,\"endpoint\":%u,", first ? "" : ",",
			 static_cast<unsigned>(event.seq), static_cast<long long>((now - event.timeMs) / 1000),
			 static_cast<unsigned long long>(event.nodeId), event.endpoint);
		json.String("text", event.text);
		json.Raw("}");
		first = false;
	}
	json.Raw("]}");
	return json.Result();
}

} // namespace

/* ---- C API ---- */

extern "C" void hub_devices_start(void)
{
	(void)PlatformMgr().ScheduleWork([](intptr_t) {
		VerifyOrReturn(!sStarted);
		sStarted = true;
		memset(sDevices, 0, sizeof(sDevices));
		memset(sEvents, 0, sizeof(sEvents));
		sEventSeq = 0;
		Refresh(nullptr, nullptr);
	});
}

extern "C" int hub_json_devices(char *buf, size_t size)
{
	PlatformMgr().LockChipStack();
	int len = sStarted ? WriteDevices(buf, size) : snprintf(buf, size, "[]");
	PlatformMgr().UnlockChipStack();
	return len;
}

extern "C" int hub_json_events(char *buf, size_t size, uint32_t since)
{
	PlatformMgr().LockChipStack();
	int len = sStarted ? WriteEvents(buf, size, since) : snprintf(buf, size, "{\"last\":0,\"events\":[]}");
	PlatformMgr().UnlockChipStack();
	return len;
}

extern "C" int hub_json_status(char *buf, size_t size)
{
	char networkName[OT_NETWORK_NAME_MAX_SIZE + 1] = "";
	const char *role;
	uint8_t channel;
	unsigned devices = 0;
	unsigned online = 0;

	openthread_mutex_lock();
	otInstance *instance = openthread_get_default_instance();
	role = otThreadDeviceRoleToString(otThreadGetDeviceRole(instance));
	strncpy(networkName, otThreadGetNetworkName(instance), sizeof(networkName) - 1);
	channel = otLinkGetChannel(instance);
	openthread_mutex_unlock();

	JsonWriter json(buf, size);

	PlatformMgr().LockChipStack();
	for (const DeviceRecord &device : sDevices) {
		if (sStarted && device.state != DeviceState::kUnused) {
			devices++;
			online += device.state == DeviceState::kOnline;
		}
	}
	json.Raw("{\"name\":\"nRF7120-Hub\",\"uptime\":%lld,\"fabricIndex\":%u,\"nodeId\":%llu,"
		 "\"compressedFabricId\":\"%016llX\",\"devices\":%u,\"online\":%u,",
		 static_cast<long long>(k_uptime_get() / 1000), sFabricIndex,
		 static_cast<unsigned long long>(sOwnNodeId), static_cast<unsigned long long>(sCompressedFabricId),
		 devices, online);
	PlatformMgr().UnlockChipStack();

	json.Raw("\"thread\":{\"role\":\"%s\",", role);
	json.String("network", networkName);
	json.Raw(",\"channel\":%u}}", channel);
	return json.Result();
}

extern "C" int hub_command(uint64_t node_id, uint16_t endpoint, const char *command, int value)
{
	CommandOp::Kind kind;

	if (strcmp(command, "on") == 0) {
		kind = CommandOp::Kind::kOn;
	} else if (strcmp(command, "off") == 0) {
		kind = CommandOp::Kind::kOff;
	} else if (strcmp(command, "toggle") == 0) {
		kind = CommandOp::Kind::kToggle;
	} else if (strcmp(command, "level") == 0 && value >= 0 && value <= 254) {
		kind = CommandOp::Kind::kLevel;
	} else {
		return -EINVAL;
	}

	int ret = -EBUSY;

	PlatformMgr().LockChipStack();
	for (CommandOp &op : sCommands) {
		if (op.used) {
			continue;
		}
		if (sFabricIndex == kUndefinedFabricIndex) {
			ret = -ENOTCONN;
			break;
		}
		op.used = true;
		op.nodeId = node_id;
		op.endpoint = endpoint;
		op.kind = kind;
		op.level = static_cast<uint8_t>(value);
		Server::GetInstance().GetCASESessionManager()->FindOrEstablishSession(
			ScopedNodeId(node_id, sFabricIndex), &op.onConnected, &op.onFailure);
		ret = 0;
		break;
	}
	PlatformMgr().UnlockChipStack();
	return ret;
}

extern "C" int hub_remove_node(uint64_t node_id)
{
	PlatformMgr().LockChipStack();
	RemoveNode(node_id);
	PlatformMgr().UnlockChipStack();
	return 0;
}

extern "C" void hub_rescan(void)
{
	(void)PlatformMgr().ScheduleWork([](intptr_t) {
		VerifyOrReturn(sStarted);
		SystemLayer().CancelTimer(Refresh, nullptr);
		Refresh(nullptr, nullptr);
	});
}
