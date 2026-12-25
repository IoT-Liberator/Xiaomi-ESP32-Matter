#pragma once
/* The 3H ESP32 build with MIIO extensions stores the signed project application,
 * the unit's original STM32 application and an EEPROM backup in separate regions
 * of `mimcu`. See docs/STORAGE_MAP.md for the layout and docs/MCU_UPDATE.md
 * for image checks and installation.
 *
 * A valid record has a complete header, a commit marker written last and content
 * matching the recorded SHA-256. Controller images also require a valid slot
 * header, vectors and CRC. The project application requires a valid signature
 * and a matching payload digest. Other records are treated as absent. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "purifier_profile.h"

#ifdef MIOT_HOST_TEST
typedef struct evp_md_ctx_st *stm32_update_sha_t;
#else
#include <psa/crypto.h>
typedef psa_hash_operation_t stm32_update_sha_t;
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  STM32_UPDATE_APP = 1,    /* this project's MCU firmware, as a slot image */
  STM32_UPDATE_STOCK = 2,  /* the unit's stock MCU firmware, as a slot image */
  STM32_UPDATE_EEPROM = 3, /* the unit's EEPROM, whole */
} stm32_update_kind_t;

/* On flash, from the start of the partition. Sector 0 is the label that makes the partition this
 * store's; each slot is one header sector followed by its content. tools/storage_layout.py
 * checks these figures against the partition. */
#define STM32_UPDATE_STORE_FORMAT 1u
/* 3H */
#define STM32_UPDATE_3H_IMAGE_MAX 0x34000u /* the MCU's primary slot */
#define STM32_UPDATE_3H_IMAGE_MIN 0x1001u  /* the stock bootloader's staging threshold */
#define STM32_UPDATE_3H_STOCK_OFFSET 0x36000u
#define STM32_UPDATE_3H_EEPROM_OFFSET 0x6B000u
#define STM32_UPDATE_3H_STORE_END 0x6E000u
/* 4, 4 Pro and Smartmi. A transfer file is the padded application, its 8-bit sum and XOR, and a CRC
 * that covers all of it. The original ESP32 firmware checks that CRC and does not send it to the
 * bootloader. This project's application has the 3H's 512-byte signed header in front of the same
 * file. An original file names its model in the application, the header names it by its kind. */
#define STM32_UPDATE_RAW_BYTES (PURIFIER_ZA1 ? 236695u : 227330u)
#define STM32_UPDATE_RAW_SENT (STM32_UPDATE_RAW_BYTES - 4u)
#define STM32_UPDATE_RAW_CODE (STM32_UPDATE_RAW_BYTES - 6u)
#define STM32_UPDATE_RAW_BASE (PURIFIER_ZA1 ? 0x08002000u : 0x08008000u)
#define STM32_UPDATE_RAW_RAM_END (PURIFIER_ZA1 ? 0x20010000u : 0x2000C000u)
/* 4 and 4 Pro */
#define STM32_UPDATE_4PRO_IMAGE_MAX 0x38000u
#define STM32_UPDATE_4PRO_STOCK_OFFSET 0x3A000u
#define STM32_UPDATE_4PRO_EEPROM_OFFSET 0x73000u
#define STM32_UPDATE_4PRO_STORE_END 0x76000u
/* Elite. The file is the CRC and the length of the application, the application, and a CRC over all
 * of that. Its length varies, and all of it is sent. */
#define STM32_UPDATE_ELITE_FRAME 12u
#define STM32_UPDATE_ELITE_MAX 229388u
/* Smartmi and Elite */
#define STM32_UPDATE_ZA1_IMAGE_MAX 0x3A000u
#define STM32_UPDATE_ZA1_STOCK_OFFSET 0x3C000u
#define STM32_UPDATE_ZA1_EEPROM_OFFSET 0x77000u
#define STM32_UPDATE_ZA1_STORE_END 0x7A000u
/* Of the unit at hand. */
#define STM32_UPDATE_BY_MODEL(name)                                                                \
  (PURIFIER_ZA1 || PURIFIER_MEB1 ? STM32_UPDATE_ZA1_##name                                         \
   : PURIFIER_RAW_LOADER         ? STM32_UPDATE_4PRO_##name                                        \
                                 : STM32_UPDATE_3H_##name)
#define STM32_UPDATE_IMAGE_MAX STM32_UPDATE_BY_MODEL(IMAGE_MAX)
#define STM32_UPDATE_IMAGE_MIN                                                                     \
  (PURIFIER_RAW_LOADER ? STM32_UPDATE_RAW_BYTES : STM32_UPDATE_3H_IMAGE_MIN)
#define STM32_UPDATE_STOCK_OFFSET STM32_UPDATE_BY_MODEL(STOCK_OFFSET)
#define STM32_UPDATE_EEPROM_OFFSET STM32_UPDATE_BY_MODEL(EEPROM_OFFSET)
#define STM32_UPDATE_STORE_END STM32_UPDATE_BY_MODEL(STORE_END)
#define STM32_UPDATE_SIGNED_KIND ((uint8_t)purifier_id) /* 1 is the 3H */
#define STM32_UPDATE_EEPROM_BYTES 0x2000u               /* FT24C64A */
#define STM32_UPDATE_APP_OFFSET 0x1000u

/* CRC of the stock bootloader's slot header: reflected 0xEDB88320, no final inversion. Start
 * with 0. */
uint32_t stm32_update_crc(uint32_t crc, const uint8_t *data, size_t size);

/* The first bytes of a slot image, before anything is stored: header length equal to `length`,
 * a CRC field that is not zero, a stack pointer in RAM and a reset vector inside the image.
 * `head` holds at least the first STM32_UPDATE_HEAD_BYTES bytes. */
#define STM32_UPDATE_HEAD_BYTES 0x210u
bool stm32_update_image_head(const uint8_t *head, uint32_t length);

/* The signature of this project's MCU firmware (docs/MCU_UPDATE.md, "Who made the image"). It
 * lives in the reserved bytes of the slot header, which the stock bootloader's CRC covers and
 * nothing else reads: at 0x008 a block of 0x80 bytes, little-endian,
 *   0x00 magic "MSIG", 0x04 format (16 bits) 1, 0x06 kind 1 (3H), 2 (Elite), 3 (4), 4 (4 Pro) or 5
 * (Smartmi), 0x07 algorithm 1, 0x08 version: major, minor, patch (16 bits each) and a zero
 * half-word, 0x10 build (32 bits), 0x14 length of the slot image, 0x18 key id (the first 8 bytes of
 * the SHA-256 of the public key), 0x20 SHA-256 of the image from 0x200 to its end, 0x40 signature
 * r, s; and from 0x088 to 0x1FF nothing but 0xFF. Algorithm 1 is ECDSA over P-256 of the SHA-256 of
 * the first 0x40 bytes of the block, r and s as 32 bytes each, big-endian. With the CRC, which is a
 * function of the rest, every byte of a signed image is fixed by the signature.
 *
 * The public key is compiled into the image: 65 bytes, the uncompressed point. The stock backup
 * carries no such block and needs none: its trust is the digest named when it was stored. */
#define STM32_UPDATE_SIGNED_OFFSET 0x008u
#define STM32_UPDATE_SIGNED_BYTES 0x80u
#define STM32_UPDATE_SIGNED_MESSAGE 0x40u
#define STM32_UPDATE_KEY_BYTES 65u
#ifdef MIOT_HOST_TEST
extern uint8_t stm32_update_signing_key[STM32_UPDATE_KEY_BYTES]; /* the test sets it */
#else
extern const uint8_t stm32_update_signing_key[STM32_UPDATE_KEY_BYTES]; /* generated by the build */
#endif

typedef struct {
  uint16_t major, minor, patch;
  uint32_t build;
  uint8_t signature[64]; /* r, s */
} stm32_update_signed_t;
/* The block of a signed image as it is, without checking the signature: `head` holds at least
 * the first STM32_UPDATE_SIGNED_OFFSET + STM32_UPDATE_SIGNED_BYTES bytes. */
bool stm32_update_image_signed(const uint8_t *head, stm32_update_signed_t *out);
/* What may be stored in a slot, from the first bytes alone, before the store is touched: for an
 * MCU image stm32_update_image_head(); for this project's firmware in addition a signature block
 * for `length` whose signature verifies with the key of this image. The digest inside the block is
 * checked against the content when the slot is committed, and at every verification. */
bool stm32_update_store_admit(stm32_update_kind_t kind, const uint8_t *head, uint32_t length);

/* True for a committed slot whose content was read back and has the recorded digest; for the slot
 * `app` in addition, whose signature block verifies and names the content's digest. */
bool stm32_update_store_verify(stm32_update_kind_t kind, uint32_t *length, uint8_t sha256[32]);

/* Writing a slot: begin (the slot is absent from here on), append in order, commit. The first
 * begin on a partition that does not carry this store's label erases the whole partition. Commit
 * writes the header and its marker only when all of this holds: every byte announced was
 * appended; the bytes appended have the digest given; the content read back from flash has it
 * too; and, for an MCU image, the content is a consistent slot image. With no digest it gives the
 * write up. Every begin that succeeded is followed by one commit. The digest of 32 zeros stands for
 * any content of this project's firmware: its signature names the content. */
typedef struct {
  stm32_update_kind_t kind;
  uint32_t length, written;
  stm32_update_sha_t sha; /* of the bytes as they were appended */
} stm32_update_writer_t;
bool stm32_update_store_begin(stm32_update_writer_t *writer, stm32_update_kind_t kind,
                              uint32_t length);
bool stm32_update_store_append(stm32_update_writer_t *writer, const uint8_t *data, size_t size);
bool stm32_update_store_commit(stm32_update_writer_t *writer, const uint8_t sha256[32]);
/* Content of a slot the caller has verified. */
bool stm32_update_store_read(stm32_update_kind_t kind, uint32_t offset, uint8_t *data, size_t size);

/* What may be offered to the MCU, and when: a stored MCU image that verifies now. This project's
 * firmware is offered only while the backup of the stock firmware verifies as well, unless the
 * caller states that the owner does without it. The length, the CRC of the slot header and the
 * digest are those of the verified image. */
bool stm32_update_store_offer(stm32_update_kind_t kind, bool without_backup, uint32_t *length,
                              uint32_t *crc, uint8_t sha256[32]);
/* The image source of the sender (stm32_update_sender.h); `context` is the kind as a pointer to
 * a stm32_update_kind_t. */
bool stm32_update_store_source(void *context, uint32_t offset, uint8_t *data, size_t size);

/* The first byte of a stored image that goes to the MCU, and how many follow it. */
uint32_t stm32_update_store_payload(stm32_update_kind_t kind, uint32_t length, uint32_t *offset);

#if PURIFIER_WITH_RAW_LOADER
/* These bootloaders have no second copy: a transfer that breaks leaves the MCU without an
 * application. The record of an update that may have started, in the sector after the store,
 * outlives a power cut. It names the image, and is void when that image no longer verifies. */
#define STM32_UPDATE_PENDING_OFFSET STM32_UPDATE_STORE_END
bool stm32_update_store_pending_set(stm32_update_kind_t kind, const uint8_t sha256[32]);
/* A record is there. Cheap, without looking at the image. */
bool stm32_update_store_pending_recorded(void);
bool stm32_update_store_pending(stm32_update_kind_t *kind);
bool stm32_update_store_pending_clear(void);
#endif

/* The CRC-32C (Castagnoli) of the EEPROM backup, when that slot verifies. */
bool stm32_update_store_eeprom_crc32c(uint32_t *crc32c);
/* One step of CRC-32C (Castagnoli, reflected) without the final inversion: start with
 * 0xFFFFFFFF and invert the end result. */
uint32_t stm32_update_crc32c(uint32_t crc, const uint8_t *data, size_t size);

/* The updater stores an EEPROM backup independently of the STM32 application.
 * Restoring the application neither compares nor writes the MCU's EEPROM.
 * Only NOT_CHECKED is returned. Values 1 through 4 are reserved. */
typedef enum {
  STM32_UPDATE_EEPROM_NOT_CHECKED = 0, /* current update and restore paths */
  STM32_UPDATE_EEPROM_SAME = 1,        /* reserved */
  STM32_UPDATE_EEPROM_DIFFERS = 2,     /* reserved */
  STM32_UPDATE_EEPROM_UNKNOWN = 3,     /* reserved */
  STM32_UPDATE_EEPROM_COUNTERS = 4,    /* reserved */
} stm32_update_eeprom_t;

/* What the MCU started after the bootloader acknowledged the end of a transfer
 * (docs/MIIO_EXTENSIONS.md section 7; docs/MCU_UPDATE.md, "After the transfer").
 * The end of the transfer alone says nothing of what runs. */
typedef enum {
  STM32_UPDATE_BOOT_NOT_RUN = 0,   /* no transfer reached its end */
  STM32_UPDATE_BOOT_WAITING = 1,   /* transferred; nothing heard from the MCU yet */
  STM32_UPDATE_BOOT_NOT_SEEN = 2,  /* transferred; nothing heard from the MCU within 60 s */
  STM32_UPDATE_BOOT_OBSERVED = 3,  /* a firmware answers; that it is the image sent is not shown:
                                      the stock firmware reports no image, and this project's
                                      did not (yet) report its own */
  STM32_UPDATE_BOOT_CONFIRMED = 4, /* this project's firmware, armed after the transfer, reports
                                      the length, CRC and version of the image sent */
  STM32_UPDATE_BOOT_MISMATCH = 5,  /* a firmware answers that is not the image sent */
} stm32_update_boot_t;

#ifdef __cplusplus
}
#endif
