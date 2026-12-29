// Retain the safe-mode supervisor around the new server and its published metadata.
#include "matter_autocurve.h"
#include "operating_commands.h"
#include "operating_values.h"
#include "purifier_endpoints.h"
#include <app-common/zap-generated/cluster-objects.h>
#include <app/AttributeValueEncoder.h>
#include <app/InteractionModelEngine.h>
#include <app/MessageDef/AttributeReportIBs.h>
#include <app/MessageDef/ReportDataMessage.h>
#include <app/data-model/Decode.h>
#include <cinttypes>
#include <esp_log.h>
#include <lib/support/ReadOnlyBuffer.h>

using namespace chip::app;
using namespace chip::app::Clusters;

namespace esp_matter {
// tools/sdk-patches/start-result.patch: whether Server::Init and the start of every endpoint
// succeeded. esp_matter::start returns ESP_OK either way.
esp_err_t chip_init_result();
} // namespace esp_matter

namespace matter_autocurve {
namespace {
const char *TAG = "autocurve";
constexpr chip::AttributeId kGlobals[] = {
    Globals::Attributes::GeneratedCommandList::Id, Globals::Attributes::AcceptedCommandList::Id,
    Globals::Attributes::AttributeList::Id, Globals::Attributes::FeatureMap::Id,
    Globals::Attributes::ClusterRevision::Id};

// One attribute as a client reads it. `data` is left on its value, inside `buffer`.
bool read(DataModel::Provider &provider, const ConcreteAttributePath &path, uint8_t *buffer,
          size_t size, chip::TLV::TLVReader &data) {
  chip::TLV::TLVWriter writer;
  writer.Init(buffer, size);
  chip::TLV::TLVType outer;
  AttributeReportIBs::Builder builder;
  if (writer.StartContainer(chip::TLV::AnonymousTag(), chip::TLV::kTLVType_Structure, outer) !=
          CHIP_NO_ERROR ||
      builder.Init(&writer, chip::to_underlying(ReportDataMessage::Tag::kAttributeReportIBs)) !=
          CHIP_NO_ERROR)
    return false;
  chip::Access::SubjectDescriptor subject; // the provider does not check access; the engine does
  DataModel::ReadAttributeRequest request(path, subject);
  AttributeValueEncoder encoder(builder, subject, path, 0);
  if (!provider.ReadAttribute(request, encoder).IsSuccess() ||
      builder.EndOfAttributeReportIBs() != CHIP_NO_ERROR ||
      writer.EndContainer(outer) != CHIP_NO_ERROR || writer.Finalize() != CHIP_NO_ERROR)
    return false;
  chip::TLV::TLVReader reader;
  reader.Init(buffer, writer.GetLengthWritten());
  chip::TLV::TLVType report, reports;
  AttributeReportIB::Parser item;
  AttributeDataIB::Parser value;
  return reader.Next() == CHIP_NO_ERROR && reader.EnterContainer(report) == CHIP_NO_ERROR &&
         reader.Next() == CHIP_NO_ERROR && reader.EnterContainer(reports) == CHIP_NO_ERROR &&
         reader.Next() == CHIP_NO_ERROR && item.Init(reader) == CHIP_NO_ERROR &&
         item.GetAttributeData(&value) == CHIP_NO_ERROR && value.GetData(&data) == CHIP_NO_ERROR;
}

template <typename Entry, typename Match> bool contains(const Entry &entries, Match match) {
  for (const auto &entry : entries)
    if (match(entry))
      return true;
  return false;
}

bool cluster_ok(DataModel::Provider &provider) {
  namespace op = operating_profiles;
  ConcreteClusterPath path(PURIFIER_EP_CONTROL, op::ClusterId);
  chip::ReadOnlyBufferBuilder<DataModel::AttributeEntry> attributes;
  chip::ReadOnlyBufferBuilder<DataModel::AcceptedCommandEntry> commands;
  if (provider.Attributes(path, attributes) != CHIP_NO_ERROR ||
      provider.AcceptedCommands(path, commands) != CHIP_NO_ERROR)
    return false;
  auto have = attributes.TakeBuffer();
  auto accepted = commands.TakeBuffer();
  auto has_attribute = [&](chip::AttributeId id) {
    return contains(have, [id](const DataModel::AttributeEntry &e) { return e.attributeId == id; });
  };
  for (chip::AttributeId id : kGlobals)
    if (!has_attribute(id))
      return false;
  for (uint8_t id : op::Attributes)
    if (!has_attribute(id))
      return false;
  for (uint32_t id = 0; id <= op::commands::SetStartUpContext; ++id)
    if (!contains(accepted, [id](const DataModel::AcceptedCommandEntry &e) {
          return e.commandId == id && e.GetInvokePrivilege() == chip::Access::Privilege::kManage;
        }))
      return false;
  uint8_t buffer[64];
  chip::TLV::TLVReader data;
  uint32_t features;
  return read(provider,
              ConcreteAttributePath(PURIFIER_EP_CONTROL, op::ClusterId,
                                    Globals::Attributes::FeatureMap::Id),
              buffer, sizeof(buffer), data) &&
         DataModel::Decode(data, features) == CHIP_NO_ERROR && features == op::FeatureMap;
}

} // namespace

bool composition_ok() {
  if (esp_matter::chip_init_result() != ESP_OK) {
    ESP_LOGE(TAG, "Server or endpoint not started");
    return false;
  }
  chip::DeviceLayer::PlatformMgr().LockChipStack();
  DataModel::Provider *provider = InteractionModelEngine::GetInstance()->GetDataModelProvider();
  bool ok = provider && cluster_ok(*provider);
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  return ok;
}
} // namespace matter_autocurve
