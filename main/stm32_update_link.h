#pragma once
/* The MCU UART for the time of one MCU update: mcu_port.c, the owner of the UART, gives it to the
 * update sender and takes it back. Every MCU, stock or this project's firmware, is on MIIO and
 * takes an update the stock way: the sender answers its `get_down` with `down update_fw`, then the
 * stock bootloader takes the image over XMODEM (docs/MIIO_EXTENSIONS.md section 7,
 * docs/MCU_UPDATE.md). */
#include "miot_ext.h"
#include "stm32_update_sender.h"
#include "stm32_update_store.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  STM32_UPDATE_LINK_IDLE,
  STM32_UPDATE_LINK_HANDOVER, /* waiting for the port to give the UART to the sender */
  STM32_UPDATE_LINK_TRANSFER, /* the sender owns the UART */
  STM32_UPDATE_LINK_ENDED,    /* the sender finished: its phase and error say how */
  STM32_UPDATE_LINK_REFUSED,  /* the update did not start; the UART never changed hands */
} stm32_update_link_phase_t;

/* The verified image the store offers: its kind, length, the CRC the stock bootloader checks, its
 * digest and, for this project's firmware, the version of its signature block. */
typedef struct {
  stm32_update_kind_t kind;
  uint32_t len, crc32;
  uint32_t sent; /* bytes the bootloader gets: on the 4 Pro less than the file */
  uint8_t sha256[32];
  bool has_version;
  uint16_t major, minor, patch;
  uint32_t build;
} stm32_update_begin_t;

/* What the port knows of the MCU after the transfer. */
typedef struct {
  bool miio_ready;      /* the MIIO engine read the MCU's state since the transfer */
  miot_ext_state_t ext; /* the probe of service 91 since the transfer */
  bool has_image;       /* 91:4 */
  uint32_t image_len, image_crc32;
  char version[24]; /* 91:5, empty until read */
  bool refused;     /* it said `mcu_boot fail` since the transfer (Elite) */
} stm32_update_mcu_t;

/* Owned by the caller for the whole update, used by the UART task until the phase is ENDED or
 * REFUSED. The caller sets the image source. */
typedef struct {
  stm32_update_begin_t begin;
  stm32_update_sender_t sender;
  stm32_update_source_t source;
  void *context;
  bool way_back; /* kind stock */
  /* Kept for the API: nothing about the EEPROM is asked of the MCU any more
   * (docs/MIIO_EXTENSIONS.md section 9). */
  stm32_update_eeprom_t eeprom;
  stm32_update_boot_t boot;
  uint8_t refusals; /* of the MCU before the transfer */
} stm32_update_link_t;

/* What the job does before it asks for the UART: the image the store offers now
 * (stm32_update_store_offer()). `without_backup` is passed to the store. False when the store
 * offers nothing. */
bool stm32_update_link_describe(stm32_update_link_t *update, stm32_update_kind_t kind,
                                bool without_backup, stm32_update_begin_t *begin);

/* False while another update has the UART or before the link has started. */
bool stm32_update_link_start(stm32_update_link_t *update, const stm32_update_begin_t *begin);
/* False while the MCU has announced itself (`model`) and not polled since: it is starting, and
 * the hand-over waits for its first poll (main/mcu_port.c). */
bool stm32_update_link_peer_ready(void);
stm32_update_link_phase_t stm32_update_link_phase(void);
/* After ENDED or REFUSED: the caller's object is no longer used. */
void stm32_update_link_close(void);
/* After the transfer, from the job's task: stm32_update_link_observe() with what the port knows. */
stm32_update_boot_t stm32_update_link_watch(stm32_update_link_t *update);

/* The steps the owner of the UART takes for an update, without the UART itself
 * (main/stm32_update_link.c; host-tested with a model of the stock bootloader).
 *
 * Before the transfer, with the port lock held: the sender is started. Returns the phase that
 * follows. */
stm32_update_link_phase_t stm32_update_link_prepare(stm32_update_link_t *update, uint32_t now_ms);
/* One turn of the transfer: gives the received bytes to the sender and writes what it sends.
 * Returns true when the sender has finished, whichever way. */
bool stm32_update_link_turn(stm32_update_link_t *update, const uint8_t *rx, size_t size,
                            uint32_t now_ms, int (*write_fn)(const void *, size_t));

/* After the transfer, until the job stops asking: what the MCU started (docs/MIIO_EXTENSIONS.md
 * section 7). This project's firmware: armed, with 91:4 equal to the length and CRC of the image
 * sent and 91:5 to its version, is CONFIRMED; armed with anything else, or a stock answer to the
 * probe, is MISMATCH. The way back expects the stock firmware: armed is MISMATCH (this project's
 * firmware still runs), a stock answer is OBSERVED (the stock firmware has no image report). */
stm32_update_boot_t stm32_update_link_observe(stm32_update_link_t *update,
                                              const stm32_update_mcu_t *mcu);

/* "<major>.<minor>.<patch>+<build>", build as 8 lower-case hex digits: 91:5's spelling. */
void stm32_update_version_text(const stm32_update_begin_t *begin, char *out, size_t size);

#ifdef __cplusplus
}
#endif
