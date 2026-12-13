#pragma once
/* The boot health check, as a state machine without any platform call:
 * main/boot_health.c binds it to the unit, tests/boot_health_test.c to a model with power
 * cuts. docs/BOOT_HEALTH.md describes it.
 *
 * An image is on trial until it has been confirmed healthy once. Being confirmed is a record
 * that names the image; without that record the image is on trial, whoever installed it. A trial
 * image that is not confirmed within BOOT_HEALTH_MAX_BOOTS starts selects the other application
 * slot, after checking that the image there is bootable, and restarts.
 *
 * Confirmed means two things: the unit works, and its owner still has a way to manage it without
 * a cable (boot_health_core_missing()). An image that works and cannot be reached is not kept. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOOT_HEALTH_ID_BYTES 8        /* leading bytes of the image's ELF SHA-256 */
#define BOOT_HEALTH_MAX_BOOTS 3       /* starts a trial image gets to become healthy */
#define BOOT_HEALTH_RECORD_BYTES 28   /* the stored record */
#define BOOT_HEALTH_LOCAL_SECONDS 60  /* a start has this long to work */
#define BOOT_HEALTH_REACH_SECONDS 300 /* and this long to be reachable as well */
#define BOOT_HEALTH_RETRY_SECONDS 300 /* between two tries of a selection that failed */

/* Persistent record (NVS, system partition). */
typedef struct {
  uint8_t confirmed[BOOT_HEALTH_ID_BYTES]; /* the image last confirmed healthy; zero: none */
  uint8_t trial[BOOT_HEALTH_ID_BYTES];     /* the image the count belongs to; zero: none */
  uint8_t boots;                           /* starts of that image without confirmation */
} boot_health_record_t;

/* Kept in RTC memory, which survives every reset but not a loss of power. It counts starts
 * before any storage is usable, and stops two images from handing the unit back and forth. */
typedef struct {
  uint32_t magic;
  uint8_t image[BOOT_HEALTH_ID_BYTES];    /* the image the fields below belong to */
  uint8_t rejected[BOOT_HEALTH_ID_BYTES]; /* the image that last gave the unit back; zero: none */
  uint8_t boots;
  uint8_t confirmed;
  uint8_t reserved[2];
  uint32_t check;
} boot_health_rtc_t;

/* What the state machine needs from the unit. Every function may fail; none is trusted to have
 * taken effect unless it says so. */
typedef struct {
  void *context;
  /* The stored record, BOOT_HEALTH_RECORD_BYTES; false when there is none or it cannot be read. */
  bool (*load)(void *context, uint8_t *bytes);
  bool (*store)(void *context, const uint8_t *bytes);
  /* The image in the other application slot passes the checks of boot_image_bootable(). */
  bool (*previous_bootable)(void *context);
  /* The image in the other slot is the one with this identifier. */
  bool (*previous_is)(void *context, const uint8_t *id);
  /* Make the other slot the one the bootloader starts; true once that is read back. */
  bool (*select_previous)(void *context);
  /* Tell a bootloader that tracks first boots that this image works; true when nothing had to be
   * told or the bootloader's state now says so. */
  bool (*acknowledge)(void *context);
  /* Does not return on a unit. */
  void (*restart)(void *context);
} boot_health_port_t;

typedef struct {
  const boot_health_port_t *port;
  boot_health_rtc_t *rtc;
  uint8_t image[BOOT_HEALTH_ID_BYTES];
  boot_health_record_t record;
  bool storage_ready; /* the record store may be used */
  bool pending;       /* on trial */
  /* The record names this image as confirmed: read so at the start, or written and read back by
   * the confirmation. A confirmation that holds in RTC memory alone lasts for this start only. */
  bool recorded;
  bool staying;       /* a way back was looked for in this start and not taken */
  bool alone;         /* because the previous slot holds nothing bootable */
  bool update;        /* the previous slot holds the image the record names as confirmed */
  bool select_failed; /* the way back was taken and otadata could not be written or read back */
  unsigned seconds;   /* of this start, as the last tick gave them */
  unsigned retry_at;  /* when a failed selection is tried again */
  /* Why the check restarts the unit, set just before port->restart(): the start that failed (its
   * number in the count; a way back follows the last one), what was missing (a boot_health_wait_t;
   * NOTHING: the image could not be confirmed although nothing was missing) and whether the other
   * slot was selected. */
  uint8_t start;
  uint8_t missing;
  bool back;
} boot_health_t;

/* What a start has shown so far. */
typedef struct {
  bool local;      /* Matter started, the station started, the MCU answered a full readback */
  bool configured; /* a Wi-Fi network is configured */
  bool addressed;  /* the station is associated with that network and has an IPv4 address */
  bool fabric;     /* at least one Matter fabric is commissioned */
  bool lan;        /* the MIIO LAN service runs with the unit's identity and token */
  bool answered;   /* in this start it answered a request authenticated with that token */
  /* A Matter commissioning window is open and advertised (on the network, Bluetooth LE or
   * both): a commissioner can reach the unit (owner's decision of 2026-12-09). */
  bool window;
} boot_health_evidence_t;

/* What a trial image still lacks. */
typedef enum {
  BOOT_HEALTH_NOTHING,
  BOOT_HEALTH_LOCAL,   /* the unit does not work yet */
  BOOT_HEALTH_NETWORK, /* nobody can reach it: no address, or nothing on it to talk to */
  BOOT_HEALTH_REQUEST, /* it is on the network; the holder of the token has not been heard yet */
} boot_health_wait_t;

/* First thing after reset, before anything that can fail: count the start in RTC memory. When
 * the count shows that this image has already had its starts, look for the way back at once. */
void boot_health_core_begin(boot_health_t *state, const boot_health_port_t *port,
                            boot_health_rtc_t *rtc, const uint8_t *image);
/* Once the record store is usable: decide whether the image is on trial, and write the count of
 * this start before anything else runs. */
void boot_health_core_storage_ready(boot_health_t *state);
/* The image did not earn its place in this start. Restarts, or selects the previous slot and
 * restarts; returns only when the image has to stay: the previous slot holds nothing bootable, or
 * it holds the image that gave the unit to this one. */
void boot_health_core_fail(boot_health_t *state);
/* The rule, without any effect. With no network configured, an update of this firmware (the
 * previous slot holds the confirmed image) is judged on working alone; any other image is not
 * reachable. Otherwise reachable is: an address, and on it either a fabric (its
 * administrators manage the unit and its network) or the LAN service. The LAN service counts
 * once the holder of the token was heard: in this start, or, when the previous slot holds the
 * confirmed image, in the trial of that image, which had the same token. */
boot_health_wait_t boot_health_core_missing(const boot_health_t *state,
                                            const boot_health_evidence_t *evidence);
/* Once a second while the image is on trial, `seconds` after the main loop began: confirms the
 * image when nothing is missing, and calls boot_health_core_fail() at the deadline. Without a
 * configured network no address can come in this start, so the deadline is the local one. */
boot_health_wait_t boot_health_core_tick(boot_health_t *state,
                                         const boot_health_evidence_t *evidence, unsigned seconds);

/* The owner asks for the other application slot (docs/BOOT_HEALTH.md, "Back to the other image
 * on request"). What the slot holds decides: */
typedef enum {
  BOOT_HEALTH_OTHER_STOCK,    /* the manufacturer's image, as recorded at the first start */
  BOOT_HEALTH_OTHER_PREVIOUS, /* a bootable image of this project; it will start on trial */
  BOOT_HEALTH_OTHER_TRIAL,    /* refused: the running image is on trial, or kept */
  BOOT_HEALTH_OTHER_NONE,     /* refused: nothing bootable */
  BOOT_HEALTH_OTHER_UNKNOWN,  /* another project's image that was not recorded as the stock one */
} boot_health_other_t;
/* `bootable`: the slot passes boot_image_bootable(); `ours`: its image is of this project;
 * `recorded`: it is the image recorded as the stock firmware at the first start. */
boot_health_other_t boot_health_core_other(const boot_health_t *state, bool bootable, bool ours,
                                           bool recorded);
/* Select the other slot for the next start, from a confirmed image only; `forget` (towards an
 * image of another project) then drops the confirmation from the record. True once selected. */
bool boot_health_core_leave(boot_health_t *state, bool forget);

/* Record encoding: magic, the three fields, CRC-32. Decoding rejects anything else. */
void boot_health_record_encode(const boot_health_record_t *record, uint8_t *bytes);
bool boot_health_record_decode(const uint8_t *bytes, boot_health_record_t *record);
uint32_t boot_health_crc32(const void *data, size_t size);

/* ---- Is an application slot bootable? ----
 * The checks the ESP-IDF bootloader makes before it starts an image, without the signature (the
 * manufacturer's application is not signed with this project's key): header magic, chip, segment
 * count and lengths inside the slot, the XOR checksum, and the appended SHA-256 digest when the
 * header announces one. */
typedef struct {
  void *context;
  bool (*read)(void *context, uint32_t offset, void *data, size_t size);
  void (*hash_start)(void *context);
  void (*hash_update)(void *context, const void *data, size_t size);
  void (*hash_finish)(void *context, uint8_t *digest); /* 32 bytes */
} boot_image_reader_t;
bool boot_image_bootable(const boot_image_reader_t *reader, uint32_t slot_bytes);
/* Offset of the ELF SHA-256 inside an application image built by ESP-IDF: image header, first
 * segment header, then the application descriptor. */
#define BOOT_IMAGE_ID_OFFSET (24 + 8 + 144)
/* The descriptor's version and project name (32 bytes each), at the same place. */
#define BOOT_IMAGE_VERSION_OFFSET (24 + 8 + 16)
#define BOOT_IMAGE_PROJECT_OFFSET (24 + 8 + 48)

/* ---- Which otadata sector to write, and what ----
 * `otadata` holds one 32-byte entry at the start of each of its two sectors. A bootloader that
 * knows nothing else starts slot (sequence - 1) % slots of the entry with the highest sequence
 * number whose CRC is right. The plan keeps the entry that makes the running slot start and
 * replaces the other with a higher sequence number that maps to the target slot, so a power cut
 * at any point leaves either the old choice or the new one. */
#define BOOT_OTADATA_ENTRY_BYTES 32
typedef struct {
  unsigned sector;                         /* 0 or 1: the sector to erase and write */
  uint8_t entry[BOOT_OTADATA_ENTRY_BYTES]; /* what to write at its start */
} boot_otadata_plan_t;
bool boot_otadata_plan(const uint8_t *first, const uint8_t *second, unsigned slots,
                       unsigned running_slot, unsigned target_slot, boot_otadata_plan_t *plan);
/* The slot the entries select by that rule, or -1 when neither has a valid CRC. */
int boot_otadata_selected(const uint8_t *first, const uint8_t *second, unsigned slots);

#ifdef __cplusplus
}
#endif
