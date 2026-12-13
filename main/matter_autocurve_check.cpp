// The check after esp_matter::start (docs/AUTO_CURVE.md, "Safe mode"): the server and every
// endpoint started, and endpoints 6 to 12 show a client exactly the composition of
// matter_autocurve_composition.h, read through the data model provider the server uses.
#include "matter_autocurve.h"
#include "matter_autocurve_composition.h"
extern "C" {
#include "autocurve_matter.h"
}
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

bool cluster_ok(DataModel::Provider &provider, chip::EndpointId ep, const Cluster &want) {
  ConcreteClusterPath path(ep, want.id);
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
  for (const uint32_t *id = want.attributes; *id != kEnd; ++id)
    if (!has_attribute(*id))
      return false;
  for (const uint32_t *id = want.commands; *id != kEnd; ++id)
    if (!contains(accepted,
                  [id](const DataModel::AcceptedCommandEntry &e) { return e.commandId == *id; }))
      return false;
  uint8_t buffer[64];
  chip::TLV::TLVReader data;
  uint32_t features;
  return read(provider, ConcreteAttributePath(ep, want.id, Globals::Attributes::FeatureMap::Id),
              buffer, sizeof(buffer), data) &&
         DataModel::Decode(data, features) == CHIP_NO_ERROR && features == want.features;
}

// TagList: the endpoint's one tag, as autocurve_matter.c names it.
bool tag_ok(DataModel::Provider &provider, chip::EndpointId ep) {
  uint8_t buffer[128];
  chip::TLV::TLVReader data;
  Descriptor::Attributes::TagList::TypeInfo::DecodableType tags;
  if (!read(provider,
            ConcreteAttributePath(ep, Descriptor::Id, Descriptor::Attributes::TagList::Id), buffer,
            sizeof(buffer), data) ||
      DataModel::Decode(data, tags) != CHIP_NO_ERROR)
    return false;
  const auto label = chip::CharSpan::fromCharString(autocurve_tag_label(ep));
  unsigned count = 0;
  bool match = false;
  auto it = tags.begin();
  while (it.Next()) {
    const auto &tag = it.GetValue();
    match = tag.mfgCode.IsNull() && tag.namespaceID == AUTOCURVE_TAG_NAMESPACE &&
            tag.tag == autocurve_tag_number(ep) && tag.label.HasValue() &&
            !tag.label.Value().IsNull() && tag.label.Value().Value().data_equal(label);
    ++count;
  }
  return it.GetStatus() == CHIP_NO_ERROR && count == 1 && match;
}

template <size_t N>
bool endpoint_ok(DataModel::Provider &provider, chip::EndpointId ep, const DeviceType &type,
                 const Cluster (&want)[N]) {
  chip::ReadOnlyBufferBuilder<DataModel::DeviceTypeEntry> types;
  chip::ReadOnlyBufferBuilder<DataModel::ServerClusterEntry> clusters;
  if (provider.DeviceTypes(ep, types) != CHIP_NO_ERROR ||
      provider.ServerClusters(ep, clusters) != CHIP_NO_ERROR)
    return false;
  auto device_types = types.TakeBuffer();
  auto servers = clusters.TakeBuffer();
  if (device_types.size() != 1 || device_types[0].deviceTypeId != type.id ||
      device_types[0].deviceTypeRevision != type.revision || servers.size() != N)
    return false;
  for (const Cluster &cluster : want)
    if (!contains(
            servers,
            [&](const DataModel::ServerClusterEntry &e) { return e.clusterId == cluster.id; }) ||
        !cluster_ok(provider, ep, cluster)) {
      ESP_LOGE(TAG, "EP %u: cluster 0x%04" PRIX32 " changed", ep, cluster.id);
      return false;
    }
  return tag_ok(provider, ep);
}
} // namespace

bool composition_ok() {
  if (esp_matter::chip_init_result() != ESP_OK) {
    ESP_LOGE(TAG, "Server or endpoint not started");
    return false;
  }
  chip::DeviceLayer::PlatformMgr().LockChipStack();
  DataModel::Provider *provider = InteractionModelEngine::GetInstance()->GetDataModelProvider();
  bool ok = provider != nullptr;
  chip::ReadOnlyBufferBuilder<DataModel::EndpointEntry> endpoints;
  ok = ok && provider->Endpoints(endpoints) == CHIP_NO_ERROR;
  auto list = endpoints.TakeBuffer();
  for (chip::EndpointId ep = AUTOCURVE_EP_FIRST; ok && ep <= AUTOCURVE_EP_LAST; ++ep) {
    autocurve_context_t which;
    ok = contains(list, [ep](const DataModel::EndpointEntry &e) { return e.id == ep; }) &&
         (autocurve_selector_at(ep) != AUTOCURVE_SEL_NONE
              ? endpoint_ok(*provider, ep, kSelectorDevice, kSelectorClusters)
              : autocurve_switch_at(ep, &which) &&
                    endpoint_ok(*provider, ep, kSwitchDevice, kSwitchClusters));
    if (!ok)
      ESP_LOGE(TAG, "EP %u changed", ep);
  }
  chip::DeviceLayer::PlatformMgr().UnlockChipStack();
  return ok;
}
} // namespace matter_autocurve
