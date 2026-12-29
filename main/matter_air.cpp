#include "matter_air.h"
#include "air_action.h"
#include "matter_binding.h"
#include "purifier_endpoints.h"
#include "vendor_contract.h"
#include <access/AccessControl.h>
#include <app/CommandHandler.h>

namespace {
using namespace chip;
using namespace chip::app;
using Protocols::InteractionModel::Status;

template <class T> bool field(TLV::TLVReader &r, uint8_t tag, T &out) {
  return r.Next() == CHIP_NO_ERROR && r.GetTag() == TLV::ContextTag(tag) &&
         r.GetType() == TLV::kTLVType_UnsignedInteger && r.Get(out) == CHIP_NO_ERROR;
}

Status invoke(CommandHandler &handler, const ConcreteCommandPath &path, TLV::TLVReader &r) {
  if (path.mEndpointId != PURIFIER_EP_CONTROL || path.mClusterId != vendor_contract::Cluster ||
      path.mCommandId != vendor_contract::Command::CooperativeAir)
    return Status::InvalidCommand;
  const auto subject = handler.GetSubjectDescriptor();
  Access::RequestPath access;
  access.cluster = path.mClusterId;
  access.endpoint = path.mEndpointId;
  access.requestType = Access::RequestType::kCommandInvokeRequest;
  access.entityId = path.mCommandId;
  if (subject.authMode != Access::AuthMode::kCase || subject.fabricIndex == kUndefinedFabricIndex ||
      Access::GetAccessControl().Check(subject, access, Access::Privilege::kAdminister) !=
          CHIP_NO_ERROR)
    return Status::UnsupportedAccess;
  if (!handler.IsTimedInvoke())
    return Status::NeedsTimedInteraction;
  TLV::TLVType outer;
  air_action::Request request{};
  if (r.GetType() != TLV::kTLVType_Structure || r.EnterContainer(outer) != CHIP_NO_ERROR ||
      !field(r, 0, request.action) || request.action > air_action::Participate ||
      (request.action == air_action::Show &&
       (!field(r, 1, request.node) || !field(r, 2, request.endpoint))) ||
      r.Next() != CHIP_END_OF_TLV || r.ExitContainer(outer) != CHIP_NO_ERROR)
    return Status::InvalidCommand;
  if (air_bridge_mode() != AIR_COOPERATIVE)
    return Status::InvalidInState;
  return air_action::dispatch(request, subject.fabricIndex, matter_binding_slot) ? Status::Success
                                                                                 : Status::Failure;
}

esp_err_t command(const ConcreteCommandPath &path, TLV::TLVReader &reader, void *opaque) {
  auto *handler = static_cast<CommandHandler *>(opaque);
  if (!handler)
    return ESP_ERR_INVALID_ARG;
  handler->AddStatus(path, invoke(*handler, path, reader));
  return ESP_OK;
}
} // namespace

bool matter_air_init(esp_matter::endpoint_t *ep) {
  auto *cluster = esp_matter::cluster::get(ep, vendor_contract::Cluster);
  return cluster && esp_matter::command::create(cluster, vendor_contract::Command::CooperativeAir,
                                                esp_matter::COMMAND_FLAG_ACCEPTED, command);
}
