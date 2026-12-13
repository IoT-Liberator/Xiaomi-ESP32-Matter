// The gate in front of Matter's NVS partition (main/matter_store_gate.c), run on the host over
// the NVS implementation of the pinned ESP-IDF. tools/nvs-host-check.sh links this file with the
// firmware's own gate, rule and guard sources and with the library's page, page manager and
// storage sources, as the firmware compiles them: unmodified but for the one correction of
// tools/nvs_page_fix.cmake in the page. The C interface of nvs_flash, which the linker redirects to
// the gate in the firmware, is provided here on top of nvs::Storage: a caller below uses the
// __wrap_ functions the way connectedhomeip and esp-matter use nvs_set_blob and its relatives.
//
// The writers are modelled on the pinned sources: the same keys (hashed where connectedhomeip
// hashes them), the same order of writes inside an operation, sizes at the bounds named in
// tools/nvs_sizing.py. What is checked (docs/STORAGE_MAP.md, "The Matter store never runs out
// of space"):
//   - a write the gate lets through is never refused by NVS, and one it refuses left NVS alone;
//   - once the first record of an operation is admitted, its later records are too;
//   - at the point where everything refusable is refused, every must-succeed family can still
//     be written to its maximum, a fabric can be updated if the rule said so, and removed;
//   - the old value of a blob survives a refused replacement;
//   - power lost at any flash operation near that point leaves a store that opens, on which
//     the start-up writes of the stack succeed and the floor is still available;
//   - separately, power lost at any instant of a blob replacement leaves the old or the new value
//     (ReplacementWindow below). Built with -DNVS_PAGE_AS_PINNED over the uncorrected page, this
//     program only characterizes the defect of the pinned NVS that the correction closes: exactly
//     one instant loses the blob.
//   - how many fabrics are admitted, typical and at their worst, on the 16 pages of `coredump`.
// Output: one JSON object with the measured figures; tests/nvs_sizing_test.py compares them with
// the model. Exit status 0 when every check held.
#include "memory_partition.hpp"
#include <cstdarg>
#include <cstdio>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <string>

extern "C" {
#include "matter_storage_guard.h"
#include "matter_store_gate.h"
#include "storage_map.h"
esp_err_t __wrap_nvs_open_from_partition(const char *, const char *, nvs_open_mode_t,
                                         nvs_handle_t *);
void __wrap_nvs_close(nvs_handle_t);
esp_err_t __wrap_nvs_set_blob(nvs_handle_t, const char *, const void *, size_t);
esp_err_t __wrap_nvs_set_str(nvs_handle_t, const char *, const char *);
esp_err_t __wrap_nvs_set_u8(nvs_handle_t, const char *, uint8_t);
esp_err_t __wrap_nvs_set_u32(nvs_handle_t, const char *, uint32_t);
}

namespace {
int failures = 0;
std::string scenario;
void Fail(const char *format, ...) {
  va_list args;
  va_start(args, format);
  fprintf(stderr, "%s: ", scenario.c_str());
  vfprintf(stderr, format, args);
  fputc('\n', stderr);
  va_end(args);
  ++failures;
}
#define CHECK(condition, ...)                                                                      \
  do {                                                                                             \
    if (!(condition))                                                                              \
      Fail(__VA_ARGS__);                                                                           \
  } while (0)

// ---- The flash, NVS on it, and the C interface on top ----
const char kLabel[] = "host";
std::unique_ptr<MemoryPartition> flash;
std::unique_ptr<nvs::Storage> storage;
std::map<nvs_handle_t, uint8_t> handles;
nvs_handle_t next_handle = 1;
bool power_lost = false; // a flash operation failed: nothing below is judged after that

bool Mount(size_t pages) {
  handles.clear();
  storage.reset(new (std::nothrow) nvs::Storage(flash.get()));
  return storage->init(0, static_cast<uint32_t>(pages)) == ESP_OK;
}
void Format(size_t pages) {
  flash.reset(new (std::nothrow) MemoryPartition(pages));
  power_lost = false;
  matter_storage_set_fabrics(0);
  if (!Mount(pages))
    Fail("an erased partition does not initialise");
}
esp_err_t Note(esp_err_t result) {
  if (result == ESP_ERR_FLASH_OP_FAIL || (flash->mCutAt && flash->mOperations >= flash->mCutAt))
    power_lost = true;
  return result;
}
template <typename T>
esp_err_t SetInteger(nvs_handle_t handle, const char *key, T value, nvs::ItemType type) {
  auto found = handles.find(handle);
  if (found == handles.end())
    return ESP_ERR_NVS_INVALID_HANDLE;
  return Note(storage->writeItem(found->second, type, key, &value, sizeof(value), false));
}
} // namespace

extern "C" {
const char *storage_map_nvs_label(storage_role_t) { return kLabel; }

esp_err_t __real_nvs_open_from_partition(const char *part, const char *ns, nvs_open_mode_t mode,
                                         nvs_handle_t *handle) {
  uint8_t index = 0;
  if (strcmp(part, kLabel))
    return ESP_ERR_NVS_PART_NOT_FOUND;
  esp_err_t result = Note(storage->createOrOpenNamespace(ns, mode == NVS_READWRITE, index));
  if (result != ESP_OK)
    return result;
  handles[next_handle] = index;
  *handle = next_handle++;
  return ESP_OK;
}
esp_err_t __real_nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *handle) {
  return __real_nvs_open_from_partition(NVS_DEFAULT_PART_NAME, ns, mode, handle);
}
void __real_nvs_close(nvs_handle_t handle) { handles.erase(handle); }
// What the linker does in the firmware: the plain names lead to the gate.
esp_err_t nvs_open_from_partition(const char *part, const char *ns, nvs_open_mode_t mode,
                                  nvs_handle_t *handle) {
  return __wrap_nvs_open_from_partition(part, ns, mode, handle);
}
void nvs_close(nvs_handle_t handle) { __wrap_nvs_close(handle); }

esp_err_t __real_nvs_set_blob(nvs_handle_t handle, const char *key, const void *value,
                              size_t length) {
  auto found = handles.find(handle);
  if (found == handles.end())
    return ESP_ERR_NVS_INVALID_HANDLE;
  return Note(storage->writeItem(found->second, nvs::ItemType::BLOB, key, value, length, false));
}
esp_err_t __real_nvs_set_str(nvs_handle_t handle, const char *key, const char *value) {
  auto found = handles.find(handle);
  if (found == handles.end())
    return ESP_ERR_NVS_INVALID_HANDLE;
  return Note(
      storage->writeItem(found->second, nvs::ItemType::SZ, key, value, strlen(value) + 1, false));
}
esp_err_t __real_nvs_set_i8(nvs_handle_t h, const char *k, int8_t v) {
  return SetInteger(h, k, v, nvs::ItemType::I8);
}
esp_err_t __real_nvs_set_u8(nvs_handle_t h, const char *k, uint8_t v) {
  return SetInteger(h, k, v, nvs::ItemType::U8);
}
esp_err_t __real_nvs_set_i16(nvs_handle_t h, const char *k, int16_t v) {
  return SetInteger(h, k, v, nvs::ItemType::I16);
}
esp_err_t __real_nvs_set_u16(nvs_handle_t h, const char *k, uint16_t v) {
  return SetInteger(h, k, v, nvs::ItemType::U16);
}
esp_err_t __real_nvs_set_i32(nvs_handle_t h, const char *k, int32_t v) {
  return SetInteger(h, k, v, nvs::ItemType::I32);
}
esp_err_t __real_nvs_set_u32(nvs_handle_t h, const char *k, uint32_t v) {
  return SetInteger(h, k, v, nvs::ItemType::U32);
}
esp_err_t __real_nvs_set_i64(nvs_handle_t h, const char *k, int64_t v) {
  return SetInteger(h, k, v, nvs::ItemType::I64);
}
esp_err_t __real_nvs_set_u64(nvs_handle_t h, const char *k, uint64_t v) {
  return SetInteger(h, k, v, nvs::ItemType::U64);
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *length) {
  auto found = handles.find(handle);
  if (found == handles.end())
    return ESP_ERR_NVS_INVALID_HANDLE;
  size_t size = 0;
  esp_err_t result = storage->getItemDataSize(found->second, nvs::ItemType::BLOB, key, size);
  if (result != ESP_OK)
    return result;
  if (out) {
    if (*length < size)
      return ESP_ERR_NVS_INVALID_LENGTH;
    result = storage->readItem(found->second, nvs::ItemType::BLOB, key, out, size);
  }
  *length = size;
  return result;
}
esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out, size_t *length) {
  auto found = handles.find(handle);
  if (found == handles.end())
    return ESP_ERR_NVS_INVALID_HANDLE;
  size_t size = 0;
  esp_err_t result = storage->getItemDataSize(found->second, nvs::ItemType::SZ, key, size);
  if (result == ESP_OK && out)
    result = storage->readItem(found->second, nvs::ItemType::SZ, key, out, size);
  if (result == ESP_OK)
    *length = size;
  return result;
}
esp_err_t nvs_find_key(nvs_handle_t handle, const char *key, nvs_type_t *type) {
  auto found = handles.find(handle);
  if (found == handles.end())
    return ESP_ERR_NVS_INVALID_HANDLE;
  nvs::ItemType item;
  esp_err_t result = storage->findKey(found->second, key, &item);
  if (result == ESP_OK && type)
    *type = static_cast<nvs_type_t>(item);
  return result;
}
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key) {
  auto found = handles.find(handle);
  if (found == handles.end())
    return ESP_ERR_NVS_INVALID_HANDLE;
  return Note(storage->eraseItem(found->second, key, false));
}
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
esp_err_t nvs_get_stats(const char *part, nvs_stats_t *stats) {
  if (!part || strcmp(part, kLabel))
    return ESP_ERR_NVS_PART_NOT_FOUND;
  return storage->fillStats(*stats);
}
}

namespace {
// ---- Callers, as the SDK calls: open, store, close ----
const char kKvs[] = "CHIP_KVS";
uint32_t revision = 1; // every stored value differs from the one it replaces
enum Outcome { kStored, kRefused, kBroken };

size_t Available() {
  nvs_stats_t stats{};
  storage->fillStats(stats);
  return stats.available_entries;
}
matter_store_state_t State() {
  matter_store_state_t state{};
  size_t available = 0;
  matter_storage_read(&state, &available);
  return state;
}
// One write through the gate. A refusal must leave the statistics untouched (NVS was not
// called); anything the gate lets through must be stored.
Outcome Put(const char *ns, const char *key, size_t bytes) {
  nvs_handle_t handle;
  if (__wrap_nvs_open_from_partition(kLabel, ns, NVS_READWRITE, &handle) != ESP_OK) {
    CHECK(power_lost, "namespace %s cannot be opened", ns);
    return kBroken;
  }
  std::vector<uint8_t> data(bytes ? bytes : 1);
  for (size_t i = 0; i < bytes; ++i)
    data[i] = static_cast<uint8_t>(revision * 131 + i * 7 + key[0]);
  ++revision;
  size_t before = Available(), operations = flash->mOperations;
  esp_err_t result = __wrap_nvs_set_blob(handle, key, data.data(), bytes);
  __wrap_nvs_close(handle);
  if (result == ESP_OK)
    return kStored;
  if (result == ESP_ERR_NVS_NOT_ENOUGH_SPACE && flash->mOperations == operations) {
    CHECK(Available() == before, "a refused write of %s changed the store", key);
    return kRefused;
  }
  CHECK(power_lost, "the gate let %s (%zu bytes) through with %zu available and NVS answered %#x",
        key, bytes, before, static_cast<unsigned>(result));
  return kBroken;
}
// A write that must not be refused.
void Must(const char *ns, const char *key, size_t bytes) {
  size_t before = Available();
  Outcome outcome = Put(ns, key, bytes);
  CHECK(outcome == kStored || power_lost,
        "must-succeed %s/%s (%zu bytes) failed with %zu available", ns, key, bytes, before);
}
void MustInteger(const char *ns, const char *key) {
  nvs_handle_t handle;
  if (__wrap_nvs_open_from_partition(kLabel, ns, NVS_READWRITE, &handle) != ESP_OK) {
    CHECK(power_lost, "namespace %s cannot be opened", ns);
    return;
  }
  size_t before = Available();
  esp_err_t result = __wrap_nvs_set_u32(handle, key, revision++);
  __wrap_nvs_close(handle);
  CHECK(result == ESP_OK || power_lost, "must-succeed %s/%s failed with %zu available", ns, key,
        before);
}
void Erase(const char *ns, const char *key) {
  nvs_handle_t handle;
  if (__wrap_nvs_open_from_partition(kLabel, ns, NVS_READWRITE, &handle) != ESP_OK)
    return;
  nvs_erase_key(handle, key);
  __wrap_nvs_close(handle);
}
bool Exists(const char *key) {
  uint8_t ns = 0;
  size_t size = 0;
  return storage->createOrOpenNamespace(kKvs, false, ns) == ESP_OK &&
         storage->getItemDataSize(ns, nvs::ItemType::BLOB, key, size) == ESP_OK;
}
std::string Key(const char *format, ...) {
  char key[32];
  va_list args;
  va_start(args, format);
  vsnprintf(key, sizeof(key), format, args);
  va_end(args);
  return key;
}
// connectedhomeip replaces a key of 16 characters or more by 15 hexadecimal digits of its hash.
std::string Hashed(char family, unsigned fabric, unsigned item) {
  return Key("%02x%04x%06x%03x", static_cast<unsigned>(family), fabric, item, 0xa5u);
}

// ---- What the stack writes for itself ----
// Every start (ConfigurationManagerImpl::Init, Server::Init, the subscription store).
void StartUp() {
  MustInteger("chip-counters", "reboot-count");
  Must(kKvs, "g/sum", 2);
  Must(kKvs, "g/gcc", 4);
  Must(kKvs, "g/gdc", 4);
  Must(kKvs, "g/im/ec", 8);
}
// The first start, and what may appear later without anybody asking.
void FirstStart() {
  MustInteger("chip-counters", "total-hours");
  nvs_handle_t handle;
  if (__wrap_nvs_open_from_partition(kLabel, "chip-config", NVS_READWRITE, &handle) == ESP_OK) {
    CHECK(__wrap_nvs_set_str(handle, "unique-id", "0123456789abcdef") == ESP_OK, "unique-id");
    __wrap_nvs_close(handle);
  }
  Must(kKvs, "g/lkgt", 18);
  StartUp();
}
void InternalToMaximum() {
  MustInteger("chip-config", "reg-location");
  nvs_handle_t handle;
  if (__wrap_nvs_open_from_partition(kLabel, "chip-config", NVS_READWRITE, &handle) == ESP_OK) {
    CHECK(__wrap_nvs_set_str(handle, "country-code", revision++ % 2 ? "XX" : "YY") == ESP_OK ||
              power_lost,
          "country-code");
    __wrap_nvs_close(handle);
  }
  if (__wrap_nvs_open_from_partition(kLabel, "esp_matter_kvs", NVS_READWRITE, &handle) == ESP_OK) {
    for (unsigned attribute = 0; attribute < 7; ++attribute)
      CHECK(__wrap_nvs_set_u8(handle, Key("attr%u", attribute).c_str(),
                              static_cast<uint8_t>(revision++)) == ESP_OK ||
                power_lost,
            "esp-matter attribute %u", attribute);
    __wrap_nvs_close(handle);
  }
  Must(kKvs, "g/lkgt", 18);
  Must(kKvs, "g/fidx", 28);
  StartUp();
}

// ---- A fabric ----
struct Sizes {
  size_t certificate, metadata, acl, keyset, fabric_groups, session_index_step;
  unsigned acl_entries, sessions, subscriptions, keysets, groups, key_maps, bindings;
  size_t subscription;
};
// tools/nvs_sizing.py: matter_records(fabrics, worst=False) and (worst=True).
const Sizes kTypical = {260, 16, 40, 96, 32, 20, 2, 2, 2, 1, 0, 0, 0, 124};
const Sizes kWorst = {400, 44, 103, 128, 128, 20, 4, 3, 3, 3, 20, 20, 4, 240};
const size_t kKey = 109, kMarker = 36, kFabricIndex = 28, kTime = 18, kSessionState = 74,
             kSessionLink = 19;
unsigned binding_count = 0;
// What each fabric owns, so that its removal can erase it, as the SDK's delegates do.
std::map<unsigned, std::set<unsigned>> sessions, groups;
std::map<unsigned, unsigned> subscription_owner;
void Forget() {
  binding_count = 0;
  sessions.clear();
  groups.clear();
  subscription_owner.clear();
}
// The index lists every cached session, 24 at most (MaxIndexSize() is 486 bytes).
size_t SessionIndexBytes() {
  size_t count = 0;
  for (const auto &fabric : sessions)
    count += fabric.second.size();
  return 6 + 20 * (count < 24 ? count : 24);
}

// AddNOC and CommissioningComplete. Returns false when the fabric was not admitted; once it
// was, nothing of it may be refused.
bool AddFabric(unsigned fabric, unsigned existing, const Sizes &sizes) {
  matter_storage_set_fabrics(existing);
  if (!matter_storage_room_for_fabric())
    return false;
  matter_storage_set_fabrics(existing + 1);
  size_t before = Available();
  // AddNOC: the identity-protection key set (key set, fabric list, fabric group data), then the
  // administrator's access-control entry.
  CHECK(Put(kKvs, Key("f/%x/k/0", fabric).c_str(), sizes.keyset) == kStored || power_lost,
        "IPK of fabric %u", fabric);
  CHECK(Put(kKvs, "g/gfl", 32) == kStored || power_lost, "fabric list for fabric %u", fabric);
  CHECK(Put(kKvs, Key("f/%x/g", fabric).c_str(), sizes.fabric_groups) == kStored || power_lost,
        "group data of fabric %u", fabric);
  Must(kKvs, Key("f/%x/ac/0/0", fabric).c_str(), sizes.acl);
  // CommissioningComplete: the hook's test, the marker, then FabricTable::CommitPendingFabricData.
  CHECK(matter_storage_room_for_commit(), "no room for the commit of admitted fabric %u", fabric);
  CHECK(Put(kKvs, "g/fs/c", kMarker) == kStored || power_lost,
        "commit marker of admitted fabric %u", fabric);
  Must(kKvs, Key("f/%x/m", fabric).c_str(), sizes.metadata);
  Must(kKvs, Key("f/%x/o", fabric).c_str(), kKey);
  for (const char *part : {"n", "i", "r"})
    Must(kKvs, Key("f/%x/%s", fabric, part).c_str(), sizes.certificate);
  Must(kKvs, "g/lkgt", kTime);
  Must(kKvs, "g/fidx", kFabricIndex);
  Erase(kKvs, "g/fs/c");
  CHECK(power_lost || before - Available() <= MATTER_STORE_ADD_ENTRIES + MATTER_STORE_ACL_ENTRIES,
        "fabric %u took %zu entries to add, more than the rule allows for", fabric,
        before - Available());
  return true;
}
// One refusable operation each; false when its first record was refused. Later records of an
// admitted operation must not be refused.
bool AddSession(unsigned fabric, unsigned node) {
  if (Put(kKvs, Hashed('s', fabric, node).c_str(), kSessionState) != kStored)
    return false;
  CHECK(Put(kKvs, Hashed('l', fabric, node).c_str(), kSessionLink) == kStored || power_lost,
        "session link refused after its state was stored");
  sessions[fabric].insert(node);
  CHECK(Put(kKvs, "g/sri", SessionIndexBytes()) == kStored || power_lost,
        "session index refused after a state was stored");
  return true;
}
bool AddSubscription(unsigned fabric, unsigned index, size_t bytes) {
  // SimpleSubscriptionResumptionStorage::Save deletes the record it replaces first.
  Erase(kKvs, Key("g/su/%x", index).c_str());
  subscription_owner.erase(index);
  if (Put(kKvs, Key("g/su/%x", index).c_str(), bytes) != kStored)
    return false;
  subscription_owner[index] = fabric;
  return true;
}
bool AddKeySet(unsigned fabric, unsigned id, const Sizes &sizes) {
  if (Put(kKvs, Key("f/%x/k/%x", fabric, id).c_str(), sizes.keyset) != kStored)
    return false;
  CHECK(Put(kKvs, Key("f/%x/g", fabric).c_str(), sizes.fabric_groups) == kStored || power_lost,
        "group data refused after a key set");
  return true;
}
bool AddGroup(unsigned fabric, unsigned group, const Sizes &sizes) {
  // GroupDataProviderImpl::AddEndpoint for a new group: endpoint, group, fabric.
  if (Put(kKvs, Key("f/%x/g/%x/e/1", fabric, group).c_str(), 10) != kStored)
    return false;
  groups[fabric].insert(group);
  CHECK(Put(kKvs, Key("f/%x/g/%x", fabric, group).c_str(), 36) == kStored || power_lost,
        "group refused after its endpoint");
  CHECK(Put(kKvs, Key("f/%x/g", fabric).c_str(), sizes.fabric_groups) == kStored || power_lost,
        "group data refused after a group");
  return true;
}
bool AddKeyMap(unsigned fabric, unsigned index, const Sizes &sizes) {
  if (Put(kKvs, Key("f/%x/gk/%x", fabric, index).c_str(), 14) != kStored)
    return false;
  CHECK(Put(kKvs, Key("f/%x/g", fabric).c_str(), sizes.fabric_groups) == kStored || power_lost,
        "group data refused after a key mapping");
  return true;
}
bool AddBinding() {
  if (Put(kKvs, Key("g/bt/%x", binding_count).c_str(), 44) != kStored)
    return false;
  if (binding_count == 0)
    CHECK(Put(kKvs, "g/bt", 15) == kStored || power_lost,
          "binding list refused after its first entry");
  else
    CHECK(Put(kKvs, Key("g/bt/%x", binding_count - 1).c_str(), 44) == kStored || power_lost,
          "binding link refused");
  ++binding_count;
  return true;
}
// Everything a fabric stores after it was commissioned. Returns the number of operations that
// were refused; the access-control entries never are.
unsigned Grow(unsigned fabric, const Sizes &sizes) {
  unsigned refused = 0;
  for (unsigned entry = 1; entry < sizes.acl_entries; ++entry)
    Must(kKvs, Key("f/%x/ac/0/%x", fabric, entry).c_str(), sizes.acl);
  for (unsigned id = 1; id < sizes.keysets; ++id)
    refused += !AddKeySet(fabric, id, sizes);
  for (unsigned group = 1; group <= sizes.groups; ++group)
    refused += !AddGroup(fabric, group, sizes);
  for (unsigned map = 0; map < sizes.key_maps; ++map)
    refused += !AddKeyMap(fabric, map, sizes);
  for (unsigned binding = 0; binding < sizes.bindings; ++binding)
    refused += !AddBinding();
  for (unsigned node = 0; node < sizes.sessions; ++node)
    refused += !AddSession(fabric, node);
  for (unsigned subscription = 0; subscription < sizes.subscriptions; ++subscription)
    refused += !AddSubscription(fabric, (fabric - 1) * 3 + subscription, sizes.subscription);
  return refused;
}
// UpdateNOC and its commit: the key and two certificates replaced beside the old copies.
bool UpdateFabric(unsigned fabric, unsigned fabrics, size_t certificate) {
  matter_storage_set_fabrics(fabrics);
  // As the application's hook does: what the access-control entries occupy now.
  unsigned acl_entries = 0;
  uint8_t ns = 0;
  storage->createOrOpenNamespace(kKvs, false, ns);
  for (unsigned owner = 1; owner <= fabrics; ++owner)
    for (unsigned entry = 0; entry < 4; ++entry) {
      size_t bytes = 0;
      if (storage->getItemDataSize(ns, nvs::ItemType::BLOB,
                                   Key("f/%x/ac/0/%x", owner, entry).c_str(), bytes) == ESP_OK)
        acl_entries += matter_store_entries(MATTER_STORE_BLOB, bytes);
    }
  if (!matter_storage_room_for_update(acl_entries))
    return false;
  CHECK(matter_storage_room_for_commit(), "no room for the commit of an admitted update");
  CHECK(Put(kKvs, "g/fs/c", kMarker) == kStored || power_lost,
        "commit marker of an admitted update");
  Must(kKvs, Key("f/%x/o", fabric).c_str(), kKey);
  Must(kKvs, Key("f/%x/n", fabric).c_str(), certificate);
  Must(kKvs, Key("f/%x/i", fabric).c_str(), certificate);
  Must(kKvs, "g/lkgt", kTime);
  Erase(kKvs, "g/fs/c");
  return true;
}
// FabricTable::Delete and the delegates behind it: the fabric's own records are erased, heads
// and indexes are rewritten. Nothing here may need room that the removal did not free.
void RemoveFabric(unsigned fabric, const Sizes &sizes, bool strict) {
  for (const char *part : {"m", "o", "n", "i", "r"})
    Erase(kKvs, Key("f/%x/%s", fabric, part).c_str());
  Must(kKvs, "g/fidx", kFabricIndex);
  for (unsigned node : sessions[fabric]) {
    Erase(kKvs, Hashed('s', fabric, node).c_str());
    Erase(kKvs, Hashed('l', fabric, node).c_str());
  }
  sessions.erase(fabric);
  if (Exists("g/sri")) {
    Outcome index = Put(kKvs, "g/sri", SessionIndexBytes());
    CHECK(!strict || index == kStored || power_lost, "session index not rewritten at removal");
  }
  for (unsigned index = 0; index < MATTER_STORE_MAX_SUBSCRIPTIONS; ++index)
    if (subscription_owner.count(index) && subscription_owner[index] == fabric) {
      Erase(kKvs, Key("g/su/%x", index).c_str());
      subscription_owner.erase(index);
    }
  for (unsigned map = 0; map < 20; ++map)
    Erase(kKvs, Key("f/%x/gk/%x", fabric, map).c_str());
  for (unsigned group : groups[fabric]) {
    Erase(kKvs, Key("f/%x/g/%x/e/1", fabric, group).c_str());
    Erase(kKvs, Key("f/%x/g/%x", fabric, group).c_str());
  }
  groups.erase(fabric);
  // The fabric's group data is rewritten while its lists are unlinked, then the list of fabrics,
  // then the record goes.
  Outcome groups = Put(kKvs, Key("f/%x/g", fabric).c_str(), sizes.fabric_groups);
  CHECK(!strict || groups == kStored || power_lost, "group data not rewritten at removal");
  for (unsigned id = 0; id < 3; ++id)
    Erase(kKvs, Key("f/%x/k/%x", fabric, id).c_str());
  Outcome list = Put(kKvs, "g/gfl", 32);
  CHECK(!strict || list == kStored || power_lost, "fabric list not rewritten at removal");
  Erase(kKvs, Key("f/%x/g", fabric).c_str());
  for (unsigned entry = 0; entry < 4; ++entry)
    Erase(kKvs, Key("f/%x/ac/0/%x", fabric, entry).c_str());
  Must(kKvs, "g/fidx", kFabricIndex);
  for (const char *part : {"m", "o", "n", "i", "r"})
    CHECK(power_lost || !Exists(Key("f/%x/%s", fabric, part).c_str()),
          "record %s of removed fabric %u is still there", part, fabric);
}

// ---- Scenarios ----
struct Filled {
  unsigned admitted = 0, refused_operations = 0;
  size_t available = 0, reserve = 0, first_fabric_entries = 0, grown_fabric_entries = 0;
};
// Fabrics are added and grown to their sizes until one is not admitted.
Filled Fill(size_t pages, const Sizes &sizes) {
  Filled filled;
  Format(pages);
  Forget();
  FirstStart();
  for (unsigned fabric = 1; fabric <= MATTER_STORE_MAX_FABRICS + 1; ++fabric) {
    size_t before = Available();
    if (!AddFabric(fabric, fabric - 1, sizes))
      break;
    if (fabric == 1)
      filled.first_fabric_entries = before - Available();
    filled.refused_operations += Grow(fabric, sizes);
    if (fabric == 1)
      filled.grown_fabric_entries = before - Available();
    ++filled.admitted;
  }
  matter_storage_set_fabrics(filled.admitted);
  matter_store_state_t state = State();
  filled.available = Available();
  filled.reserve = matter_store_reserve(&state);
  return filled;
}
// Refusable records of every kind are pushed in until each kind is refused.
void Saturate(unsigned fabrics, const Sizes &sizes) {
  unsigned next = 1000;
  for (bool any = true; any;) {
    any = false;
    unsigned fabric = 1 + next % fabrics;
    if (!subscription_owner.count(next % 24))
      any |= AddSubscription(fabric, next % 24, 3000 + next % 500);
    any |= AddSession(fabric, next);
    any |= AddGroup(fabric, next, sizes);
    ++next;
    if (next > 4000) {
      Fail("the store never refused");
      break;
    }
  }
}
// The state the invariant promises at the point of refusal.
void CheckBoundary(unsigned fabrics, const Sizes &sizes, const char *what,
                   unsigned used_of_reserve) {
  matter_storage_set_fabrics(fabrics);
  matter_store_state_t state = State();
  size_t available = Available();
  CHECK(available + used_of_reserve >= matter_store_reserve(&state),
        "%s: %zu available, reserve %u", what, available, matter_store_reserve(&state));
  // Every must-succeed family to its maximum: the stack's own records, and four access-control
  // entries of the largest size for every fabric.
  InternalToMaximum();
  for (unsigned fabric = 1; fabric <= fabrics; ++fabric)
    for (unsigned entry = 0; entry < 4; ++entry)
      Must(kKvs, Key("f/%x/ac/0/%x", fabric, entry).c_str(), 103);
  for (int start = 0; start < 3; ++start)
    StartUp();
  CHECK(Available() >= matter_store_floor(&state),
        "%s: %zu available after the must-succeed writes, floor %u", what, Available(),
        matter_store_floor(&state));
  (void)sizes;
}

struct Summary {
  Filled typical, worst;
  size_t boundary_available = 0;
  unsigned updates = 0;
};

Summary Store(size_t pages) {
  Summary summary;
  scenario = "typical fabrics";
  summary.typical = Fill(pages, kTypical);
  scenario = "worst-case fabrics";
  summary.worst = Fill(pages, kWorst);
  unsigned fabrics = summary.worst.admitted;
  if (!fabrics) {
    Fail("no fabric admitted");
    return summary;
  }
  // A small record that a later scenario tries to replace by a larger one.
  std::vector<uint8_t> old(64, 0x11);
  {
    nvs_handle_t handle;
    __wrap_nvs_open_from_partition(kLabel, kKvs, NVS_READWRITE, &handle);
    // A subscription and a group of fabric 1 make room for it.
    Erase(kKvs, "g/su/0");
    Erase(kKvs, "f/1/g/1/e/1");
    Erase(kKvs, "f/1/g/1");
    groups[1].erase(1);
    CHECK(__wrap_nvs_set_blob(handle, "g/su/0", old.data(), old.size()) == ESP_OK,
          "small subscription record");
    __wrap_nvs_close(handle);
    subscription_owner[0] = 1;
  }
  Saturate(fabrics, kWorst);
  summary.boundary_available = Available();
  // UpdateNOC with everything refusable refused: admitted while the certificates do not grow.
  scenario = "updates at the point of refusal";
  for (int round = 0; round < 6; ++round)
    summary.updates += UpdateFabric(1 + round % fabrics, fabrics, 400);
  CHECK(summary.updates == 6, "an update that does not grow was refused (%u of 6 admitted)",
        summary.updates);
  scenario = "at the point of refusal";
  CheckBoundary(fabrics, kWorst, "boundary", MATTER_STORE_CHAIN_ENTRIES);

  // The old value of a blob survives a refused replacement (the reverse of
  // nvs_replace_failure.cpp, where NVS itself runs out half-way).
  scenario = "refused replacement";
  uint8_t ns = 0;
  storage->createOrOpenNamespace(kKvs, false, ns);
  std::vector<uint8_t> read(64, 0), larger(3000, 0x22);
  nvs_handle_t handle;
  __wrap_nvs_open_from_partition(kLabel, kKvs, NVS_READWRITE, &handle);
  size_t operations = flash->mOperations;
  esp_err_t replaced = __wrap_nvs_set_blob(handle, "g/su/0", larger.data(), larger.size());
  __wrap_nvs_close(handle);
  CHECK(replaced == ESP_ERR_NVS_NOT_ENOUGH_SPACE && flash->mOperations == operations,
        "the larger replacement was not refused before NVS was touched (%#x)",
        static_cast<unsigned>(replaced));
  CHECK(storage->readItem(ns, nvs::ItemType::BLOB, "g/su/0", read.data(), read.size()) == ESP_OK &&
            read == old,
        "the old value did not survive the refused replacement");

  // After the must-succeed families took their share, an update is either refused up front or
  // its commit goes through, as often as it is asked and whatever the size.
  scenario = "updates after the must-succeed writes";
  for (int round = 0; round < 12; ++round)
    summary.updates += UpdateFabric(1 + round % fabrics, fabrics, round % 2 ? 400 : 260);
  // An update may take what the reserve holds for one commit, and no more.
  CheckBoundary(fabrics, kWorst, "after updates",
                MATTER_STORE_CHAIN_ENTRIES + MATTER_STORE_COMMIT_ENTRIES);

  // A restart: the store opens and the stack's start-up writes succeed.
  scenario = "restart at the point of refusal";
  CHECK(Mount(pages), "the store does not open");
  CHECK(matter_storage_prepare_start() == MATTER_STORAGE_HEALTHY ||
            matter_storage_prepare_start() == MATTER_STORAGE_BELOW_RESERVE,
        "start-up found the store below its floor");
  StartUp();

  // Removal at the point of refusal, down to no fabric; then one can be added again.
  scenario = "removal at the point of refusal";
  for (unsigned fabric = fabrics; fabric >= 1; --fabric) {
    RemoveFabric(fabric, kWorst, true);
    matter_storage_set_fabrics(fabric - 1);
  }
  StartUp();
  CHECK(AddFabric(20, 0, kTypical), "no fabric admitted after every fabric was removed");
  return summary;
}

// A store that a build without the gate filled to the last entry: the gate is bypassed while
// it is filled. Removing a fabric must still work, and the start after it.
void FullStore(size_t pages) {
  scenario = "store filled without the gate";
  Format(pages);
  Forget();
  FirstStart();
  CHECK(AddFabric(1, 0, kTypical) && AddFabric(2, 1, kTypical), "fabrics on an empty store");
  Grow(1, kTypical);
  Grow(2, kTypical);
  uint8_t ns = 0;
  storage->createOrOpenNamespace(kKvs, false, ns);
  std::vector<uint8_t> data(3000, 0x33);
  unsigned index = 0;
  // Subscriptions first, as large as they come, then small records down to the last entry.
  for (; index < 18; ++index)
    if (storage->writeItem(ns, nvs::ItemType::BLOB, Key("g/su/%x", 6 + index).c_str(), data.data(),
                           data.size(), false) != ESP_OK)
      break;
  for (unsigned filler = 0; filler < 4000; ++filler)
    if (storage->writeItem(ns, nvs::ItemType::BLOB, Key("g/a/9/%x/0", filler).c_str(), data.data(),
                           1, false) != ESP_OK)
      break;
  uint32_t one = 1;
  for (unsigned filler = 0; filler < 200; ++filler)
    if (storage->writeItem(ns, nvs::ItemType::U32, Key("u%u", filler).c_str(), &one, sizeof(one),
                           false) != ESP_OK)
      break;
  CHECK(Available() == 0, "the store is not full: %zu available", Available());
  CHECK(Mount(pages), "a full store does not open");
  matter_storage_set_fabrics(2);
  // Everything that would grow is refused; nothing is attempted.
  CHECK(Put(kKvs, "g/bt/7", 44) == kRefused && !matter_storage_room_for_fabric() &&
            !matter_storage_room_for_update(0),
        "a full store admitted something");
  RemoveFabric(2, kTypical, false);
  CHECK(Available() >= 40, "removing a fabric freed only %zu entries", Available());
  // The start after it: the store is below its floor, so the stored subscriptions are shed and
  // the stack's own writes find room.
  CHECK(Mount(pages), "the store does not open after the removal");
  CHECK(matter_storage_prepare_start() == MATTER_STORAGE_SHED,
        "start-up did not shed the stored subscriptions");
  StartUp();
  matter_storage_set_fabrics(1);
  matter_store_state_t state = State();
  CHECK(Available() >= matter_store_floor(&state), "%zu available after shedding, floor %u",
        Available(), matter_store_floor(&state));
  for (const char *part : {"m", "o", "n", "i", "r"})
    CHECK(Exists(Key("f/1/%s", part).c_str()), "record %s of the remaining fabric was lost", part);
}

// Power lost at every flash operation of a stretch of work at the point of refusal: refused and
// admitted growth, must-succeed writes with the garbage collection they cause, an update and a
// removal. After each: the store opens, the start-up writes succeed, the floor is available,
// and the certificates of the fabrics not being changed are intact.
unsigned Work(unsigned fabrics, unsigned seed) {
  unsigned done = 0;
  for (unsigned step = 0; step < 3 && !power_lost; ++step, ++done) {
    AddSubscription(1, (seed + step) % 24, 900 + 400 * step);
    AddSession(1, 500 + seed + step);
    InternalToMaximum();
    for (unsigned entry = 0; entry < 4 && !power_lost; ++entry)
      Must(kKvs, Key("f/1/ac/0/%x", entry).c_str(), 103);
    if (!power_lost && fabrics >= 2)
      UpdateFabric(2, fabrics, step % 2 ? 400 : 300);
    Erase(kKvs, Key("g/su/%x", (seed + step + 5) % 24).c_str());
  }
  if (!power_lost && fabrics >= 3) {
    RemoveFabric(fabrics, kWorst, true);
    matter_storage_set_fabrics(fabrics - 1);
  }
  return done;
}
unsigned lost_in_replacement = 0, replacement_instants_lost = 0;
unsigned PowerCuts(size_t pages) {
  scenario = "power loss";
  Filled filled = Fill(pages, kWorst);
  unsigned fabrics = filled.admitted;
  Saturate(fabrics, kWorst);
  MemoryPartition snapshot = *flash;
  auto kept_sessions = sessions;
  auto kept_groups = groups;
  auto kept_subscriptions = subscription_owner;
  unsigned bindings = binding_count;
  // How many flash operations the work takes when nothing interrupts it.
  size_t start = flash->mOperations;
  Work(fabrics, 0);
  size_t length = flash->mOperations - start;
  unsigned cuts = 0;
  for (size_t turn = 1; turn <= 2 * length; ++turn, ++cuts) {
    // Power lost just before each operation, then during each.
    size_t cut = turn > length ? turn - length : turn;
    flash.reset(new (std::nothrow) MemoryPartition(snapshot));
    sessions = kept_sessions;
    groups = kept_groups;
    subscription_owner = kept_subscriptions;
    binding_count = bindings;
    power_lost = false;
    CHECK(Mount(pages), "snapshot does not open");
    matter_storage_set_fabrics(fabrics);
    flash->mCutAt = flash->mOperations + cut;
    flash->mCutClean = turn <= length;
    Work(fabrics, 0);
    // Power returns.
    flash->mCutAt = 0;
    power_lost = false;
    scenario = std::string("after power loss ") + (turn > length ? "during" : "before") +
               " operation " + std::to_string(cut);
    if (!Mount(pages)) {
      Fail("the store does not open");
      continue;
    }
    matter_storage_set_fabrics(MATTER_STORE_MAX_FABRICS); // as at every start
    matter_storage_start_t start_state = matter_storage_prepare_start();
    CHECK(start_state == MATTER_STORAGE_HEALTHY || start_state == MATTER_STORAGE_BELOW_RESERVE,
          "start-up found the store below its floor (%d)", static_cast<int>(start_state));
    StartUp();
    matter_store_state_t state = State();
    CHECK(Available() >= matter_store_floor(&state), "%zu available, floor %u", Available(),
          matter_store_floor(&state));
    // Fabric 1 is never updated or removed by the work: its credentials must read back whole.
    uint8_t ns = 0;
    storage->createOrOpenNamespace(kKvs, false, ns);
    std::vector<uint8_t> certificate(400);
    for (const char *part : {"n", "i", "r"})
      CHECK(storage->readItem(ns, nvs::ItemType::BLOB, Key("f/1/%s", part).c_str(),
                              certificate.data(), 400) == ESP_OK,
            "certificate %s of fabric 1 is unreadable", part);
    // The certificate of the fabric being updated reads back, old or new: with the corrected
    // page no instant of its replacement loses it (ReplacementWindow()).
    if (fabrics >= 2 && Exists("f/2/o")) {
      size_t size = 0;
      bool readable =
          storage->getItemDataSize(ns, nvs::ItemType::BLOB, "f/2/n", size) == ESP_OK &&
          storage->readItem(ns, nvs::ItemType::BLOB, "f/2/n", certificate.data(), size) == ESP_OK;
      lost_in_replacement += !readable;
      CHECK(readable, "the certificate of the fabric being updated is lost");
    }
    // And the stack goes on working.
    matter_storage_set_fabrics(fabrics);
    InternalToMaximum();
  }
  return cuts;
}

// A defect of the pinned NVS, independent of how full the store is and of the gate. A blob is
// replaced by writing the data of the new version, then its index entry, then erasing the old
// version. If power is lost after the last data entry was marked written and before the index
// entry is begun, and the old version's data is on the same page, the next start takes the new
// data for a duplicate of the old (Page::mLoadEntryTable looks the last item of the page up
// without its chunk number), erases the OLD data, and then discards the old index, whose data
// is gone, and the new data, which has no index: the value can no longer be read.
// Acceptance, over the page the firmware compiles (tools/nvs_page_fix.cmake): no instant of the
// replacement, before or during a flash operation, loses the value. Characterization, built with
// -DNVS_PAGE_AS_PINNED over ESP-IDF's own page: exactly one instant does, so that a change of the
// pinned ESP-IDF is noticed. Returns the number of operations of the replacement.
unsigned ReplacementWindow() {
  scenario = "blob replacement and power loss";
  unsigned lost = 0, lost_torn = 0, old_kept = 0, replaced = 0;
  size_t length = 0;
  // Twice over: power lost just before each operation, then during it.
  for (size_t turn = 0; turn == 0 || turn <= 2 * length; ++turn) {
    size_t cut = turn > length ? turn - length : turn;
    bool torn = turn > length;
    flash.reset(new (std::nothrow) MemoryPartition(3));
    power_lost = false;
    if (!Mount(3))
      return 0;
    uint8_t ns = 0;
    storage->createOrOpenNamespace("model", true, ns);
    std::vector<uint8_t> old(400, 0x11), fresh(300, 0x22), read(400, 0);
    storage->writeItem(ns, nvs::ItemType::BLOB, "blob", old.data(), old.size(), false);
    size_t start = flash->mOperations;
    flash->mCutAt = cut ? start + cut : 0;
    flash->mCutClean = !torn;
    esp_err_t written =
        storage->writeItem(ns, nvs::ItemType::BLOB, "blob", fresh.data(), fresh.size(), false);
    if (!cut) { // the uninterrupted replacement gives the number of operations
      length = flash->mOperations - start;
      CHECK(written == ESP_OK, "an uninterrupted replacement failed");
      continue;
    }
    flash->mCutAt = 0;
    if (!Mount(3) || storage->createOrOpenNamespace("model", false, ns) != ESP_OK) {
      Fail("the store does not open after power loss at operation %zu of a replacement", cut);
      continue;
    }
    size_t size = 0;
    if (storage->getItemDataSize(ns, nvs::ItemType::BLOB, "blob", size) != ESP_OK ||
        storage->readItem(ns, nvs::ItemType::BLOB, "blob", read.data(), size) != ESP_OK)
      ++(torn ? lost_torn : lost);
    else if (size == 400 && read[0] == 0x11)
      ++old_kept;
    else if (size == 300 && read[0] == 0x22)
      ++replaced;
    else
      Fail("a value that is neither the old nor the new one after power loss at operation %zu",
           cut);
  }
#ifdef NVS_PAGE_AS_PINNED
  CHECK(lost == 1 && lost_torn <= 1,
        "%u of the %zu instants between the operations of a blob replacement lose the value (and "
        "%u during one), not 1: the pinned ESP-IDF changed; look at tools/nvs_page_fix.cmake and "
        "docs/STORAGE_MAP.md",
        lost, length, lost_torn);
#else
  CHECK(lost == 0 && lost_torn == 0,
        "%u of the %zu instants between the operations of a blob replacement lose the value (and "
        "%u during one) with the corrected page: tools/nvs_page_fix.cmake no longer closes it",
        lost, length, lost_torn);
#endif
  CHECK(old_kept && replaced, "power loss never left the old value, or never the new one");
  replacement_instants_lost = lost;
  return static_cast<unsigned>(length);
}

// Long random work, shaped to fragment the pages: small records that stay, between records
// that come and go. Nothing the gate admits may be refused by NVS, and no must-succeed write
// may fail, at any point.
unsigned Churn(size_t pages, unsigned rounds) {
  scenario = "churn";
  Filled filled = Fill(pages, kTypical);
  unsigned fabrics = filled.admitted;
  uint32_t random = 20261128;
  auto next = [&random]() {
    random = random * 1664525u + 1013904223u;
    return random >> 8;
  };
  unsigned refused = 0;
  for (unsigned round = 0; round < rounds && !failures; ++round) {
    unsigned fabric = 1 + next() % fabrics;
    switch (next() % 12) {
    case 0:
      refused += !AddSubscription(fabric, next() % 24, 60 + next() % 4100);
      break;
    case 1: {
      unsigned index = next() % 24;
      Erase(kKvs, Key("g/su/%x", index).c_str());
      subscription_owner.erase(index);
      break;
    }
    case 2:
      refused += !AddSession(fabric, next() % 40);
      break;
    case 3: {
      unsigned node = next() % 40;
      Erase(kKvs, Hashed('s', fabric, node).c_str());
      Erase(kKvs, Hashed('l', fabric, node).c_str());
      sessions[fabric].erase(node);
      break;
    }
    case 4:
      refused += !AddGroup(fabric, 1 + next() % 20, kWorst);
      break;
    case 5: {
      unsigned group = 1 + next() % 20;
      Erase(kKvs, Key("f/%x/g/%x/e/1", fabric, group).c_str());
      Erase(kKvs, Key("f/%x/g/%x", fabric, group).c_str());
      groups[fabric].erase(group);
      break;
    }
    case 6:
      Must(kKvs, Key("f/%x/ac/0/%x", fabric, next() % 4).c_str(), 25 + next() % 79);
      break;
    case 7:
      InternalToMaximum();
      break;
    case 8:
      UpdateFabric(fabric, fabrics, 200 + next() % 201);
      break;
    case 9:
      refused += Put(kKvs, Key("g/a/1/%x/0", next() % 60).c_str(), 1 + next() % 33) != kStored;
      break;
    case 10:
      Erase(kKvs, Key("g/a/1/%x/0", next() % 60).c_str());
      break;
    default:
      refused += !AddKeyMap(fabric, next() % 20, kWorst);
      break;
    }
    matter_store_state_t state = State();
    CHECK(Available() >= matter_store_floor(&state), "round %u: %zu available, floor %u", round,
          Available(), matter_store_floor(&state));
  }
  return refused;
}

void Print(const Summary &summary, unsigned cuts, unsigned churn_refused) {
  printf("  \"store\": {\"typical\": {\"admitted\": %u, \"refused_operations\": %u, \"available\": "
         "%zu, \"reserve\": %zu, "
         "\"add_entries\": %zu, \"fabric_entries\": %zu},\n"
         "    \"worst\": {\"admitted\": %u, \"refused_operations\": %u, \"available\": %zu, "
         "\"reserve\": %zu, "
         "\"add_entries\": %zu, \"fabric_entries\": %zu},\n"
         "    \"boundary_available\": %zu, \"updates_admitted\": %u, \"power_cuts\": %u, "
         "\"churn_refused\": %u},\n",
         summary.typical.admitted, summary.typical.refused_operations, summary.typical.available,
         summary.typical.reserve, summary.typical.first_fabric_entries,
         summary.typical.grown_fabric_entries, summary.worst.admitted,
         summary.worst.refused_operations, summary.worst.available, summary.worst.reserve,
         summary.worst.first_fabric_entries, summary.worst.grown_fabric_entries,
         summary.boundary_available, summary.updates, cuts, churn_refused);
}
} // namespace

int main(int argc, char **argv) {
#ifdef NVS_PAGE_AS_PINNED
  // The characterization alone: the defect of ESP-IDF's own page, kept apart from the acceptance.
  (void)argc;
  (void)argv;
  unsigned pinned_operations = ReplacementWindow();
  printf("{\n  \"blob_replacement\": {\"operations\": %u, \"instants_that_lose_the_value\": %u},\n"
         "  \"failures\": %d\n}\n",
         pinned_operations, replacement_instants_lost, failures);
  return failures ? 1 : 0;
#endif
  // "quick" keeps the power-loss sweep and the churn short, for the unit test run.
  bool quick = argc > 1 && !strcmp(argv[1], "quick");
  // Matter's partition: the 16 pages of `coredump`, which nothing else stores in.
  const size_t kPages = 16;
  Summary store = Store(kPages);
  FullStore(kPages);
  unsigned replacement_operations = ReplacementWindow();
  unsigned cuts = quick ? 0 : PowerCuts(kPages);
  unsigned churn = Churn(kPages, quick ? 3000 : 30000);
  matter_store_gate_counters_t counters;
  matter_store_gate_counters(&counters);
  printf("{\n");
  Print(store, cuts, churn);
  printf("  \"gate\": {\"refused\": %u, \"below_floor\": %u, \"untracked\": %u},\n"
         "  \"blob_replacement\": {\"operations\": %u, \"instants_that_lose_the_value\": %u, "
         "\"lost_in_the_power_loss_sweeps\": %u},\n  \"failures\": %d\n}\n",
         static_cast<unsigned>(counters.refused), static_cast<unsigned>(counters.below_floor),
         static_cast<unsigned>(counters.untracked), replacement_operations,
         replacement_instants_lost, lost_in_replacement, failures);
  if (counters.untracked)
    fprintf(stderr, "the gate lost track of a handle\n");
  return failures || counters.untracked ? 1 : 0;
}
