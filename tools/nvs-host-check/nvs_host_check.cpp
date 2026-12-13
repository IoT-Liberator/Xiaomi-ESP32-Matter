// Replays synthetic values through the NVS implementation of the pinned ESP-IDF, on the host,
// over a partition held in memory. tools/nvs-host-check.sh compiles this file with the
// library's own page, page manager and storage sources; tools/nvs_sizing.py supplies the values
// and compares the result with its model.
//
// Input (stdin): "pages N", "rounds R", then one "int", "str SIZE" or "blob SIZE" per line.
// Output: one JSON object. Every value is written once; then, R times over, every value is
// rewritten with new content in a shuffled order, the way an update replaces a record.
#include "memory_partition.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace {
struct Value {
  std::string kind;
  size_t size;
};

uint32_t seed = 12345;
uint32_t Next() {
  seed = seed * 1664525u + 1013904223u;
  return seed >> 8;
}

esp_err_t Write(nvs::Storage &storage, uint8_t ns, size_t index, const Value &value,
                uint32_t revision) {
  char key[16];
  snprintf(key, sizeof(key), "k%u", static_cast<unsigned>(index));
  if (value.kind == "int") {
    uint32_t number = revision * 1000003u + static_cast<uint32_t>(index);
    return storage.writeItem(ns, nvs::ItemType::U32, key, &number, sizeof(number), false);
  }
  std::vector<uint8_t> data(value.size + 1);
  for (size_t i = 0; i < value.size; ++i)
    data[i] = static_cast<uint8_t>('a' + (revision + index + i) % 23);
  data[value.size] = 0;
  if (value.kind == "str")
    return storage.writeItem(ns, nvs::ItemType::SZ, key, data.data(), value.size + 1, false);
  return storage.writeItem(ns, nvs::ItemType::BLOB, key, data.data(), value.size, false);
}
} // namespace

int main() {
  unsigned pages = 0, rounds = 0;
  std::vector<Value> values;
  char word[16];
  while (scanf("%15s", word) == 1) {
    unsigned number = 0;
    std::string kind = word;
    if (kind != "int" && scanf("%u", &number) != 1)
      return 2;
    if (kind == "pages")
      pages = number;
    else if (kind == "rounds")
      rounds = number;
    else if (kind == "int" || kind == "str" || kind == "blob")
      values.push_back({kind, number});
    else
      return 2;
  }
  if (pages < 2 || pages > 64 || values.empty())
    return 2;
  MemoryPartition partition(pages);
  nvs::Storage storage(&partition);
  uint8_t ns = 0;
  if (storage.init(0, pages) != ESP_OK ||
      storage.createOrOpenNamespace("model", true, ns) != ESP_OK)
    return 3;
  long fill_failed = -1, churn_failed = -1;
  esp_err_t error = ESP_OK;
  for (size_t i = 0; i < values.size() && fill_failed < 0; ++i)
    if ((error = Write(storage, ns, i, values[i], 0)) != ESP_OK)
      fill_failed = static_cast<long>(i);
  nvs_stats_t filled{};
  storage.fillStats(filled);
  size_t pages_after_fill = partition.PagesInUse();
  unsigned completed = 0;
  for (unsigned round = 1; round <= rounds && fill_failed < 0 && churn_failed < 0; ++round) {
    std::vector<size_t> order(values.size());
    for (size_t i = 0; i < order.size(); ++i)
      order[i] = i;
    for (size_t i = order.size(); i > 1; --i)
      std::swap(order[i - 1], order[Next() % i]);
    for (size_t i : order)
      if ((error = Write(storage, ns, i, values[i], round)) != ESP_OK) {
        churn_failed = static_cast<long>(i);
        break;
      }
    completed += churn_failed < 0;
  }
  nvs_stats_t final_stats{};
  storage.fillStats(final_stats);
  // Every value must still read back as its last revision would have been written: check sizes.
  size_t unreadable = 0;
  for (size_t i = 0; i < values.size() && fill_failed < 0; ++i) {
    char key[16];
    snprintf(key, sizeof(key), "k%u", static_cast<unsigned>(i));
    size_t size = 0;
    nvs::ItemType type = values[i].kind == "int"   ? nvs::ItemType::U32
                         : values[i].kind == "str" ? nvs::ItemType::SZ
                                                   : nvs::ItemType::BLOB_IDX;
    size_t expected = values[i].kind == "int" ? 4 : values[i].size + (values[i].kind == "str");
    if (values[i].kind == "int") {
      uint32_t number;
      unreadable += storage.readItem(ns, type, key, &number, sizeof(number)) != ESP_OK;
    } else if (values[i].kind == "str") {
      unreadable += storage.getItemDataSize(ns, type, key, size) != ESP_OK || size != expected;
    } else {
      unreadable +=
          storage.getItemDataSize(ns, nvs::ItemType::BLOB, key, size) != ESP_OK || size != expected;
    }
  }
  printf("{\"pages\": %u, \"values\": %zu, \"fill_failed_at\": %ld, \"used_entries\": %zu, "
         "\"pages_after_fill\": %zu, \"rounds_completed\": %u, \"churn_failed_at\": %ld, "
         "\"last_error\": %d, \"used_entries_after_churn\": %zu, \"unreadable\": %zu, \"erases\": "
         "%zu}\n",
         pages, values.size(), fill_failed, filled.used_entries, pages_after_fill, completed,
         churn_failed, error, final_stats.used_entries, unreadable, partition.mErases);
  return 0;
}
