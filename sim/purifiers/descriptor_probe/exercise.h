#pragma once
// Simulator only. Direct provider calls bypass network and ACL processing.
#include "probe.h"

namespace descriptor_probe {
constexpr ClusterId Profiles = 0xfff2fc01;

static void settings(DataModel::Provider &provider) {
  for (AttributeId id : {1u, 2u, 3u, 16u, 32u, 33u})
    if (!read(provider, {1, Profiles, id}))
      esp_rom_printf("TOPO_ERR %u\n", unsigned(id));
  esp_rom_printf("TOPO_END\n");
}

// Each row holds the command, group flag, payload size and anonymous TLV structure.
template <size_t Rows, size_t Width> void exercise(const uint8_t (&vectors)[Rows][Width]) {
  auto &provider = *InteractionModelEngine::GetInstance()->GetDataModelProvider();
  ReadOnlyBufferBuilder<DataModel::AcceptedCommandEntry> commands;
  if (provider.AcceptedCommands({1, Profiles}, commands) != CHIP_NO_ERROR)
    return;
  unsigned managed = 0;
  for (auto &entry : commands.TakeBuffer())
    if (entry.commandId < 5 && entry.GetInvokePrivilege() == Access::Privilege::kManage)
      managed |= 1u << entry.commandId;
  esp_rom_printf("OPManage %u\n", managed);
  settings(provider);
  for (const auto &row : vectors) {
    TLV::TLVReader reader;
    reader.Init(row + 3, row[2]);
    if (reader.Next() != CHIP_NO_ERROR)
      return;
    Access::SubjectDescriptor subject;
    subject.fabricIndex = 1;
    subject.authMode = row[1] ? Access::AuthMode::kGroup : Access::AuthMode::kCase;
    subject.subject = 2;
    DataModel::InvokeRequest request({1, Profiles, row[0]}, subject);
    auto reply = provider.InvokeCommand(request, reader, nullptr);
    esp_rom_printf("OPInvoke %u %u %u\n", unsigned(row[0]), unsigned(row[1]),
                   reply ? unsigned(reply->GetStatusCode().GetStatus()) : 256);
    settings(provider);
  }
}
} // namespace descriptor_probe
