/* The storage map (main/storage_map.c) against a fake partition and NVS API. With "--dump"
 * it prints the map for tests/storage_layout_test.py, which compares it with
 * tools/storage_layout.py. */
#include "matter_storage_guard.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "storage_map.h"
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* The flash of a stock unit. */
static const esp_partition_t stock_flash[] = {
    {1, 0x02, 0x9000, 0x4000, "nvs"},          {1, 0x00, 0xD000, 0x2000, "otadata"},
    {1, 0x01, 0xF000, 0x1000, "phy_init"},     {0, 0x10, 0x10000, 0x160000, "miio_fw1"},
    {0, 0x11, 0x170000, 0x160000, "miio_fw2"}, {0, 0x20, 0x2D0000, 0x13000, "test"},
    {1, 0xFD, 0x2E3000, 0x100000, "mimcu"},    {1, 0x03, 0x3E3000, 0x10000, "coredump"},
    {1, 0xFE, 0x3F8000, 0x4000, "minvs"},
};
static const esp_partition_t *flash;
static size_t flash_count;

/* The top of the flash, from the end of `coredump` to the end of the chip, as NOR flash: the
 * unallocated range the map registers, then `minvs`. */
#define TOP_OFFSET 0x3F3000u
#define TOP_BYTES 0xD000u
#define FLASH_BYTES 0x400000u
static uint8_t top[TOP_BYTES];
/* `mimcu`, for the three raw calls of the MCU image store: a few sectors at each end. */
#define MIMCU_EDGE 0x3000u
static uint8_t mimcu_low[MIMCU_EDGE], mimcu_high[MIMCU_EDGE];
static unsigned mimcu_writes, mimcu_erases, mimcu_reads;
static const esp_partition_t *mimcu(void) {
  for (size_t i = 0; i < flash_count; ++i)
    if (!strcmp(flash[i].label, "mimcu"))
      return &flash[i];
  return NULL;
}
static uint8_t *mimcu_at(const esp_partition_t *partition, size_t offset, size_t size) {
  assert(partition == mimcu() && partition->address == 0x2E3000 && partition->size == 0x100000);
  assert(offset + size <= partition->size);
  if (offset + size <= MIMCU_EDGE)
    return &mimcu_low[offset];
  assert(offset >= partition->size - MIMCU_EDGE);
  return &mimcu_high[offset - (partition->size - MIMCU_EDGE)];
}

static struct {
  unsigned default_inits, label_inits, pointer_inits, lookups, registrations, erases, reads;
  const char *label;
  const esp_partition_t *pointer, *pointers[4];
  esp_err_t result, read_result;
  unsigned erase_fails_after; /* sectors erased before a simulated power failure; 0 = never */
} calls;
static esp_partition_t registered;
static bool is_registered;

esp_err_t nvs_flash_init(void) {
  ++calls.default_inits;
  return calls.result;
}
esp_err_t nvs_flash_init_partition(const char *label) {
  ++calls.label_inits;
  calls.label = label;
  return calls.result;
}
esp_err_t nvs_flash_init_partition_ptr(const esp_partition_t *partition) {
  if (calls.pointer_inits < 4)
    calls.pointers[calls.pointer_inits] = partition;
  ++calls.pointer_inits;
  calls.pointer = partition;
  return calls.result;
}
const esp_partition_t *esp_partition_find_first(esp_partition_type_t type,
                                                esp_partition_subtype_t subtype,
                                                const char *label) {
  ++calls.lookups;
  for (size_t i = 0; i < flash_count; ++i)
    if (flash[i].type == type && flash[i].subtype == subtype && label &&
        !strcmp(flash[i].label, label))
      return &flash[i];
  return NULL;
}
/* The rules of the pinned ESP-IDF (esp_partition/partition.c): the range must lie inside the
 * chip and must not overlap any partition already known, table entry or registered. */
esp_err_t esp_partition_register_external(esp_flash_t *flash_chip, size_t offset, size_t size,
                                          const char *label, esp_partition_type_t type,
                                          esp_partition_subtype_t subtype,
                                          const esp_partition_t **out_partition) {
  ++calls.registrations;
  *out_partition = NULL;
  assert(!flash_chip && size);
  if (offset + size > FLASH_BYTES)
    return ESP_ERR_INVALID_SIZE;
  for (size_t i = 0; i < flash_count; ++i)
    if (offset + size > flash[i].address && flash[i].address + flash[i].size > offset)
      return ESP_ERR_INVALID_ARG;
  if (is_registered)
    return ESP_ERR_INVALID_ARG;
  registered = (esp_partition_t){type, subtype, (uint32_t)offset, (uint32_t)size, ""};
  strncpy(registered.label, label, sizeof(registered.label) - 1);
  is_registered = true;
  *out_partition = &registered;
  return ESP_OK;
}
static unsigned minvs_reads;
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *destination,
                             size_t size) {
  if (partition != &registered && !strcmp(partition->label, "minvs")) {
    ++minvs_reads;
    assert(partition->address == 0x3F8000 && offset + size <= 0x4000);
    memcpy(destination, &top[0x5000 + offset], size);
    return ESP_OK;
  }
  if (partition != &registered) {
    ++mimcu_reads;
    memcpy(destination, mimcu_at(partition, offset, size), size);
    return ESP_OK;
  }
  ++calls.reads;
  assert(partition == &registered && is_registered && offset + size <= partition->size);
  if (calls.read_result != ESP_OK)
    return calls.read_result;
  memcpy(destination, &top[partition->address - TOP_OFFSET + offset], size);
  return ESP_OK;
}
static unsigned minvs_writes;
static bool minvs_write_lost;
esp_err_t esp_partition_write(const esp_partition_t *partition, size_t offset, const void *source,
                              size_t size) {
  if (partition != &registered && !strcmp(partition->label, "minvs")) {
    ++minvs_writes;
    assert(partition->address == 0x3F8000 && size == 1 && offset < 0x4000);
    if (!minvs_write_lost)
      top[0x5000 + offset] &= *(const uint8_t *)source;
    return ESP_OK;
  }
  ++mimcu_writes;
  memcpy(mimcu_at(partition, offset, size), source, size);
  return ESP_OK;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size) {
  if (partition != &registered) {
    ++mimcu_erases;
    memset(mimcu_at(partition, offset, size), 0xFF, size);
    return ESP_OK;
  }
  ++calls.erases;
  /* Only the registered range, whole. */
  assert(partition == &registered && is_registered && offset == 0 && size == partition->size);
  for (size_t sector = 0; sector < size / 0x1000; ++sector) {
    if (calls.erase_fails_after && sector == calls.erase_fails_after)
      return ESP_ERR_INVALID_SIZE; /* any error: the erase did not finish */
    memset(&top[partition->address - TOP_OFFSET + sector * 0x1000], 0xFF, 0x1000);
  }
  return ESP_OK;
}

static struct {
  unsigned calls, opens, erased, closes, lookups, stored_fabrics;
  esp_err_t open_result;
  const char *label, *opened_label, *opened_namespace;
  char first_erased[16], last_erased[16];
  esp_err_t result;
  size_t available, pages;
} stats;
esp_err_t nvs_get_stats(const char *part_name, nvs_stats_t *nvs_stats) {
  ++stats.calls;
  stats.label = part_name;
  nvs_stats->available_entries = stats.available;
  nvs_stats->total_entries = stats.pages * 126;
  return stats.result;
}
esp_err_t nvs_open_from_partition(const char *part_name, const char *namespace_name,
                                  nvs_open_mode_t open_mode, nvs_handle_t *out_handle) {
  stats.opened_label = part_name;
  stats.opened_namespace = namespace_name;
  if (open_mode == NVS_READONLY) { /* counting the fabrics on flash */
    *out_handle = 78;
    return stats.open_result;
  }
  ++stats.opens;
  *out_handle = 77;
  return ESP_OK;
}
/* Fabrics with the indexes 1, 0x11, 0x21, ... have a metadata record. */
esp_err_t nvs_find_key(nvs_handle_t handle, const char *key, nvs_type_t *out_type) {
  unsigned index = 0;
  char kind = 0;
  assert(handle == 78 && out_type && sscanf(key, "f/%x/%c", &index, &kind) == 2 && kind == 'm');
  assert(index >= 1 && index <= 254);
  ++stats.lookups;
  return index % 16 == 1 && index / 16 < stats.stored_fabrics ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
esp_err_t nvs_erase_key(nvs_handle_t handle, const char *key) {
  assert(handle == 77 && strlen(key) < sizeof(stats.last_erased));
  if (!stats.erased++)
    strcpy(stats.first_erased, key);
  strcpy(stats.last_erased, key);
  return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t handle) {
  assert(handle == 77);
  return ESP_OK;
}
void nvs_close(nvs_handle_t handle) {
  assert(handle == 77 || handle == 78);
  stats.closes += handle == 77;
}

/* The rule that keeps Matter's storage from running out (main/matter_store_rule.h), applied to
 * the statistics of the partition the map gives Matter (main/matter_storage_guard.h). The
 * figures are those of tools/nvs_sizing.py; tests/nvs_sizing_test.py derives them. */
static void guard(void) {
  const char *label = "coredump";
  /* Reserve with no fabric, and what each fabric adds. */
  unsigned base = 13 * 15 + 32 + 20 + 24 + 55;
  matter_store_state_t state;
  size_t available;
  memset(&stats, 0, sizeof(stats));
  stats.pages = 16;
  /* Until it is told, the rule assumes the largest number of fabrics. */
  stats.available = 1000;
  assert(matter_storage_read(&state, &available) && stats.calls == 1 &&
         !strcmp(stats.label, label));
  assert(state.pages == stats.pages && state.fabrics == 8 && available == 1000);
  assert(matter_store_reserve(&state) == base + 8 * 24);
  for (unsigned fabrics = 0; fabrics <= 8; ++fabrics) {
    matter_storage_set_fabrics(fabrics);
    unsigned reserve = base + 24 * fabrics;
    assert(matter_storage_read(&state, &available) && matter_store_reserve(&state) == reserve);
    /* One more fabric: its records, the reserve with it, and working room for all. */
    stats.available = 73 + reserve + 24 + 32 * (fabrics + 1);
    assert(matter_storage_room_for_fabric() == (fabrics < 8));
    stats.available -= 1;
    assert(!matter_storage_room_for_fabric());
    /* An update and a commit: the stack's own records and one commit, and for the update what
     * the access-control entries may still take. */
    stats.available = reserve - 24;
    assert(matter_storage_room_for_update(0) && matter_storage_room_for_commit());
    stats.available -= 1;
    assert(!matter_storage_room_for_update(0) &&
           (matter_storage_room_for_commit() == (fabrics > 0)));
    assert(matter_storage_room_for_update(1) == (fabrics > 0));
    stats.available = reserve - 24 - 24 * fabrics;
    assert(matter_storage_room_for_update(24 * fabrics) && matter_storage_room_for_update(1000) &&
           matter_storage_room_for_commit());
    stats.available -= 1;
    assert(!matter_storage_room_for_update(1000) && !matter_storage_room_for_commit());
  }
  /* Statistics that cannot be read are no evidence of room. */
  stats.available = 100000;
  stats.result = 7;
  assert(!matter_storage_room_for_fabric() && !matter_storage_room_for_update(1000) &&
         !matter_storage_room_for_commit() && !matter_storage_read(&state, &available));
  assert(matter_storage_prepare_start() == MATTER_STORAGE_UNREADABLE);
  stats.result = ESP_OK;
  /* Before the stack starts the rule is told the fabrics found on flash: none when the stack
   * has never started on this store, the largest number when that cannot be established. */
  for (unsigned fabrics = 0; fabrics <= 10; ++fabrics) {
    stats.stored_fabrics = fabrics;
    stats.lookups = 0;
    stats.available = 100000;
    assert(matter_storage_prepare_start() == MATTER_STORAGE_HEALTHY && stats.lookups == 254);
    assert(matter_storage_read(&state, &available) && state.fabrics == (fabrics < 8 ? fabrics : 8));
  }
  stats.open_result = ESP_ERR_NVS_NOT_FOUND;
  assert(matter_storage_prepare_start() == MATTER_STORAGE_HEALTHY);
  assert(matter_storage_read(&state, &available) && state.fabrics == 0);
  stats.open_result = 7;
  assert(matter_storage_prepare_start() == MATTER_STORAGE_HEALTHY);
  assert(matter_storage_read(&state, &available) && state.fabrics == 8);
  stats.open_result = ESP_OK;
  /* Healthy with the reserve of those fabrics; below it nothing is touched while the stack's
   * own writes are sure of room; below that the stored subscriptions go. */
  stats.stored_fabrics = 2;
  stats.available = base + 2 * 24;
  assert(matter_storage_prepare_start() == MATTER_STORAGE_HEALTHY);
  stats.available -= 1;
  assert(matter_storage_prepare_start() == MATTER_STORAGE_BELOW_RESERVE && !stats.opens);
  stats.available = base - 24 - 55;
  assert(matter_storage_prepare_start() == MATTER_STORAGE_BELOW_RESERVE && !stats.opens);
  stats.available -= 1;
  assert(matter_storage_prepare_start() == MATTER_STORAGE_SHED && stats.opens == 1 &&
         stats.closes == 1);
  assert(!strcmp(stats.opened_label, label) && !strcmp(stats.opened_namespace, "CHIP_KVS"));
  assert(stats.erased == 24 && !strcmp(stats.first_erased, "g/su/0") &&
         !strcmp(stats.last_erased, "g/su/17"));
  matter_storage_set_fabrics(8);
}

/* The rule itself: which writes it classes how, what they cost, and what it lets through. */
static void rule(void) {
  matter_store_state_t stock = {16, 2}, small = {6, 1};
  unsigned reserve = matter_store_reserve(&stock);
  static const struct {
    const char *ns, *key;
    size_t bytes;
    matter_store_class_t class_;
  } keys[] = {
      {"chip-config", "reg-location", 0, MATTER_STORE_MUST},
      {"chip-counters", "reboot-count", 0, MATTER_STORE_MUST},
      {"esp_matter_kvs", "AQEAAAAGAAAAAA", 0, MATTER_STORE_MUST},
      {"node", "x", 0, MATTER_STORE_MUST},
      /* A namespace that is not Matter's is not Matter's to refuse. */
      {"nvs.net80211", "sta.ssid", 36, MATTER_STORE_MUST},
      {"CHIP_KVS", "g/fidx", 28, MATTER_STORE_MUST},
      {"CHIP_KVS", "g/lkgt", 18, MATTER_STORE_MUST},
      {"CHIP_KVS", "g/gdc", 4, MATTER_STORE_MUST},
      {"CHIP_KVS", "g/gcc", 4, MATTER_STORE_MUST},
      {"CHIP_KVS", "g/im/ec", 8, MATTER_STORE_MUST},
      {"CHIP_KVS", "g/sum", 2, MATTER_STORE_MUST},
      {"CHIP_KVS", "g/fs/c", 36, MATTER_STORE_COMMIT},
      {"CHIP_KVS", "f/1/n", 400, MATTER_STORE_MUST},
      {"CHIP_KVS", "f/fe/i", 400, MATTER_STORE_MUST},
      {"CHIP_KVS", "f/2/r", 400, MATTER_STORE_MUST},
      {"CHIP_KVS", "f/2/m", 44, MATTER_STORE_MUST},
      {"CHIP_KVS", "f/2/o", 109, MATTER_STORE_MUST},
      {"CHIP_KVS", "f/2/ac/0/3", 103, MATTER_STORE_MUST},
      {"CHIP_KVS", "f/2/vvsc", 400, MATTER_STORE_STRICT},
      {"CHIP_KVS", "f/2/vvs", 85, MATTER_STORE_STRICT},
      {"CHIP_KVS", "f/2/k/0", 120, MATTER_STORE_STRICT},
      {"CHIP_KVS", "f/2/gk/3", 14, MATTER_STORE_STRICT},
      {"CHIP_KVS", "f/2/g/1f/e/1", 10, MATTER_STORE_STRICT},
      {"CHIP_KVS", "f/2/g/1f", 36, MATTER_STORE_CHAIN2},
      {"CHIP_KVS", "f/2/g", 30, MATTER_STORE_CHAIN2},
      {"CHIP_KVS", "g/gfl", 9, MATTER_STORE_CHAIN2},
      {"CHIP_KVS", "g/sri", 366, MATTER_STORE_CHAIN2},
      {"CHIP_KVS", "g/bt", 15, MATTER_STORE_CHAIN2},
      {"CHIP_KVS", "g/bt/1f", 44, MATTER_STORE_STRICT},
      {"CHIP_KVS", "g/su/17", 4242, MATTER_STORE_STRICT},
      {"CHIP_KVS", "g/a/0/28/5", 33, MATTER_STORE_STRICT},
      {"CHIP_KVS", "g/ts/tz", 182, MATTER_STORE_STRICT},
      {"CHIP_KVS", "g/o/dp", 154, MATTER_STORE_STRICT},
      {"CHIP_KVS", "g/something/new", 8, MATTER_STORE_STRICT},
      {"CHIP_KVS", "f/x", 8, MATTER_STORE_STRICT},
      {"CHIP_KVS", "wifi-ssid", 32, MATTER_STORE_STRICT},
      /* Hashed keys: a session's state, and the link that follows it. */
      {"CHIP_KVS", "0123456789abcde", 74, MATTER_STORE_STRICT},
      {"CHIP_KVS", "0123456789abcde", 19, MATTER_STORE_CHAIN1},
      {"CHIP_KVS", "0123456789abcde", 32, MATTER_STORE_CHAIN1},
      {"CHIP_KVS", "0123456789abcde", 33, MATTER_STORE_STRICT},
      /* Not hashed: another length, or not hexadecimal digits in lower case. */
      {"CHIP_KVS", "0123456789abcd", 19, MATTER_STORE_STRICT},
      {"CHIP_KVS", "0123456789ABCDE", 19, MATTER_STORE_STRICT},
      {"CHIP_KVS", "0123456789abcdef", 19, MATTER_STORE_STRICT},
      /* The longest key that is stored as it is: fifteen characters. */
      {"CHIP_KVS", "f/fe/g/ffff/e/1", 10, MATTER_STORE_STRICT},
  };
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
    assert(matter_store_classify(matter_store_namespace(keys[i].ns), keys[i].key, MATTER_STORE_BLOB,
                                 keys[i].bytes) == keys[i].class_);
  /* Entries: tools/nvs_sizing.py entries(). */
  assert(matter_store_entries(MATTER_STORE_INT, 0) == 1 &&
         matter_store_entries(MATTER_STORE_STR, 16) == 2 &&
         matter_store_entries(MATTER_STORE_STR, 31) == 2 &&
         matter_store_entries(MATTER_STORE_STR, 32) == 3);
  assert(matter_store_entries(MATTER_STORE_BLOB, 0) == 2 &&
         matter_store_entries(MATTER_STORE_BLOB, 1) == 3 &&
         matter_store_entries(MATTER_STORE_BLOB, 400) == 15 &&
         matter_store_entries(MATTER_STORE_BLOB, 4242) == 135);
  /* A blob over 400 bytes may be split and then pays a chunk header per further page. */
  assert(matter_store_cost(MATTER_STORE_BLOB, 400, 16) == 15 &&
         matter_store_cost(MATTER_STORE_BLOB, 401, 16) == 15 + 12 &&
         matter_store_cost(MATTER_STORE_BLOB, 4242, 16) == 135 + 14 &&
         matter_store_cost(MATTER_STORE_BLOB, 4242, 6) == 135 + 4);
  /* Room that guarantees placement: an integer anywhere; a span when one page must have it. */
  assert(matter_store_placement(MATTER_STORE_INT, 0, 16) == 1 &&
         matter_store_placement(MATTER_STORE_BLOB, 4, 16) == 16 &&
         matter_store_placement(MATTER_STORE_BLOB, 400, 16) == 196 &&
         matter_store_placement(MATTER_STORE_STR, 16, 16) == 16 &&
         matter_store_placement(MATTER_STORE_BLOB, 486, 16) == 32 + 195 &&
         matter_store_placement(MATTER_STORE_BLOB, 1904, 6) == 66 + 65);
  /* The floor places every record the stack replaces for itself. */
  /* It follows the size of the partition: 13 entries a page can strand, and the largest record. */
  assert(matter_store_floor(&stock) == 13 * 15 + 32 && matter_store_floor(&small) == 13 * 5 + 32);
  assert(matter_store_placement(MATTER_STORE_BLOB, 486, 16) <= matter_store_floor(&stock));
  assert(reserve == 227 + 20 + 24 + 55 + 48 &&
         matter_store_reserve(&small) == 97 + 20 + 24 + 55 + 24);
  /* A must-succeed write always goes on. */
  assert(matter_store_admit_write(&stock, MATTER_STORE_MUST, MATTER_STORE_BLOB, 400, 0, 0));
  /* Growth stops at the reserve; the later records of an operation may go one and two steps
   * further; a replacement that does not grow only needs to be placeable. */
  assert(matter_store_admit_write(&stock, MATTER_STORE_STRICT, MATTER_STORE_BLOB, 64, 0,
                                  reserve + 4) &&
         !matter_store_admit_write(&stock, MATTER_STORE_STRICT, MATTER_STORE_BLOB, 64, 0,
                                   reserve + 3));
  assert(matter_store_admit_write(&stock, MATTER_STORE_STRICT, MATTER_STORE_BLOB, 64, 3,
                                  reserve + 1) &&
         !matter_store_admit_write(&stock, MATTER_STORE_STRICT, MATTER_STORE_BLOB, 64, 3, reserve));
  assert(matter_store_admit_write(&stock, MATTER_STORE_CHAIN1, MATTER_STORE_BLOB, 19, 0,
                                  reserve - 8 + 3) &&
         !matter_store_admit_write(&stock, MATTER_STORE_CHAIN1, MATTER_STORE_BLOB, 19, 0,
                                   reserve - 8 + 2));
  assert(matter_store_admit_write(&stock, MATTER_STORE_CHAIN2, MATTER_STORE_BLOB, 36, 0,
                                  reserve - 24 + 4) &&
         !matter_store_admit_write(&stock, MATTER_STORE_CHAIN2, MATTER_STORE_BLOB, 36, 0,
                                   reserve - 24 + 3));
  /* The session index when it first passes 400 bytes and may be split from then on. */
  assert(matter_store_admit_write(&stock, MATTER_STORE_CHAIN2, MATTER_STORE_BLOB, 406, 15,
                                  reserve - 24 + 12) &&
         !matter_store_admit_write(&stock, MATTER_STORE_CHAIN2, MATTER_STORE_BLOB, 406, 15,
                                   reserve - 24 + 11));
  assert(matter_store_admit_write(&stock, MATTER_STORE_STRICT, MATTER_STORE_BLOB, 64, 4, 31) &&
         !matter_store_admit_write(&stock, MATTER_STORE_STRICT, MATTER_STORE_BLOB, 64, 4, 30) &&
         matter_store_admit_write(&stock, MATTER_STORE_STRICT, MATTER_STORE_BLOB, 64, 9, 31));
  /* Nothing refusable is started that NVS might not finish, whatever it replaces. */
  assert(!matter_store_admit_write(&stock, MATTER_STORE_CHAIN2, MATTER_STORE_BLOB, 366, 14, 180) &&
         matter_store_admit_write(&stock, MATTER_STORE_CHAIN2, MATTER_STORE_BLOB, 366, 14, 181));
  /* A fabric: its records, the reserve with it, and the allowance for every fabric. */
  assert(matter_store_admit_fabric(&stock, 73 + (reserve + 24) + 3 * 32) &&
         !matter_store_admit_fabric(&stock, 73 + (reserve + 24) + 3 * 32 - 1));
  assert(matter_store_admit_fabric(&small, 73 + (matter_store_reserve(&small) + 24) + 2 * 32) &&
         !matter_store_admit_fabric(&small, 73 + (matter_store_reserve(&small) + 24) + 2 * 32 - 1));
  /* The commit marker: only with room for a whole commit. */
  assert(matter_store_admit_write(&stock, MATTER_STORE_COMMIT, MATTER_STORE_BLOB, 36, 0,
                                  227 + 20 + 55) &&
         !matter_store_admit_write(&stock, MATTER_STORE_COMMIT, MATTER_STORE_BLOB, 36, 0,
                                   227 + 20 + 54));
}

static const char *const role_names[STORAGE_ROLE_COUNT] = {
    "system",          "wifi_journal", "factory",           "xiaomi",     "matter_config",
    "matter_counters", "matter_kvs",   "matter_attributes", "mcu_images", "stock_records"};

static void dump(void) {
  printf("{\"places\": {");
  for (int role = 0; role < STORAGE_ROLE_COUNT; ++role) {
    const storage_place_t *place = storage_map_place((storage_role_t)role);
    printf("%s\"%s\": {\"label\": ", role ? ", " : "", role_names[role]);
    if (place->label)
      printf("\"%s\"", place->label);
    else
      printf("null");
    printf(", \"type\": %u, \"subtype\": %u, \"access\": %d, \"nvs_label\": ", place->type,
           place->subtype, (int)place->access);
    const char *label = storage_map_nvs_label((storage_role_t)role);
    if (label)
      printf("\"%s\"", label);
    else
      printf("null");
    printf("}");
  }
  printf("}, \"registered\": ");
  memset(top, 0xFF, sizeof(top));
  flash = stock_flash;
  flash_count = sizeof(stock_flash) / sizeof(stock_flash[0]);
  (void)storage_map_init_matter();
  if (is_registered)
    printf("{\"label\": \"%s\", \"type\": %d, \"subtype\": %d, \"offset\": %u, \"size\": %u}",
           registered.label, registered.type, registered.subtype, (unsigned)registered.address,
           (unsigned)registered.size);
  else
    printf("null");
  printf("}\n");
}

static void expect_label(storage_role_t role, const char *label) {
  const char *actual = storage_map_nvs_label(role);
  assert(actual && !strcmp(actual, label));
  assert(storage_map_place(role)->access == STORAGE_NVS);
}

static void common(void) {
  /* The Wi-Fi library, the PHY and the application's own namespaces use the default NVS
   * partition, which ESP-IDF fixes to the label "nvs": the map must agree. */
  expect_label(STORAGE_SYSTEM, "nvs");
  for (int role = -1; role <= STORAGE_ROLE_COUNT; ++role) {
    const storage_place_t *place = storage_map_place((storage_role_t)role);
    assert(place);
    bool known = role >= 0 && role < STORAGE_ROLE_COUNT;
    assert(known || place->access == STORAGE_ABSENT);
    assert((place->access == STORAGE_ABSENT) == (place->label == NULL));
    /* Only NVS places have an NVS label, so nothing else can be opened for writing by label. */
    assert((storage_map_nvs_label((storage_role_t)role) != NULL) == (place->access == STORAGE_NVS));
    if (place->label)
      assert(strcmp(place->label, "minvs") || place->access == STORAGE_READ_ONLY);
  }
  memset(&calls, 0, sizeof(calls));
  assert(storage_map_init_system() == ESP_OK);
  assert(calls.default_inits == 1 && !calls.label_inits && !calls.pointer_inits && !calls.lookups);
  calls.result = 7;
  assert(storage_map_init_system() == 7);
}

/* What `minvs` holds in this model: a pattern no erase or write of the map may disturb. */
static void fill_top(uint8_t device_fill) {
  memset(top, device_fill, 0x5000);
  for (size_t i = 0x5000; i < TOP_BYTES; ++i)
    top[i] = (uint8_t)(0xA5 ^ i);
}
static void expect_minvs_untouched(void) {
  for (size_t i = 0x5000; i < TOP_BYTES; ++i)
    assert(top[i] == (uint8_t)(0xA5 ^ i));
}
static unsigned foreign_logs;
static uint8_t foreign_first[16];
static uint32_t foreign_crc;
void storage_map_test_foreign(const uint8_t first[16], uint32_t crc) {
  ++foreign_logs;
  memcpy(foreign_first, first, sizeof(foreign_first));
  foreign_crc = crc;
}
static uint32_t crc32_of(const uint8_t *data, size_t size) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit)
      crc = crc & 1 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
  }
  return ~crc;
}
static bool device_is_erased(void) {
  for (size_t i = 0; i < 0x5000; ++i)
    if (top[i] != 0xFF)
      return false;
  return true;
}
static void set_page_state(unsigned page, uint32_t state) {
  memcpy(&top[page * 0x1000], &state, sizeof(state));
}
/* One start of the map on the stock flash; returns what storage_map_init_matter() did. */
static esp_err_t start(void) {
  esp_err_t result_of_nvs = calls.result, read_result = calls.read_result;
  unsigned erase_fails_after = calls.erase_fails_after;
  memset(&calls, 0, sizeof(calls));
  calls.result = result_of_nvs;
  calls.read_result = read_result;
  calls.erase_fails_after = erase_fails_after;
  return storage_map_init_matter();
}
static void expect_both_initialised(void) {
  /* The device records first, by the pointer the registration returned; then `coredump`, which
   * is not an NVS partition in the table and is found by type and subtype. Never `minvs`. */
  assert(calls.lookups == 1 && calls.pointer_inits == 2 && !calls.label_inits &&
         !calls.default_inits);
  assert(calls.pointers[0] == &registered && calls.pointers[1] == &stock_flash[7]);
  assert(!strcmp(calls.pointers[1]->label, "coredump") && calls.pointers[1]->size == 0x10000);
  expect_minvs_untouched();
}

static void stock(void) {
  flash = stock_flash;
  flash_count = sizeof(stock_flash) / sizeof(stock_flash[0]);
  common();
  expect_label(STORAGE_WIFI_JOURNAL, "devrec");
  expect_label(STORAGE_FACTORY, "devrec");
  expect_label(STORAGE_XIAOMI, "devrec");
  expect_label(STORAGE_MATTER_CONFIG, "coredump");
  expect_label(STORAGE_MATTER_COUNTERS, "coredump");
  expect_label(STORAGE_MATTER_KVS, "coredump");
  expect_label(STORAGE_MATTER_ATTRIBUTES, "coredump");
  const storage_place_t *images = storage_map_place(STORAGE_MCU_IMAGES);
  assert(images->access == STORAGE_RAW && !strcmp(images->label, "mimcu") && images->type == 1 &&
         images->subtype == 0xFD);
  const storage_place_t *records = storage_map_place(STORAGE_STOCK_RECORDS);
  assert(records->access == STORAGE_READ_ONLY && !strcmp(records->label, "minvs") &&
         records->type == 1 && records->subtype == 0xFE);
  assert(!storage_map_nvs_label(STORAGE_STOCK_RECORDS) &&
         !storage_map_nvs_label(STORAGE_MCU_IMAGES));
  /* System storage is the default NVS partition and nothing else: no range is registered and
   * nothing is read or erased before the Matter roles are initialised. */
  assert(!calls.registrations && !calls.reads && !calls.erases && !is_registered);
  memset(&calls, 0, sizeof(calls));

  /* A table that is not the stock table is refused before anything is registered: `coredump`
   * elsewhere or of another size. */
  static const esp_partition_t moved[] = {{1, 0x02, 0x9000, 0x4000, "nvs"},
                                          {1, 0x03, 0x3E2000, 0x10000, "coredump"},
                                          {1, 0xFE, 0x3F8000, 0x4000, "minvs"}};
  static const esp_partition_t resized[] = {{1, 0x02, 0x9000, 0x4000, "nvs"},
                                            {1, 0x03, 0x3E3000, 0x11000, "coredump"},
                                            {1, 0xFE, 0x3F8000, 0x4000, "minvs"}};
  /* A flash without the partition (an unknown table may not have it): report it. */
  static const esp_partition_t other[] = {{1, 0x02, 0x9000, 0x4000, "nvs"},
                                          {1, 0x02, 0x3E3000, 0x10000, "coredump"},
                                          {1, 0x03, 0x3F8000, 0x4000, "minvs"}};
  /* `minvs` starting one sector lower than in the stock table: the registration itself refuses
   * the overlap, as ESP-IDF does, and nothing is read, erased or initialised. */
  static const esp_partition_t lower[] = {{1, 0x02, 0x9000, 0x4000, "nvs"},
                                          {1, 0x03, 0x3E3000, 0x10000, "coredump"},
                                          {1, 0xFE, 0x3F7000, 0x4000, "minvs"}};
  static const struct {
    const esp_partition_t *table;
    esp_err_t expected;
    unsigned registrations;
  } refused[] = {{moved, ESP_ERR_NOT_SUPPORTED, 0},
                 {resized, ESP_ERR_NOT_SUPPORTED, 0},
                 {other, ESP_ERR_NOT_FOUND, 0},
                 {lower, ESP_ERR_INVALID_ARG, 1}};
  fill_top(0x00);
  for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
    flash = refused[i].table;
    flash_count = 3;
    assert(start() == refused[i].expected);
    assert(calls.registrations == refused[i].registrations && !is_registered);
    assert(!calls.pointer_inits && !calls.label_inits && !calls.default_inits && !calls.reads &&
           !calls.erases);
    for (size_t byte = 0; byte < 0x5000; ++byte)
      assert(top[byte] == 0x00);
    expect_minvs_untouched();
  }
  flash = stock_flash;
  flash_count = sizeof(stock_flash) / sizeof(stock_flash[0]);

  /* First use, range holds foreign bytes, and the erase is interrupted after two sectors: the
   * start fails with nothing initialised. */
  calls.erase_fails_after = 2;
  assert(start() == ESP_ERR_INVALID_SIZE);
  assert(calls.registrations == 1 && is_registered && calls.erases == 1 && !calls.pointer_inits);
  /* The range is exactly the gap between `coredump` and `minvs`, and ends where `minvs` starts. */
  assert(registered.address == 0x3F3000 && registered.size == 0x5000 && registered.type == 1 &&
         registered.subtype == 0x02 && !strcmp(registered.label, "devrec"));
  assert(registered.address == stock_flash[7].address + stock_flash[7].size &&
         registered.address + registered.size == stock_flash[8].address);
  assert(top[0] == 0xFF && top[0x1FFF] == 0xFF && top[0x2000] == 0x00 && !device_is_erased());
  expect_minvs_untouched();
  /* The next start (the registration survives in this process, as it would not on a unit; a
   * second registration is not attempted) finds no NVS page and repeats the erase. */
  calls.erase_fails_after = 0;
  assert(start() == ESP_OK);
  assert(!calls.registrations && calls.erases == 1 && device_is_erased());
  expect_both_initialised();
  /* Erased flash: nothing to erase, nothing logged. */
  unsigned logs_before = foreign_logs;
  assert(start() == ESP_OK);
  assert(foreign_logs == logs_before);
  assert(!calls.erases && device_is_erased());
  expect_both_initialised();
  /* A single byte that is not erased, anywhere, with no NVS page: foreign content. */
  for (size_t position = 0; position < 0x5000; position += 0x4FF) {
    fill_top(0xFF);
    top[position] = 0x7F;
    /* What goes is logged first: its first bytes and the CRC-32 of the range. */
    uint8_t first[16];
    memcpy(first, top, sizeof(first));
    uint32_t crc = crc32_of(top, 0x5000);
    unsigned logs = foreign_logs;
    assert(start() == ESP_OK);
    assert(foreign_logs == logs + 1 && foreign_crc == crc && !memcmp(foreign_first, first, 16));
    assert(calls.erases == 1 && device_is_erased());
    expect_both_initialised();
  }
  /* Once NVS has initialised any page, nothing is erased here again, whatever the other pages
   * hold: garbage, a torn page, or a page state this code does not know. */
  static const uint32_t states[] = {0xFFFFFFFEu, 0xFFFFFFFCu, 0xFFFFFFF8u};
  for (size_t state = 0; state < 3; ++state)
    for (unsigned page = 0; page < 5; ++page) {
      fill_top(0x3C);
      set_page_state(page, states[state]);
      assert(start() == ESP_OK);
      assert(!calls.erases && top[page * 0x1000 + 4] == 0x3C);
      expect_both_initialised();
    }
  /* States NVS never leaves on flash by themselves do not count as its pages. */
  static const uint32_t foreign[] = {0xFFFFFFF0u, 0, 0xFFFFFFFDu, 0x7FFFFFFEu};
  for (size_t state = 0; state < 4; ++state) {
    fill_top(0xFF);
    set_page_state(4, foreign[state]);
    assert(start() == ESP_OK);
    assert(calls.erases == 1 && device_is_erased());
  }
  /* A read error is reported; nothing is erased or initialised on a guess. */
  fill_top(0x00);
  calls.read_result = ESP_ERR_INVALID_SIZE;
  assert(start() == ESP_ERR_INVALID_SIZE);
  assert(!calls.erases && !calls.pointer_inits && top[0] == 0x00);
  calls.read_result = ESP_OK;
  /* An NVS failure on either partition is reported as it is. */
  fill_top(0xFF);
  calls.result = 9;
  assert(start() == 9);
  assert(calls.pointer_inits == 1 && calls.pointers[0] == &registered);
  calls.result = ESP_OK;
  expect_minvs_untouched();
}

/* The raw flash of the MCU image store: `mimcu` and nothing else, and only where the stock
 * table has it. */
static void mcu_images(void) {
  uint8_t data[16], back[16];
  memset(data, 0x5A, sizeof(data));
  flash = stock_flash;
  flash_count = sizeof(stock_flash) / sizeof(stock_flash[0]);
  fill_top(0x77);
  assert(storage_map_place(STORAGE_MCU_IMAGES)->access == STORAGE_RAW);
  assert(storage_map_mcu_images_erase(0, 0x2000) == ESP_OK && mimcu_erases == 1);
  assert(storage_map_mcu_images_write(0x1FF0, data, 16) == ESP_OK && mimcu_writes == 1);
  assert(storage_map_mcu_images_read(0x1FF0, back, 16) == ESP_OK && !memcmp(data, back, 16));
  /* The last byte of the partition is the last byte that can be reached. */
  assert(storage_map_mcu_images_erase(0xFF000, 0x1000) == ESP_OK);
  assert(storage_map_mcu_images_write(0xFFFF0, data, 16) == ESP_OK);
  assert(storage_map_mcu_images_read(0xFFFF0, back, 16) == ESP_OK && !memcmp(data, back, 16));
  unsigned writes = mimcu_writes, erases = mimcu_erases, reads = mimcu_reads;
  /* Past the end, wrapping, and erases that are not whole sectors. */
  assert(storage_map_mcu_images_write(0xFFFF1, data, 16) == ESP_ERR_INVALID_SIZE);
  assert(storage_map_mcu_images_write(0x100000, data, 1) == ESP_ERR_INVALID_SIZE);
  assert(storage_map_mcu_images_read(0x100001, back, 0) == ESP_ERR_INVALID_SIZE);
  assert(storage_map_mcu_images_read(16, back, (size_t)-8) == ESP_ERR_INVALID_SIZE);
  assert(storage_map_mcu_images_erase(0xFF000, 0x2000) == ESP_ERR_INVALID_SIZE);
  assert(storage_map_mcu_images_erase(0x800, 0x1000) == ESP_ERR_INVALID_SIZE);
  assert(storage_map_mcu_images_erase(0, 0x800) == ESP_ERR_INVALID_SIZE);
  /* A table without the partition, or with it somewhere else or of another size. */
  static const esp_partition_t moved[] = {{1, 0xFD, 0x2E4000, 0x100000, "mimcu"}};
  static const esp_partition_t resized[] = {{1, 0xFD, 0x2E3000, 0xFF000, "mimcu"}};
  static const esp_partition_t renamed[] = {{1, 0xFD, 0x2E3000, 0x100000, "minvs"}};
  static const esp_partition_t retyped[] = {{1, 0xFE, 0x2E3000, 0x100000, "mimcu"}};
  static const struct {
    const esp_partition_t *table;
    esp_err_t expected;
  } refused[] = {{moved, ESP_ERR_NOT_SUPPORTED},
                 {resized, ESP_ERR_NOT_SUPPORTED},
                 {renamed, ESP_ERR_NOT_FOUND},
                 {retyped, ESP_ERR_NOT_FOUND}};
  for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
    flash = refused[i].table;
    flash_count = 1;
    assert(storage_map_mcu_images_read(0, back, 16) == refused[i].expected);
    assert(storage_map_mcu_images_write(0, data, 16) == refused[i].expected);
    assert(storage_map_mcu_images_erase(0, 0x1000) == refused[i].expected);
  }
  assert(writes == mimcu_writes && erases == mimcu_erases && reads == mimcu_reads);
  flash = stock_flash;
  flash_count = sizeof(stock_flash) / sizeof(stock_flash[0]);
  /* Nothing of this reached the device records or `minvs`. */
  for (size_t byte = 0; byte < 0x5000; ++byte)
    assert(top[byte] == 0x77);
  expect_minvs_untouched();
}

/* `minvs` is read where the stock table has it, inside its bounds, and nothing else. */
static void stock_records(void) {
  uint8_t back[16];
  flash = stock_flash;
  flash_count = sizeof(stock_flash) / sizeof(stock_flash[0]);
  fill_top(0x77);
  assert(storage_map_stock_records_read(0, back, 16) == ESP_OK && back[0] == 0xA5 &&
         back[15] == (uint8_t)(0xA5 ^ 0x500F));
  assert(storage_map_stock_records_read(0x3FF0, back, 16) == ESP_OK &&
         back[15] == (uint8_t)(0xA5 ^ 0x8FFF));
  assert(minvs_reads == 2);
  assert(storage_map_stock_records_read(0x3FF1, back, 16) == ESP_ERR_INVALID_SIZE);
  assert(storage_map_stock_records_read(0x4001, back, 0) == ESP_ERR_INVALID_SIZE);
  assert(storage_map_stock_records_read(16, back, (size_t)-8) == ESP_ERR_INVALID_SIZE);
  static const esp_partition_t moved[] = {{1, 0xFE, 0x3F7000, 0x4000, "minvs"}};
  static const esp_partition_t resized[] = {{1, 0xFE, 0x3F8000, 0x3000, "minvs"}};
  static const esp_partition_t retyped[] = {{1, 0x02, 0x3F8000, 0x4000, "minvs"}};
  static const struct {
    const esp_partition_t *table;
    esp_err_t expected;
  } refused[] = {{moved, ESP_ERR_NOT_SUPPORTED},
                 {resized, ESP_ERR_NOT_SUPPORTED},
                 {retyped, ESP_ERR_NOT_FOUND}};
  for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
    flash = refused[i].table;
    flash_count = 1;
    assert(storage_map_stock_records_read(0, back, 16) == refused[i].expected);
    assert(storage_map_stock_record_retire(0) == refused[i].expected);
  }
  assert(minvs_reads == 2 && !minvs_writes);
  flash = stock_flash;
  flash_count = sizeof(stock_flash) / sizeof(stock_flash[0]);
  expect_minvs_untouched();
  /* The one write: the flag of a live record, and only where one starts. */
  assert(storage_map_stock_record_retire(0x100) == ESP_ERR_INVALID_STATE);
  assert(storage_map_stock_record_retire(0x3FFE) == ESP_ERR_INVALID_SIZE && !minvs_writes);
  uint8_t kept[0x4000];
  memcpy(&top[0x5100], (const uint8_t[]){0x55, 0xAA, 0xFF}, 3);
  memcpy(kept, &top[0x5000], sizeof(kept));
  minvs_write_lost = true;
  assert(storage_map_stock_record_retire(0x100) == ESP_FAIL && minvs_writes == 1);
  minvs_write_lost = false;
  assert(storage_map_stock_record_retire(0x100) == ESP_OK && minvs_writes == 2);
  kept[0x102] = 0xFE;
  assert(!memcmp(kept, &top[0x5000], sizeof(kept)));
  assert(storage_map_stock_record_retire(0x100) == ESP_ERR_INVALID_STATE && minvs_writes == 2);
  fill_top(0x77);
}

int main(int argc, char **argv) {
  if (argc == 2 && !strcmp(argv[1], "--dump")) {
    dump();
    return 0;
  }
  stock();
  guard();
  rule();
  mcu_images();
  stock_records();
  printf("storage map: ok\n");
  return 0;
}
