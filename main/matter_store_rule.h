#pragma once
/* The rule that keeps Matter's storage from running out of space. Pure arithmetic over the
 * statistics of the NVS partition and the key of a write: no I/O, no allocation, no state.
 * main/matter_store_gate.c applies it to every write of the partition; tools/nvs_sizing.py holds
 * the same figures with their derivation and tests/nvs_sizing_test.py keeps the two equal.
 * docs/STORAGE_MAP.md, "The Matter store never runs out of space". */
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* NVS format (ESP-IDF nvs_flash): entries of a page, and the tail of a page that a blob which
 * does not fit there is not started in (Storage::writeMultiPageBlob). */
#define MATTER_STORE_PAGE_ENTRIES 126u
#define MATTER_STORE_STRANDED_ENTRIES 13u
#define MATTER_STORE_UNSPLIT_BLOB_BYTES 400u /* a blob up to this size is never split */

/* The reserve, in entries nvs_get_stats() reports as available. */
#define MATTER_STORE_REWRITE_ENTRIES 32u  /* largest record replaced on behalf of the stack */
#define MATTER_STORE_INTERNAL_ENTRIES 20u /* must-succeed records that can still appear */
#define MATTER_STORE_CHAIN_ENTRIES 24u    /* later writes of an operation that was admitted */
#define MATTER_STORE_CHAIN_STEP 8u        /* largest growth of one such later write */
#define MATTER_STORE_COMMIT_ENTRIES 55u   /* certificates, key and metadata of one commit */
#define MATTER_STORE_ACL_ENTRIES 24u      /* access-control entries of one fabric */
/* Admission of a fabric. */
#define MATTER_STORE_ADD_ENTRIES 73u    /* everything AddNOC and its commit write, at most */
#define MATTER_STORE_GROWTH_ENTRIES 32u /* working records of a typical fabric */
#define MATTER_STORE_MAX_FABRICS 8u
/* Stored subscriptions, g/su/<index>: CHIP_IM_MAX_NUM_SUBSCRIPTIONS, three per fabric. */
#define MATTER_STORE_MAX_SUBSCRIPTIONS (3u * MATTER_STORE_MAX_FABRICS)

typedef enum { MATTER_STORE_INT, MATTER_STORE_STR, MATTER_STORE_BLOB } matter_store_kind_t;

typedef enum {
  MATTER_STORE_NS_KVS,      /* CHIP_KVS: connectedhomeip's key-value store */
  MATTER_STORE_NS_INTERNAL, /* chip-config, chip-counters, esp_matter_kvs, node */
  MATTER_STORE_NS_OTHER     /* any other namespace: none is expected in Matter's partition */
} matter_store_namespace_t;

typedef enum {
  MATTER_STORE_MUST,   /* never refused: the reserve exists for these */
  MATTER_STORE_COMMIT, /* the commit marker: refused unless a whole commit has room */
  MATTER_STORE_STRICT, /* refused when it would grow into the reserve */
  MATTER_STORE_CHAIN1, /* a later write of an admitted operation: may use one step of the chain */
  MATTER_STORE_CHAIN2  /* a still later write: may use both steps */
} matter_store_class_t;

typedef struct {
  unsigned pages;   /* pages of the partition, the one NVS keeps free included */
  unsigned fabrics; /* fabrics in the fabric table, a pending one included */
} matter_store_state_t;

matter_store_namespace_t matter_store_namespace(const char *name);

/* `key` as NVS sees it: connectedhomeip's keys of 16 characters and more arrive hashed. */
matter_store_class_t matter_store_classify(matter_store_namespace_t ns, const char *key,
                                           matter_store_kind_t kind, size_t bytes);

/* Entries of one value stored on one page; `bytes` of a string excludes the terminator. */
unsigned matter_store_entries(matter_store_kind_t kind, size_t bytes);
/* The most a write can take: a blob that may be split pays a chunk header per further page. */
unsigned matter_store_cost(matter_store_kind_t kind, size_t bytes, unsigned pages);
/* Available entries with which NVS is certain to place the value, whatever the fragmentation. */
unsigned matter_store_placement(matter_store_kind_t kind, size_t bytes, unsigned pages);

/* What refusable writes must leave available. */
unsigned matter_store_reserve(const matter_store_state_t *state);
/* Available entries with which every must-succeed write is certain to be placed. */
unsigned matter_store_floor(const matter_store_state_t *state);

/* May this write proceed? `old_entries` is the matter_store_cost() of the value it replaces,
 * 0 if there is none. */
bool matter_store_admit_write(const matter_store_state_t *state, matter_store_class_t class_,
                              matter_store_kind_t kind, size_t bytes, unsigned old_entries,
                              size_t available);

/* May one more fabric be added (`state->fabrics` counts the fabrics that exist)? Beyond its own
 * records and the reserve, MATTER_STORE_GROWTH_ENTRIES per fabric must remain: room for what a
 * fabric stores after it was commissioned. */
bool matter_store_admit_fabric(const matter_store_state_t *state, size_t available);
/* May the operational credentials of an existing fabric be replaced? `acl_entries` is what the
 * access-control entries of all fabrics occupy now: that much of their share of the reserve is
 * already spent and need not be available. */
bool matter_store_admit_update(const matter_store_state_t *state, size_t available,
                               unsigned acl_entries);
/* May a commit start (the test the commit marker is given)? The stack's own records must find
 * room after it. */
bool matter_store_admit_commit(const matter_store_state_t *state, size_t available);

#ifdef __cplusplus
}
#endif
