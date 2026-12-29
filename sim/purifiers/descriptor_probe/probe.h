#pragma once
// For the simulator's temporary build only. Called on the CHIP task after initialization.
#include "vendor_contract.h"
#include <app/GlobalAttributes.h>
#include <app/InteractionModelEngine.h>
#include <app/MessageDef/AttributeReportIBs.h>
#include <esp_rom_sys.h>

namespace descriptor_probe {
using namespace chip;
using namespace chip::app;

static bool read(DataModel::Provider &provider, const ConcreteAttributePath &path) {
  static uint8_t bytes[480];
  TLV::TLVWriter writer;
  writer.Init(bytes);
  AttributeReportIBs::Builder reports;
  if (reports.Init(&writer) != CHIP_NO_ERROR)
    return false;
  Access::SubjectDescriptor subject;
  DataModel::ReadAttributeRequest request(path, subject);
  AttributeValueEncoder encoder(reports, subject, path, 0);
  // CHIP derives global lists from the provider's metadata.
  auto status = IsSupportedGlobalAttributeNotInMetadata(path.mAttributeId)
                    ? ReadGlobalAttributeFromMetadata(&provider, path, encoder)
                    : provider.ReadAttribute(request, encoder);
  if (!status.IsSuccess() || reports.EndOfAttributeReportIBs() != CHIP_NO_ERROR ||
      writer.Finalize() != CHIP_NO_ERROR)
    return false;

  static char text[sizeof(bytes) * 2 + 1];
  constexpr char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < writer.GetLengthWritten(); ++i) {
    text[2 * i] = digits[bytes[i] >> 4];
    text[2 * i + 1] = digits[bytes[i] & 15];
  }
  text[2 * writer.GetLengthWritten()] = 0;
  esp_rom_printf("TOPO %s\n", text);
  return true;
}

inline void snapshot() {
  auto *provider = InteractionModelEngine::GetInstance()->GetDataModelProvider();
  for (auto ep : provider->EndpointsIgnoreError()) {
    auto emit = [&](ClusterId cluster, AttributeId id) {
      if (!read(*provider, {ep.id, cluster, id}))
        esp_rom_printf("TOPO_ERR %u %u %u\n", unsigned(ep.id), unsigned(cluster), unsigned(id));
    };
    for (AttributeId id = 0; id < 4; ++id)
      emit(0x001d, id); // DeviceTypeList, ServerList, ClientList and PartsList
    for (auto entry : provider->ServerClustersIgnoreError(ep.id)) {
      auto id = entry.clusterId;
      switch (id) {
      case 0x0028: // Basic Information
        emit(id, 9);
        emit(id, 10);
        break;
      case 0xfff2fc01: // Public Operating Profiles wire contract, independent of server constants.
        for (AttributeId attr = 0; attr <= 7; ++attr)
          emit(id, attr);
        emit(id, 0x0010); // ParticleResponse
        emit(id, 0x0020); // ContextRules
        emit(id, 0x0021); // StartUpContext
        emit(id, 0xfffc); // FeatureMap
        emit(id, 0xfffd); // ClusterRevision
        emit(id, 0xfff8); // GeneratedCommandList
        [[fallthrough]];
      case vendor_contract::Cluster:
        emit(id, Clusters::Globals::Attributes::AttributeList::Id);
        emit(id, Clusters::Globals::Attributes::AcceptedCommandList::Id);
        break;
      case 0x042a:   // PM2.5
      case 0x042c:   // PM1
      case 0x042d:   // PM10
      case 0x042e:   // TVOC
      case 0x040d:   // CO2
        emit(id, 8); // MeasurementUnit
        [[fallthrough]];
      case 0x0402: // Temperature
      case 0x0405: // Relative humidity
      case 0x005b: // Air Quality
      case 0x0050: // Mode Select description
        emit(id, 0);
        break;
      }
    }
  }
  esp_rom_printf("TOPO_END\n");
}
} // namespace descriptor_probe
