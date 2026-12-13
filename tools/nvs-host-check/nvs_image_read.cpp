// Opens an NVS image with the NVS implementation of the pinned ESP-IDF, on the host, and prints
// the Xiaomi enrollment record it holds: the check of tools/dev-enrollment.py, whose image is
// written by that tool's own code. Then stores a value of the size of the Wi-Fi journal, to show
// that the firmware can go on using the range. Usage: nvs_image_read IMAGE
#include "memory_partition.hpp"
#include <cinttypes>
#include <cstdio>
#include <vector>

static void hex(const char *name, const uint8_t *data, size_t size) {
  printf("\"%s\":\"", name);
  for (size_t i = 0; i < size; ++i)
    printf("%02x", data[i]);
  printf("\",");
}

int main(int argc, char **argv) {
  if (argc != 2)
    return 2;
  FILE *file = fopen(argv[1], "rb");
  if (!file)
    return 2;
  std::vector<uint8_t> image(64 * 4096 + 1);
  size_t size = fread(image.data(), 1, image.size(), file);
  fclose(file);
  if (!size || size % 4096 || size > 64 * 4096)
    return 2;
  MemoryPartition partition(size / 4096);
  if (partition.write(0, image.data(), size) != ESP_OK)
    return 3;
  nvs::Storage storage(&partition);
  uint8_t ns = 0;
  if (storage.init(0, size / 4096) != ESP_OK)
    return 4;
  if (storage.createOrOpenNamespace("xiaomi", false, ns) != ESP_OK)
    return 5;
  uint64_t did = 0, uid = 0;
  uint8_t token[16], mac[6], cloud = 0;
  if (storage.readItem(ns, nvs::ItemType::U64, "did", &did, sizeof(did)) != ESP_OK ||
      storage.readItem(ns, nvs::ItemType::BLOB, "lan_token", token, sizeof(token)) != ESP_OK ||
      storage.readItem(ns, nvs::ItemType::BLOB, "mac", mac, sizeof(mac)) != ESP_OK)
    return 6;
  bool has_cloud = storage.readItem(ns, nvs::ItemType::U8, "cloud_enabled", &cloud, 1) == ESP_OK;
  bool has_uid =
      storage.readItem(ns, nvs::ItemType::U64, "account_uid", &uid, sizeof(uid)) == ESP_OK;
  uint16_t region = 0;
  bool has_region =
      storage.readItem(ns, nvs::ItemType::U16, "region", &region, sizeof(region)) == ESP_OK;
  nvs_stats_t stats{};
  storage.fillStats(stats);
  uint8_t other = 0;
  std::vector<uint8_t> journal(512, 0x5a);
  bool usable = storage.createOrOpenNamespace("wifi_broker", true, other) == ESP_OK &&
                storage.writeItem(other, nvs::ItemType::BLOB, "state", journal.data(),
                                  journal.size(), false) == ESP_OK;
  printf("{\"did\":%" PRIu64 ",", did);
  hex("lan_token", token, sizeof(token));
  hex("mac", mac, sizeof(mac));
  if (has_cloud)
    printf("\"cloud_enabled\":%u,", cloud);
  if (has_uid)
    printf("\"account_uid\":%" PRIu64 ",", uid);
  if (has_region)
    printf("\"region\":\"%c%c\",", region & 0xff, region >> 8);
  printf("\"used_entries\":%u,\"namespaces\":%u,\"usable\":%s}\n", (unsigned)stats.used_entries,
         (unsigned)stats.namespace_count, usable ? "true" : "false");
  return 0;
}
