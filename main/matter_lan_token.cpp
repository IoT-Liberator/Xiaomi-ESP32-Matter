#include "matter_lan_token.h"

#include "wifi_broker.h"
#include "wifi_broker_platform.h"

#include <access/AccessControl.h>
#include <app/CommandHandler.h>
#include <cstring>

using namespace chip;
using namespace chip::app;

namespace {
constexpr uint16_t kEndpoint = matter_lan_token::Endpoint;
constexpr uint32_t kCluster = matter_lan_token::Cluster;
constexpr uint32_t kGetOrProvisionLanToken = matter_lan_token::GetOrProvisionLanToken;
constexpr uint32_t kLanTokenResponse = matter_lan_token::LanTokenResponse;

struct TokenResponse final : DataModel::EncodableToTLV {
  explicit TokenResponse(const uint8_t *value) : token(value) {}
  const uint8_t *token;
  CHIP_ERROR EncodeTo(TLV::TLVWriter &writer, TLV::Tag tag) const override {
    TLV::TLVType outer;
    ReturnErrorOnFailure(writer.StartContainer(tag, TLV::kTLVType_Structure, outer));
    ReturnErrorOnFailure(writer.Put(TLV::ContextTag(0), ByteSpan(token, 16)));
    return writer.EndContainer(outer);
  }
};

esp_err_t get_or_provision(const ConcreteCommandPath &path, TLV::TLVReader &reader, void *opaque) {
  auto *handler = static_cast<CommandHandler *>(opaque);
  if (!handler)
    return ESP_ERR_INVALID_ARG;
  if (path.mEndpointId != kEndpoint || path.mClusterId != kCluster ||
      path.mCommandId != kGetOrProvisionLanToken) {
    handler->AddStatus(path, Protocols::InteractionModel::Status::InvalidCommand);
    return ESP_ERR_INVALID_ARG;
  }
  const auto subject = handler->GetSubjectDescriptor();
  Access::RequestPath access;
  access.cluster = kCluster;
  access.endpoint = kEndpoint;
  access.requestType = Access::RequestType::kCommandInvokeRequest;
  access.entityId = kGetOrProvisionLanToken;
  if (subject.authMode != Access::AuthMode::kCase || subject.fabricIndex == kUndefinedFabricIndex ||
      Access::GetAccessControl().Check(subject, access, Access::Privilege::kAdminister) !=
          CHIP_NO_ERROR) {
    handler->AddStatus(path, Protocols::InteractionModel::Status::UnsupportedAccess);
    return ESP_ERR_INVALID_STATE;
  }
  if (!handler->IsTimedInvoke()) {
    handler->AddStatus(path, Protocols::InteractionModel::Status::NeedsTimedInteraction);
    return ESP_ERR_INVALID_STATE;
  }
  TLV::TLVType outer;
  if (reader.GetType() != TLV::kTLVType_Structure ||
      reader.EnterContainer(outer) != CHIP_NO_ERROR || reader.Next() != CHIP_END_OF_TLV ||
      reader.ExitContainer(outer) != CHIP_NO_ERROR) {
    handler->AddStatus(path, Protocols::InteractionModel::Status::InvalidCommand);
    return ESP_ERR_INVALID_ARG;
  }
  uint8_t token[16]{};
  if (!wifi_broker_get_or_provision_lan_token(token)) {
    wifi_broker::Wipe(token, sizeof(token));
    handler->AddStatus(path, Protocols::InteractionModel::Status::Failure);
    return ESP_FAIL;
  }
  handler->AddResponse(path, kLanTokenResponse, TokenResponse(token));
  wifi_broker::Wipe(token, sizeof(token));
  return ESP_OK;
}
} // namespace

bool matter_lan_token_init(esp_matter::endpoint_t *endpoint) {
  if (!endpoint || esp_matter::endpoint::get_id(endpoint) != kEndpoint)
    return false;
  auto *cluster = esp_matter::cluster::get(endpoint, kCluster);
  if (!cluster) {
    cluster = esp_matter::cluster::create(endpoint, kCluster, esp_matter::CLUSTER_FLAG_SERVER);
    if (!cluster)
      return false;
    esp_matter::cluster::global::attribute::create_feature_map(cluster, 0);
    esp_matter::cluster::global::attribute::create_cluster_revision(cluster, 1);
  }
  return esp_matter::command::create(cluster, kGetOrProvisionLanToken,
                                     esp_matter::COMMAND_FLAG_ACCEPTED, get_or_provision) &&
         esp_matter::command::create(cluster, kLanTokenResponse, esp_matter::COMMAND_FLAG_GENERATED,
                                     nullptr);
}
