#pragma once
// Scripted CHIP callback surface for the host tests. No CASE or IM transport.
#include <cassert>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#define CHIP_IM_GLOBAL_STATUS(status)                                                              \
  static_cast<int>(chip::Protocols::InteractionModel::Status::status)
using CHIP_ERROR = int;
constexpr int CHIP_NO_ERROR = 0;
inline uint64_t clock_ms;
inline int64_t esp_timer_get_time() { return clock_ms * 1000; }

namespace esp_matter {
using endpoint_t = int;
enum { CLUSTER_FLAG_SERVER, CLUSTER_FLAG_CLIENT };
namespace cluster {
inline std::vector<uint32_t> clients;
inline bool create(endpoint_t *, uint32_t id, int flags) {
  assert(flags == CLUSTER_FLAG_CLIENT);
  clients.push_back(id);
  return true;
}
namespace binding {
struct config_t {};
inline bool create(endpoint_t *, config_t *, int flags) { return flags == CLUSTER_FLAG_SERVER; }
} // namespace binding
} // namespace cluster
} // namespace esp_matter

namespace chip {
using NodeId = uint64_t;
using FabricIndex = uint8_t;
using EndpointId = uint16_t;
using ClusterId = uint32_t;
using AttributeId = uint32_t;
using SubscriptionId = uint32_t;
constexpr EndpointId kInvalidEndpointId = UINT16_MAX;
inline bool IsOperationalNodeId(NodeId node) { return node != 0; }
struct ScopedNodeId {
  NodeId node;
  FabricIndex fabric;
  ScopedNodeId(NodeId n, FabricIndex f) : node(n), fabric(f) {}
};
namespace Platform {
template <typename T, typename... A> T *New(A &&...args) { return new T(std::forward<A>(args)...); }
template <typename T> void Delete(T *p) { delete p; }
} // namespace Platform
using CharSpan = std::string;
namespace TLV {
enum { kTLVType_Null };
struct TLVReader {
  std::variant<std::monostate, float, int16_t, uint16_t, uint8_t, uint32_t, CharSpan> value;
  int GetType() { return value.index(); }
  template <typename T> CHIP_ERROR Get(T &x) {
    auto *v = std::get_if<T>(&value);
    if (!v)
      return 1;
    x = *v;
    return CHIP_NO_ERROR;
  }
};
} // namespace TLV
namespace Protocols::InteractionModel {
enum class Status {
  Success,
  UnsupportedAccess,
  AccessRestricted,
  UnsupportedCluster,
  UnsupportedAttribute
};
}
namespace Access {
struct SubjectDescriptor {};
struct AccessControl {
  struct Entry {};
  struct EntryListener {
    enum class ChangeType { kAdded, kRemoved, kUpdated };
    virtual ~EntryListener() = default;
    virtual void OnEntryChanged(const SubjectDescriptor *, FabricIndex, size_t, const Entry *,
                                ChangeType) = 0;
  };
  EntryListener *listener = nullptr;
  void AddEntryListener(EntryListener &entry) {
    assert(!listener);
    listener = &entry;
  }
};
inline AccessControl &GetAccessControl() {
  static AccessControl access;
  return access;
}
} // namespace Access
struct FabricTable {
  struct Delegate {
    virtual ~Delegate() = default;
    virtual void FabricWillBeRemoved(const FabricTable &, FabricIndex) {}
    virtual void OnFabricUpdated(const FabricTable &, FabricIndex) {}
  };
  Delegate *delegate = nullptr;
  CHIP_ERROR AddFabricDelegate(Delegate *d) {
    delegate = d;
    return CHIP_NO_ERROR;
  }
  NodeId GetNodeId() const { return 1234; }
  FabricTable *FindFabricWithIndex(FabricIndex i) { return i == 1 || i == 2 ? this : nullptr; }
};
namespace DeviceLayer {
enum class DeviceEventType { kBindingsChangedViaCluster };
struct ChipDeviceEvent {
  DeviceEventType Type;
};
struct Manager {
  void (*notify)(const ChipDeviceEvent *, intptr_t);
  CHIP_ERROR AddEventHandler(decltype(notify) fn) {
    notify = fn;
    return CHIP_NO_ERROR;
  }
};
inline Manager &PlatformMgr() {
  static Manager manager;
  return manager;
}
} // namespace DeviceLayer
struct SessionHandle {
  bool HasValue() const { return true; }
  SessionHandle Value() const { return {}; }
};
namespace Transport::SecureSession {
enum class Type { kCASE };
}
inline auto MakeOptional(Transport::SecureSession::Type t) { return t; }
struct Server {
  FabricTable fabrics;
  static Server &GetInstance() {
    static Server s;
    return s;
  }
  FabricTable &GetFabricTable() { return fabrics; }
  Server &GetExchangeManager() { return *this; }
  Server &GetSecureSessionManager() { return *this; }
  SessionHandle FindSecureSessionForNode(ScopedNodeId, Transport::SecureSession::Type) {
    return {};
  }
};
namespace app {
namespace Clusters {
namespace Binding {
enum { MATTER_UNICAST_BINDING, MATTER_MULTICAST_BINDING };
struct Entry {
  NodeId nodeId;
  FabricIndex fabricIndex;
  EndpointId remote;
  std::optional<ClusterId> clusterId;
  int type = MATTER_UNICAST_BINDING;
  EndpointId local = 1;
};
struct Table {
  static std::vector<Entry> &GetInstance() {
    static std::vector<Entry> entries;
    return entries;
  }
};
} // namespace Binding
namespace Pm25ConcentrationMeasurement {
constexpr ClusterId Id = 0x42a;
enum class MeasurementUnitEnum { kPpb = 1, kUgm3 = 4 };
namespace Attributes::MeasuredValue {
constexpr AttributeId Id = 0;
}
namespace Attributes::MeasurementUnit {
constexpr AttributeId Id = 8;
}
} // namespace Pm25ConcentrationMeasurement
namespace Pm1ConcentrationMeasurement {
constexpr ClusterId Id = 0x42c;
}
namespace Pm10ConcentrationMeasurement {
constexpr ClusterId Id = 0x42d;
}
namespace TotalVolatileOrganicCompoundsConcentrationMeasurement {
constexpr ClusterId Id = 0x42e;
}
namespace TemperatureMeasurement {
constexpr ClusterId Id = 0x402;
}
namespace RelativeHumidityMeasurement {
constexpr ClusterId Id = 0x405;
}
namespace BasicInformation {
constexpr ClusterId Id = 0x28;
namespace Attributes::NodeLabel {
constexpr AttributeId Id = 5;
}
} // namespace BasicInformation
namespace BridgedDeviceBasicInformation {
constexpr ClusterId Id = 0x39;
namespace Attributes::NodeLabel {
constexpr AttributeId Id = 5;
}
} // namespace BridgedDeviceBasicInformation
namespace IcdManagement {
constexpr ClusterId Id = 0x46;
namespace Attributes::OperatingMode {
constexpr AttributeId Id = 8;
}
} // namespace IcdManagement
namespace PowerSource {
constexpr ClusterId Id = 0x2f;
enum class Feature { kWired = 1, kBattery = 2 };
namespace Attributes::FeatureMap {
constexpr AttributeId Id = 0xfffc;
}
} // namespace PowerSource
} // namespace Clusters
struct StatusIB {
  Protocols::InteractionModel::Status mStatus;
};
struct AttributePathParams {
  EndpointId mEndpointId;
  ClusterId mClusterId;
  AttributeId mAttributeId;
  struct Version {
    uint32_t v = 1;
    uint32_t ValueOr(uint32_t) const { return v; }
  } mDataVersion;
  bool IsListOperation() const { return false; }
  AttributePathParams() = default;
  AttributePathParams(EndpointId e, ClusterId c, AttributeId a)
      : mEndpointId(e), mClusterId(c), mAttributeId(a) {}
};
using ConcreteDataAttributePath = AttributePathParams;
struct ReadPrepareParams {
  AttributePathParams *mpAttributePathParamsList;
  size_t mAttributePathParamsListSize;
  uint16_t mMinIntervalFloorSeconds = 0, mMaxIntervalCeilingSeconds = 0;
  bool mKeepSubscriptions = false;
  explicit ReadPrepareParams(SessionHandle = {}) {}
};
struct InteractionModelEngine {
  static int GetInstance() { return 1; }
};
struct ReadClient {
  enum class InteractionType { Read, Subscribe };
  struct Callback {
    virtual ~Callback() = default;
    virtual void OnReportBegin() {}
    virtual void OnReportEnd() {}
    virtual void OnAttributeData(const ConcreteDataAttributePath &, TLV::TLVReader *,
                                 const StatusIB &) {}
    virtual void OnSubscriptionEstablished(SubscriptionId) {}
    virtual void NotifySubscriptionStillActive(const ReadClient &) {}
    virtual CHIP_ERROR OnResubscriptionNeeded(ReadClient *, CHIP_ERROR) { return CHIP_NO_ERROR; }
    virtual void OnError(CHIP_ERROR) {}
    virtual void OnDone(ReadClient *) = 0;
  };
  Callback &callback;
  ReadPrepareParams params;
  static inline ReadClient *subscription, *read;
  ReadClient(int, Server *, Callback &c, InteractionType) : callback(c) {}
  ~ReadClient() {
    if (subscription == this)
      subscription = nullptr;
    if (read == this)
      read = nullptr;
  }
  CHIP_ERROR SendAutoResubscribeRequest(ScopedNodeId, ReadPrepareParams &&p) {
    assert(p.mKeepSubscriptions);
    params = p;
    subscription = this;
    return CHIP_NO_ERROR;
  }
  CHIP_ERROR SendRequest(ReadPrepareParams &p) {
    params = p;
    read = this;
    return CHIP_NO_ERROR;
  }
};
} // namespace app
} // namespace chip
