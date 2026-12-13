#include "matter_store_rule.h"
#include <string.h>

#define ENTRY_BYTES 32u

static unsigned blocks(size_t bytes) { return (unsigned)((bytes + ENTRY_BYTES - 1) / ENTRY_BYTES); }

matter_store_namespace_t matter_store_namespace(const char *name) {
  if (!strcmp(name, "CHIP_KVS"))
    return MATTER_STORE_NS_KVS;
  if (!strcmp(name, "chip-config") || !strcmp(name, "chip-counters") ||
      !strcmp(name, "esp_matter_kvs") || !strcmp(name, "node"))
    return MATTER_STORE_NS_INTERNAL;
  return MATTER_STORE_NS_OTHER;
}

static bool one_of(const char *key, const char *const *names) {
  for (; *names; ++names)
    if (!strcmp(key, *names))
      return true;
  return false;
}

/* Skips "<hex>/" and returns what follows, or NULL. */
static const char *after_hex(const char *text) {
  const char *end = text;
  while ((*end >= '0' && *end <= '9') || (*end >= 'a' && *end <= 'f'))
    ++end;
  return end != text && *end == '/' ? end + 1 : NULL;
}

/* connectedhomeip stores a key of 16 characters and more under the first 15 hexadecimal digits,
 * in lower case, of its SHA-1 (KeyValueStoreManagerImpl.cpp, HashIfLongKey). */
static bool hashed(const char *key) {
  size_t length = 0;
  for (; key[length]; ++length)
    if (!((key[length] >= '0' && key[length] <= '9') || (key[length] >= 'a' && key[length] <= 'f')))
      return false;
  return length == 15;
}

matter_store_class_t matter_store_classify(matter_store_namespace_t ns, const char *key,
                                           matter_store_kind_t kind, size_t bytes) {
  /* Written by the stack for itself, or by code that discards the error (esp-matter's attribute
   * store), or in a namespace that is not Matter's: none of them can be told "no". */
  static const char *const must[] = {"g/fidx",  "g/lkgt", "g/gdc", "g/gcc",
                                     "g/im/ec", "g/sum",  NULL};
  /* Heads and indexes that an admitted operation rewrites after its first record. */
  static const char *const chain[] = {"g/gfl", "g/sri", "g/bt", NULL};
  (void)kind;
  if (ns != MATTER_STORE_NS_KVS)
    return MATTER_STORE_MUST;
  if (!strcmp(key, "g/fs/c"))
    return MATTER_STORE_COMMIT;
  if (one_of(key, must))
    return MATTER_STORE_MUST;
  if (one_of(key, chain))
    return MATTER_STORE_CHAIN2;
  /* Of the keys long enough to be hashed, the session state (74 bytes at most, never under 54)
   * starts an operation and the link to it (19 at most) follows; a group's endpoint record
   * (10) is hashed only for fabric indexes and group numbers that make its key that long. */
  if (hashed(key))
    return bytes <= ENTRY_BYTES ? MATTER_STORE_CHAIN1 : MATTER_STORE_STRICT;
  if (key[0] == 'f' && key[1] == '/') {
    const char *rest = after_hex(key + 2);
    if (!rest)
      return MATTER_STORE_STRICT;
    /* Certificates, metadata and key: written by a commit that was admitted as a whole. */
    if (strlen(rest) == 1 && strchr("nirmo", rest[0]))
      return MATTER_STORE_MUST;
    /* Access control: the listener that stores an entry cannot report a failure. */
    if (!strncmp(rest, "ac/", 3))
      return MATTER_STORE_MUST;
    /* The group data of the fabric and one group: rewritten after a key set, a key mapping or an
     * endpoint was stored. */
    if (!strcmp(rest, "g"))
      return MATTER_STORE_CHAIN2;
    if (rest[0] == 'g' && rest[1] == '/' && !strchr(rest + 2, '/'))
      return MATTER_STORE_CHAIN2;
  }
  return MATTER_STORE_STRICT;
}

unsigned matter_store_entries(matter_store_kind_t kind, size_t bytes) {
  if (kind == MATTER_STORE_INT)
    return 1;
  if (kind == MATTER_STORE_STR)
    return 1 + blocks(bytes + 1);
  return 2 + blocks(bytes);
}

static bool splits(matter_store_kind_t kind, size_t bytes) {
  return kind == MATTER_STORE_BLOB && bytes > MATTER_STORE_UNSPLIT_BLOB_BYTES;
}

unsigned matter_store_cost(matter_store_kind_t kind, size_t bytes, unsigned pages) {
  unsigned cost = matter_store_entries(kind, bytes);
  if (splits(kind, bytes) && pages > 2) {
    unsigned further = blocks(bytes) - 1;
    cost += further < pages - 2 ? further : pages - 2;
  }
  return cost;
}

unsigned matter_store_placement(matter_store_kind_t kind, size_t bytes, unsigned pages) {
  unsigned data_pages = pages > 1 ? pages - 1 : 1;
  unsigned cost = matter_store_entries(kind, bytes);
  unsigned span, need;
  if (splits(kind, bytes))
    /* One page with room to start in, and the data plus a chunk header per page. */
    return matter_store_cost(kind, bytes, pages) + MATTER_STORE_STRANDED_ENTRIES * data_pages;
  /* Garbage collection hands out the page with the most unused entries: with more than
   * (span - 1) per page available, one page has the whole span. A blob's index entry may go
   * to another page. */
  span = kind == MATTER_STORE_BLOB ? cost - 1 : cost;
  need = (span - 1) * data_pages + 1;
  return need > cost ? need : cost;
}

unsigned matter_store_floor(const matter_store_state_t *state) {
  unsigned data_pages = state->pages > 1 ? state->pages - 1 : 1;
  return MATTER_STORE_STRANDED_ENTRIES * data_pages + MATTER_STORE_REWRITE_ENTRIES;
}

unsigned matter_store_reserve(const matter_store_state_t *state) {
  unsigned fabrics =
      state->fabrics < MATTER_STORE_MAX_FABRICS ? state->fabrics : MATTER_STORE_MAX_FABRICS;
  return matter_store_floor(state) + MATTER_STORE_INTERNAL_ENTRIES + MATTER_STORE_CHAIN_ENTRIES +
         MATTER_STORE_COMMIT_ENTRIES + MATTER_STORE_ACL_ENTRIES * fabrics;
}

bool matter_store_admit_commit(const matter_store_state_t *state, size_t available) {
  return available >=
         matter_store_floor(state) + MATTER_STORE_INTERNAL_ENTRIES + MATTER_STORE_COMMIT_ENTRIES;
}

bool matter_store_admit_write(const matter_store_state_t *state, matter_store_class_t class_,
                              matter_store_kind_t kind, size_t bytes, unsigned old_entries,
                              size_t available) {
  unsigned cost, growth, threshold;
  if (class_ == MATTER_STORE_MUST)
    return true;
  /* Never start a write NVS might not finish: a blob replacement that fails half-way can lose
   * the old value. */
  if (available < matter_store_placement(kind, bytes, state->pages))
    return false;
  if (class_ == MATTER_STORE_COMMIT)
    return matter_store_admit_commit(state, available);
  cost = matter_store_cost(kind, bytes, state->pages);
  growth = cost > old_entries ? cost - old_entries : 0;
  if (!growth)
    return true;
  threshold = matter_store_reserve(state);
  if (class_ == MATTER_STORE_CHAIN1)
    threshold -= MATTER_STORE_CHAIN_STEP;
  else if (class_ == MATTER_STORE_CHAIN2)
    threshold -= MATTER_STORE_CHAIN_ENTRIES;
  return available >= threshold + growth;
}

bool matter_store_admit_fabric(const matter_store_state_t *state, size_t available) {
  matter_store_state_t after = *state;
  if (state->fabrics >= MATTER_STORE_MAX_FABRICS)
    return false;
  after.fabrics = state->fabrics + 1;
  return available >= MATTER_STORE_ADD_ENTRIES + matter_store_reserve(&after) +
                          MATTER_STORE_GROWTH_ENTRIES * after.fabrics;
}

bool matter_store_admit_update(const matter_store_state_t *state, size_t available,
                               unsigned acl_entries) {
  /* The commit replaces records beside their old copies and may come out larger: it draws on
   * the part of the reserve that is kept for one commit, which must be whole, on top of what
   * the access-control entries may still take. */
  unsigned fabrics =
      state->fabrics < MATTER_STORE_MAX_FABRICS ? state->fabrics : MATTER_STORE_MAX_FABRICS;
  unsigned share = MATTER_STORE_ACL_ENTRIES * fabrics;
  unsigned remaining = acl_entries < share ? share - acl_entries : 0;
  return available >= matter_store_floor(state) + MATTER_STORE_INTERNAL_ENTRIES +
                          MATTER_STORE_COMMIT_ENTRIES + remaining;
}
