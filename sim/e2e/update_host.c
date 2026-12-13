/* The ESP32's side of an MCU update as a host process, for the end-to-end update simulation
 * (docs/rust-rewrite/END_TO_END_SIMULATION.md). It is driven in lockstep with the simulated MCU:
 * one line on standard input per step, carrying the simulation's time and the bytes the MCU's
 * UART produced; one line back with the bytes to put on that UART.
 *
 * What runs here is the firmware's own code, compiled for the host and not reimplemented:
 *   main/stm32_update_store.c    the image store in `mimcu` (on tests/support's NOR flash model)
 *   main/stm32_update_link.c     the steps of the UART's owner: prepare, transfer, observe
 *   main/stm32_update_sender.c   `down update_fw` and the XMODEM sender
 *   main/miot_uart.c, main/miot_protocol.c, main/miot_map_3h.c, main/miot_lifecycle.c
 *                                the MIIO engine and its property map
 *   main/miot_ext.c              service 91 (docs/MIIO_EXTENSIONS.md): probe, image report
 *
 * What stands in for firmware code that is not built for the host:
 *   - the loop below is the service loop of main/mcu_port.c without FreeRTOS and the UART
 *     driver, in the same order: prepare, transfer or ingest, pump, transmit;
 *   - `watch` is stm32_update_link_watch() of main/mcu_port.c, with the same fields;
 *   - `install` does what main/stm32_update_job.cpp does before it asks for the UART.
 */
#include "miot_map_3h.h"
#include "miot_uart.h"
#include "miot_uart_ext.h"
#include "stm32_update_link.h"
#include "stm32_update_store.h"
#include "support/stm32_update/flash_model.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static stm32_update_link_t update;
static stm32_update_kind_t kind;
static stm32_update_link_phase_t phase = STM32_UPDATE_LINK_IDLE;
static uint8_t out[8192];
static size_t out_length;

static int write_uart(const void *data, size_t size) {
  if (out_length + size > sizeof out)
    return 0;
  memcpy(out + out_length, data, size);
  out_length += size;
  return 1;
}

static bool write_miio(void *context, const char *bytes, size_t size) {
  (void)context;
  return write_uart(bytes, size) != 0;
}

/* The bytes of one step to the MIIO engine. It reads text: a NUL byte from the MCU is dropped. */
static void ingest(uint32_t now, const uint8_t *bytes, size_t size) {
  char text[8192 + 1];
  size_t length = 0;
  for (size_t i = 0; i < size && length + 1 < sizeof text; ++i)
    if (bytes[i])
      text[length++] = (char)bytes[i];
  text[length] = 0;
  if (length)
    miot_uart_test_feed(text, now);
}

/* stm32_update_link_watch() of main/mcu_port.c. */
static stm32_update_boot_t watch(void) {
  miot_diagnostics_t diagnostics;
  stm32_update_mcu_t mcu;
  miot_ext_info_t info;
  memset(&diagnostics, 0, sizeof diagnostics);
  memset(&mcu, 0, sizeof mcu);
  miot_uart_get_diagnostics(&diagnostics);
  mcu.miio_ready = diagnostics.state == 0 && diagnostics.readback_seen;
  mcu.ext = miot_uart_ext_state(NULL);
  miot_uart_ext_info(&info);
  mcu.has_image = info.has_image;
  mcu.image_len = info.image_len;
  mcu.image_crc32 = info.image_crc32;
  snprintf(mcu.version, sizeof mcu.version, "%s", info.version);
  return stm32_update_link_observe(&update, &mcu);
}

/* stm32_update_link_peer_ready() of main/mcu_port.c. */
static bool peer_ready(void) {
  miot_diagnostics_t diagnostics;
  memset(&diagnostics, 0, sizeof diagnostics);
  miot_uart_get_diagnostics(&diagnostics);
  return !diagnostics.peer_starting;
}
static uint32_t handover_since;

/* One pass of the service loop of main/mcu_port.c. */
static void step(uint32_t now, const uint8_t *rx, size_t size) {
  if (phase == STM32_UPDATE_LINK_HANDOVER && (peer_ready() || now - handover_since >= 15000))
    phase = stm32_update_link_prepare(&update, now);
  if (phase == STM32_UPDATE_LINK_TRANSFER) {
    if (stm32_update_link_turn(&update, rx, size, now, write_uart)) {
      /* The MCU restarts, or never left: either way the MIIO engine starts from a fresh readback. */
      if (update.sender.phase == STM32_UPDATE_SENT || update.sender.peer_restarted)
        miot_uart_test_peer_restart(now);
      else {
        miot_uart_test_rx_loss(now);
        miot_uart_ext_restart();
      }
      phase = STM32_UPDATE_LINK_ENDED;
    }
    return;
  }
  ingest(now, rx, size);
  miot_uart_test_tick(now);
  if (phase == STM32_UPDATE_LINK_ENDED)
    (void)watch();
}

/* What the job does before it asks for the UART: verify from flash now, describe the image. */
static bool install(const char *what, uint32_t now) {
  stm32_update_begin_t begin;
  if (phase == STM32_UPDATE_LINK_HANDOVER || phase == STM32_UPDATE_LINK_TRANSFER)
    return false;
  kind = !strcmp(what, "stock") ? STM32_UPDATE_STOCK : STM32_UPDATE_APP;
  memset(&update, 0, sizeof update);
  if (!stm32_update_link_describe(&update, kind, false, &begin))
    return false;
  update.begin = begin;
  update.source = stm32_update_store_source;
  update.context = &kind;
  handover_since = now;
  phase = STM32_UPDATE_LINK_HANDOVER;
  return true;
}

/* The ESP32 starts: nothing in RAM survives, the store does. */
static void start(uint32_t now) {
  out_length = 0;
  memset(&update, 0, sizeof update);
  phase = STM32_UPDATE_LINK_IDLE;
  miot_uart_test_time(now);
  miot_uart_test_io(write_miio, NULL);
  if (!miot_map_init() || !miot_uart_start()) {
    fprintf(stderr, "the MIIO engine did not start\n");
    exit(1);
  }
}

static bool put(stm32_update_kind_t slot, const char *path) {
  static uint8_t image[STM32_UPDATE_IMAGE_MAX + 1];
  stm32_update_writer_t writer;
  uint8_t digest[32];
  FILE *file = fopen(path, "rb");
  size_t length = file ? fread(image, 1, sizeof image, file) : 0;
  if (file)
    fclose(file);
  if (!length || length > STM32_UPDATE_IMAGE_MAX)
    return false;
  flash_model_sha256(image, length, digest);
  return stm32_update_store_begin(&writer, slot, (uint32_t)length) &&
         stm32_update_store_append(&writer, image, length) &&
         stm32_update_store_commit(&writer, digest);
}

static int nibble(int c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

int main(int argc, char **argv) {
  static char input[2 * 8192 + 64];
  static uint8_t rx[8192];
  uint8_t key[STM32_UPDATE_KEY_BYTES];
  if (argc != 4 || strlen(argv[3]) != 2 * sizeof key) {
    fprintf(stderr,
            "usage: %s <signed slot image of this project's MCU firmware> <slot image of the stock "
            "stand-in> <public key it is signed with: 130 hexadecimal digits>\n",
            argv[0]);
    return 2;
  }
  for (size_t i = 0; i < sizeof key; ++i) {
    int high = nibble(argv[3][2 * i]), low = nibble(argv[3][2 * i + 1]);
    if (high < 0 || low < 0) {
      fprintf(stderr, "the key is 130 lower-case hexadecimal digits\n");
      return 2;
    }
    key[i] = (uint8_t)(high << 4 | low);
  }
  flash_model_power_on();
  /* The key of the ESP32's firmware: the one the MCU firmware was signed with. */
  flash_model_trust(key);
  flash_model_fill(0xFF);
  if (!put(STM32_UPDATE_APP, argv[1]) || !put(STM32_UPDATE_STOCK, argv[2])) {
    fprintf(stderr, "the store did not take an image\n");
    return 1;
  }
  start(0);
  while (fgets(input, sizeof input, stdin)) {
    char word[16], argument[16], path[256];
    unsigned long long now = 0;
    int used = 0;
    if (sscanf(input, "install %15s %llu", argument, &now) == 2) {
      puts(install(argument, (uint32_t)now) ? "ok" : "refused");
    } else if (sscanf(input, "restart %llu", &now) == 1) {
      start((uint32_t)now);
      puts("ok");
    } else if (sscanf(input, "eeprom %255s", path) == 1) {
      /* The backup of the MCU's EEPROM, stored as `miIO.ota` with `mcu_kind: eeprom` would. Nothing
       * asks for it any more (docs/MIIO_EXTENSIONS.md section 9): the store keeps it. */
      puts(put(STM32_UPDATE_EEPROM, path) ? "ok" : "refused");
    } else if (sscanf(input, "rekey %llu", &now) == 1) {
      /* The ESP32 starts with a firmware that trusts another key; the store keeps what it has. */
      flash_model_trust_new_key();
      start((uint32_t)now);
      puts("ok");
    } else if (sscanf(input, "%15s %llu %n", word, &now, &used) == 2 && !strcmp(word, "step")) {
      size_t size = 0;
      uint32_t generation = 0;
      miot_ext_state_t ext;
      miot_ext_info_t info;
      for (const char *p = input + used; nibble(p[0]) >= 0 && nibble(p[1]) >= 0 && size < sizeof rx;
           p += 2)
        rx[size++] = (uint8_t)(nibble(p[0]) << 4 | nibble(p[1]));
      out_length = 0;
      step((uint32_t)now, rx, size);
      ext = miot_uart_ext_state(&generation);
      miot_uart_ext_info(&info);
      for (size_t i = 0; i < out_length; ++i)
        printf("%02x", out[i]);
      printf("%s ext=%d gen=%" PRIu32 " caps=%" PRIu32 " phase=%d sender=%d error=%d started=%d "
             "percent=%u image=%s%" PRIu32 ",%08" PRIx32 " version=%s boot=%d\n",
             out_length ? "" : "-", (int)ext, generation, info.caps, (int)phase,
             (int)update.sender.phase, (int)update.sender.error,
             (int)stm32_update_sender_started(&update.sender),
             stm32_update_sender_percent(&update.sender), info.has_image ? "" : "-",
             info.image_len, info.image_crc32, info.version[0] ? info.version : "-",
             (int)update.boot);
    } else if (!strncmp(input, "quit", 4)) {
      break;
    } else {
      puts("?");
    }
    fflush(stdout);
  }
  return 0;
}
