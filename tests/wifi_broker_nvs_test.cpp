#include "wifi_broker_nvs.h"
#include "storage_map.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <nvs.h>
#include <vector>

using namespace wifi_broker;
namespace {
struct FakeNvs {
  bool exists = false, wrong_type = false, corrupt_after_write = false;
  bool fail_set_after_persist = false, fail_stats = false;
  esp_err_t open_error = ESP_OK, probe_error = ESP_OK, read_error = ESP_OK;
  esp_err_t set_error = ESP_OK, commit_error = ESP_OK;
  size_t available = 500, opens = 0, closes = 0, sets = 0, commits = 0, live = 0;
  bool wrong_read_size = false;
  std::vector<uint8_t> bytes;
  nvs_open_mode_t mode = NVS_READONLY;
} fake;

void Reset() {
  assert(fake.live == 0 && fake.opens == fake.closes);
  fake = FakeNvs{};
}

// The journal is in the device record range; this fixture is linked with the storage map.
bool JournalPartition(const char *part) { return part && strcmp(part, "devrec") == 0; }

Blob ValidBlob() {
  Record record;
  Blob blob;
  assert(Encode(record, blob));
  return blob;
}
} // namespace

esp_err_t nvs_open_from_partition(const char *part, const char *ns, nvs_open_mode_t mode,
                                  nvs_handle_t *handle) {
  assert(JournalPartition(part) && strcmp(ns, "wifi_broker") == 0);
  assert(fake.live == 0);
  if (fake.open_error != ESP_OK)
    return fake.open_error;
  if (!fake.exists && mode == NVS_READONLY)
    return ESP_ERR_NVS_NOT_FOUND;
  fake.exists = true;
  fake.mode = mode;
  *handle = 42;
  ++fake.opens;
  ++fake.live;
  return ESP_OK;
}
void nvs_close(nvs_handle_t handle) {
  assert(handle == 42 && fake.live == 1);
  --fake.live;
  ++fake.closes;
}
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *data, size_t *size) {
  assert(handle == 42 && fake.live == 1 && strcmp(key, "state") == 0);
  if (!data && fake.probe_error != ESP_OK)
    return fake.probe_error;
  if (data && fake.read_error != ESP_OK) {
    memset(data, 0xab, *size); // Error after partially supplying sensitive bytes.
    return fake.read_error;
  }
  if (fake.wrong_type)
    return ESP_ERR_NVS_TYPE_MISMATCH;
  if (fake.bytes.empty())
    return ESP_ERR_NVS_NOT_FOUND;
  if (data) {
    if (*size < fake.bytes.size())
      return ESP_ERR_NVS_INVALID_LENGTH;
    memcpy(data, fake.bytes.data(), fake.bytes.size());
  }
  *size = fake.bytes.size() - (data && fake.wrong_read_size ? 1 : 0);
  return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t size) {
  assert(handle == 42 && fake.live == 1 && strcmp(key, "state") == 0);
  assert(fake.mode == NVS_READWRITE && size == kBlobSize);
  ++fake.sets;
  if (fake.set_error == ESP_OK || fake.fail_set_after_persist) {
    const uint8_t *p = static_cast<const uint8_t *>(data);
    fake.bytes.assign(p, p + size);
    if (fake.corrupt_after_write)
      fake.bytes[40] ^= 1;
  }
  return fake.set_error;
}
esp_err_t nvs_commit(nvs_handle_t handle) {
  assert(handle == 42 && fake.live == 1 && fake.mode == NVS_READWRITE);
  ++fake.commits;
  return fake.commit_error;
}
esp_err_t nvs_get_stats(const char *part, nvs_stats_t *stats) {
  assert(JournalPartition(part));
  if (fake.fail_stats)
    return ESP_FAIL;
  stats->available_entries = fake.available;
  return ESP_OK;
}

namespace {
void ReadErrors() {
  NvsStorage storage;
  Blob read;
  read.fill(0xab);
  assert(storage.Read(read) == Result::Missing && read == Blob{});
  fake.exists = true;
  assert(storage.Read(read) == Result::Missing);
  fake.open_error = ESP_FAIL;
  assert(storage.Read(read) == Result::StorageError);
  fake.open_error = ESP_OK;
  fake.probe_error = ESP_FAIL;
  assert(storage.Read(read) == Result::StorageError);
  fake.probe_error = ESP_OK;
  fake.wrong_type = true;
  assert(storage.Read(read) == Result::Corrupt);
  fake.wrong_type = false;
  fake.bytes.resize(511);
  assert(storage.Read(read) == Result::Corrupt);
  fake.bytes.resize(513);
  assert(storage.Read(read) == Result::Corrupt);
  Blob expected = ValidBlob();
  fake.bytes.assign(expected.begin(), expected.end());
  fake.read_error = ESP_FAIL;
  assert(storage.Read(read) == Result::StorageError && read == Blob{});
  fake.read_error = ESP_OK;
  fake.wrong_read_size = true;
  assert(storage.Read(read) == Result::StorageError && read == Blob{});
  fake.wrong_read_size = false;
  assert(storage.Read(read) == Result::Ok && read == expected);
  Reset();
}

void WriteErrors() {
  NvsStorage storage;
  Blob expected = ValidBlob();
  assert(storage.Write(Blob{}) == Result::Invalid);
  assert(fake.opens == 0);
  fake.fail_stats = true;
  assert(storage.Write(expected) == Result::StorageError);
  assert(fake.sets == 0);
  fake.fail_stats = false;
  fake.available = NvsStorage::kRequiredAvailableEntries - 1;
  assert(storage.Write(expected) == Result::StorageError && fake.sets == 0);
  fake.available++;
  assert(storage.Write(expected) == Result::Ok);
  assert(fake.sets == 1 && fake.commits == 1);
  assert(fake.opens == 2 && fake.closes == 2);
  fake.open_error = ESP_FAIL;
  assert(storage.Write(expected) == Result::StorageError);
  fake.open_error = ESP_OK;
  for (bool persisted : {false, true}) {
    fake.set_error = ESP_FAIL;
    fake.fail_set_after_persist = persisted;
    size_t commits = fake.commits;
    assert(storage.Write(expected) == Result::StorageError);
    assert(fake.commits == commits);
  }
  fake.set_error = ESP_OK;
  fake.commit_error = ESP_FAIL;
  assert(storage.Write(expected) == Result::StorageError);
  assert(fake.bytes == std::vector<uint8_t>(expected.begin(), expected.end()));
  fake.commit_error = ESP_OK;
  fake.read_error = ESP_FAIL;
  assert(storage.Write(expected) == Result::StorageError);
  fake.read_error = ESP_OK;
  fake.corrupt_after_write = true;
  assert(storage.Write(expected) == Result::StorageError);
  assert(fake.bytes.size() == kBlobSize); // Never erase uncertain evidence.
  Reset();
}

void BrokerWithNvs() {
  NvsStorage storage;
  Broker broker(storage);
  State initial;
  assert(broker.Open(initial) == Result::Ok);
  assert(broker.FinishRecovery(broker.Generation(), initial) == Result::Ok);
  State next;
  next.wifi.ssid_size = 4;
  memcpy(next.wifi.ssid.data(), "test", 4);
  uint64_t generation;
  assert(broker.Prepare(Owner::Matter, next, true, generation) == Result::Ok);
  assert(broker.Applied(Owner::Matter, generation, next) == Result::Ok);
  assert(broker.Associated(Owner::Matter, generation) == Result::Ok);
  assert(broker.IpReady(Owner::Matter, generation) == Result::Ok);
  fake.commit_error = ESP_FAIL; // IDF setter may already have persisted decision.
  assert(broker.DecideCommit(Owner::Matter, generation) == Result::StorageError);
  assert(broker.Blocked() && !broker.CommittedState());
  fake.commit_error = ESP_OK;
  assert(broker.Open(initial) == Result::Ok);
  assert(Equal(*broker.RecoveryTarget(), next));
  assert(broker.FinishRecovery(broker.Generation(), next) == Result::Ok);
  assert(Equal(*broker.CommittedState(), next));
  Reset();
}
} // namespace

int main() {
  ReadErrors();
  WriteErrors();
  BrokerWithNvs();
  puts("wifi_broker_nvs: 3 groups passed (production adapter, fake NVS API)");
}
