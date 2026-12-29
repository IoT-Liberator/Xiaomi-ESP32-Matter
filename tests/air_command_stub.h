#pragma once
// Scripted command, ACL and TLV surfaces. No network, cryptography or packet codec.
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <vector>

using esp_err_t = int;
constexpr int ESP_OK = 0, ESP_ERR_INVALID_ARG = -1, CHIP_NO_ERROR = 0, CHIP_END_OF_TLV = 1;

namespace chip {
using FabricIndex = uint8_t;
using NodeId = uint64_t;
using EndpointId = uint16_t;
constexpr FabricIndex kUndefinedFabricIndex = 0;
namespace TLV {
enum TLVType { kTLVType_Structure, kTLVType_UnsignedInteger, kTLVType_UTF8String };
inline int ContextTag(uint8_t tag) { return tag; }
struct Field {
  int tag;
  uint64_t value;
  TLVType type = kTLVType_UnsignedInteger;
};
struct TLVReader {
  std::vector<Field> fields;
  size_t position = 0;
  TLVType GetType() { return position ? fields.at(position - 1).type : kTLVType_Structure; }
  int GetTag() { return fields.at(position - 1).tag; }
  int EnterContainer(TLVType &outer) {
    outer = GetType();
    return CHIP_NO_ERROR;
  }
  int Next() { return ++position <= fields.size() ? CHIP_NO_ERROR : CHIP_END_OF_TLV; }
  template <class T> int Get(T &out) {
    const auto value = fields.at(position - 1).value;
    if (value > std::numeric_limits<T>::max())
      return -1;
    out = static_cast<T>(value);
    return CHIP_NO_ERROR;
  }
  int ExitContainer(TLVType outer) {
    assert(outer == kTLVType_Structure && position == fields.size() + 1);
    return CHIP_NO_ERROR;
  }
};
} // namespace TLV
namespace Protocols::InteractionModel {
enum class Status {
  Success,
  InvalidCommand,
  UnsupportedAccess,
  NeedsTimedInteraction,
  InvalidInState,
  Failure
};
}
namespace Access {
enum class AuthMode { kCase, kPase };
enum class Privilege { kAdminister };
enum class RequestType { kCommandInvokeRequest };
struct SubjectDescriptor {
  AuthMode authMode = AuthMode::kCase;
  FabricIndex fabricIndex = 2;
};
struct RequestPath {
  uint32_t cluster, endpoint, entityId;
  RequestType requestType;
};
struct AccessControl {
  bool admin = true;
  int Check(SubjectDescriptor, RequestPath path, Privilege privilege) {
    assert(path.cluster == 0xfff2fc00 && path.endpoint == 1 && path.entityId == 10);
    assert(path.requestType == RequestType::kCommandInvokeRequest &&
           privilege == Privilege::kAdminister);
    return admin ? CHIP_NO_ERROR : -1;
  }
};
inline AccessControl &GetAccessControl() {
  static AccessControl acl;
  return acl;
}
} // namespace Access
namespace app {
struct ConcreteCommandPath {
  uint32_t mEndpointId = 1, mClusterId = 0xfff2fc00, mCommandId = 10;
};
struct CommandHandler {
  Access::SubjectDescriptor subject;
  bool timed = true;
  Protocols::InteractionModel::Status status{};
  unsigned responses = 0;
  auto GetSubjectDescriptor() { return subject; }
  bool IsTimedInvoke() { return timed; }
  void AddStatus(ConcreteCommandPath, Protocols::InteractionModel::Status result) {
    ++responses;
    status = result;
  }
};
} // namespace app
} // namespace chip
namespace esp_matter {
using endpoint_t = int;
constexpr int COMMAND_FLAG_ACCEPTED = 1;
namespace cluster {
inline endpoint_t *get(endpoint_t *ep, uint32_t id) { return id == 0xfff2fc00 ? ep : nullptr; }
} // namespace cluster
namespace command {
using Callback = esp_err_t (*)(const chip::app::ConcreteCommandPath &, chip::TLV::TLVReader &,
                               void *);
inline Callback registered;
inline bool create(endpoint_t *ep, uint32_t id, int flags, Callback callback) {
  assert(*ep == 1 && id == 10 && flags == COMMAND_FLAG_ACCEPTED);
  registered = callback;
  return true;
}
} // namespace command
} // namespace esp_matter
