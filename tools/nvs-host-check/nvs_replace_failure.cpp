// What the NVS implementation of the pinned ESP-IDF does when the replacement of a blob fails
// for lack of space (docs/STORAGE_MAP.md, "When Matter's storage is full"). Two findings are
// pinned here, on a three-page partition:
//
//  1. Store full to the last entry: the replacement fails with ESP_ERR_NVS_NOT_ENOUGH_SPACE and
//     the OLD value can still be read. ESP-IDF 5.5 lost it here: Storage::writeMultiPageBlob()
//     cleaned up the chunk it had already written by chunk numbers counted from zero, which
//     were the old version's. ESP-IDF 6 keeps it.
//  2. With room for the new value beside the old one, the replacement succeeds. The firmware
//     only commits a fabric with such room (main/matter_storage_guard.h).
//
// Exit status 0 when both hold. A different result means the pinned ESP-IDF changed its
// behaviour: read the new code and correct the document, then this program.
#include "memory_partition.hpp"
#include <cstdio>

namespace {
const size_t kOldBytes = 64, kNewBytes = 800;

// Page A: full. Page B: the blob, then integers up to `free_tail` unwritten entries. Page C: the
// page NVS keeps free. Returns false when the layout could not be written.
bool Fill(nvs::Storage &storage, uint8_t &ns, size_t free_tail) {
  if (storage.init(0, 3) != ESP_OK || storage.createOrOpenNamespace("model", true, ns) != ESP_OK)
    return false;
  uint32_t number = 7;
  char key[16];
  for (int i = 0; i < 125; ++i) { // with the namespace entry: 126 live entries
    snprintf(key, sizeof(key), "a%d", i);
    if (storage.writeItem(ns, nvs::ItemType::U32, key, &number, sizeof(number), false) != ESP_OK)
      return false;
  }
  std::vector<uint8_t> old(kOldBytes, 0x11); // chunk header, two data entries, index: 4 entries
  if (storage.writeItem(ns, nvs::ItemType::BLOB, "blob", old.data(), old.size(), false) != ESP_OK)
    return false;
  for (size_t i = 0; i + 4 + free_tail < 126; ++i) {
    snprintf(key, sizeof(key), "b%u", static_cast<unsigned>(i));
    if (storage.writeItem(ns, nvs::ItemType::U32, key, &number, sizeof(number), false) != ESP_OK)
      return false;
  }
  return true;
}

struct Outcome {
  size_t available;
  esp_err_t write, read;
  uint8_t first;
};
Outcome Replace(size_t free_tail, size_t read_bytes) {
  MemoryPartition partition(3);
  nvs::Storage storage(&partition);
  uint8_t ns = 0;
  Outcome outcome{0, ESP_FAIL, ESP_FAIL, 0};
  if (!Fill(storage, ns, free_tail))
    return outcome;
  nvs_stats_t stats{};
  storage.fillStats(stats);
  outcome.available = stats.available_entries;
  std::vector<uint8_t> fresh(kNewBytes, 0x22), out(kNewBytes, 0);
  if (storage.readItem(ns, nvs::ItemType::BLOB, "blob", out.data(), kOldBytes) != ESP_OK ||
      out[0] != 0x11)
    return outcome; // the old value must be readable before the attempt
  out[0] = 0;
  outcome.write =
      storage.writeItem(ns, nvs::ItemType::BLOB, "blob", fresh.data(), fresh.size(), false);
  outcome.read = storage.readItem(ns, nvs::ItemType::BLOB, "blob", out.data(), read_bytes);
  outcome.first = out[0];
  return outcome;
}
} // namespace

int main() {
  // 14 unwritten entries: a first chunk of the new value fits them exactly, the rest finds no page.
  Outcome full = Replace(14, kOldBytes);
  // 40 unwritten entries: the new value fits beside the old one.
  Outcome roomy = Replace(40, kNewBytes);
  printf("{\"full\": {\"available\": %zu, \"write\": %d, \"read_old\": %d}, "
         "\"roomy\": {\"available\": %zu, \"write\": %d, \"read_new\": %d}}\n",
         full.available, full.write, full.read, roomy.available, roomy.write, roomy.read);
  // ESP-IDF 6 keeps the old value when the replacement finds no room; ESP-IDF 5.5 lost it.
  bool old_value_kept =
      full.write == ESP_ERR_NVS_NOT_ENOUGH_SPACE && full.read == ESP_OK && full.first == 0x11;
  bool replaced = roomy.write == ESP_OK && roomy.read == ESP_OK && roomy.first == 0x22;
  if (!old_value_kept)
    fprintf(stderr, "A failed blob replacement no longer keeps the old value: the pinned ESP-IDF "
                    "changed; correct docs/STORAGE_MAP.md\n");
  if (!replaced)
    fprintf(stderr, "A blob replacement with room for both copies failed\n");
  return old_value_kept && replaced ? 0 : 1;
}
