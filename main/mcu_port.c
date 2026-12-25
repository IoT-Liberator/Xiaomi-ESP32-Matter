#include "mcu_port.h"
#include "purifier_wire.h"

#include "autocurve_link.h"
#include "mcu_link.h"
#include "miot_map_3h.h"
#include "miot_uart.h"
#include "miot_uart_ext.h"
#include "miot_uart_external.h"
#include "stm32_update_link.h"

#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

/*
 * Owns UART_NUM_1 (TX GPIO17, RX GPIO16, 115200 8N1) in the image whose MCU runs this project's
 * firmware. Stock images keep miot_uart.c as the only owner. Bytes go to the MIIO engine, and to
 * nobody else but the update sender while an MCU update has the UART (stm32_update_link.h).
 *
 * ESP-IDF calls: uart_param_config, uart_set_pin, uart_driver_install, uart_driver_delete,
 * uart_write_bytes, uart_wait_tx_done, uart_read_bytes, uart_get_buffered_data_len,
 * uart_flush_input, xQueueReceive, uxQueueMessagesWaiting,
 * xQueueReset, xTaskCreate, xSemaphoreCreateRecursiveMutex, xSemaphoreTakeRecursive,
 * xSemaphoreGiveRecursive, vSemaphoreDelete, heap_caps_aligned_calloc, heap_caps_free,
 * esp_timer_get_time, ESP_LOGE.
 */

static const char *TAG = "mcu_port";
static SemaphoreHandle_t mutex;
static TaskHandle_t task;
static QueueHandle_t events;
/* The transmit staging buffer (MIOT_UART_TX_CAP bytes) is allocated once at init and never freed:
 * as a static object it would take room the image's static data segment does not have
 * (docs/SIZE_BUDGET.md). */
static uint8_t *tx_scratch;
#if CONFIG_MCU_MIIO_EXT || defined(MIOT_HOST_TEST)
/* The MCU update that has, or is about to have, the UART. The object is the caller's. */
static stm32_update_link_t *update;
static volatile uint8_t update_phase; /* stm32_update_link_phase_t */
static uint64_t handover_since;       /* when the job asked for the UART */

#endif
static uint64_t now_ms(void) {
  int64_t us = esp_timer_get_time();
  if (us <= 0)
    return 0;
  return (uint64_t)us / 1000u;
}

static void lock(void) { xSemaphoreTakeRecursive(mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGiveRecursive(mutex); }

void mcu_port_lock(void) { lock(); }
void mcu_port_unlock(void) { unlock(); }
uint64_t mcu_port_now_ms(void) { return now_ms(); }

bool mcu_port_mutation_pending(void) {
  return miot_uart_ext_set_pending(PURIFIER_POWER) || miot_uart_ext_set_pending(PURIFIER_MODE);
}

bool mcu_port_program(bool on, uint8_t mode, uint64_t expires) {
  if (now_ms() >= expires)
    return false;
  return on ? mcu_link_set_power_mode(true, mode) : mcu_link_set_power(false);
}

static int write_uart(const void *data, size_t len) {
  if (!len)
    return 1;
  if (uart_write_bytes(UART_NUM_1, data, len) != (int)len)
    return 0;
  return uart_wait_tx_done(UART_NUM_1, pdMS_TO_TICKS(100)) == ESP_OK;
}

/* Port lock is held. */
static void ingest(const uint8_t *bytes, size_t n, uint64_t now) {
  size_t txlen;
  (void)miot_uart_feed(bytes, n, (uint32_t)now);
  txlen = miot_uart_take_tx(tx_scratch, MIOT_UART_TX_CAP);
  if (txlen && !write_uart(tx_scratch, txlen))
    miot_uart_note_tx_fail();
}

#if CONFIG_MCU_MIIO_EXT || defined(MIOT_HOST_TEST)
bool stm32_update_link_start(stm32_update_link_t *request, const stm32_update_begin_t *begin) {
  bool ok;
  miot_diagnostics_t diagnostics;
  if (!mutex || !request || !begin)
    return false;
  miot_uart_get_diagnostics(&diagnostics);
  lock();
  ok = task && update_phase == STM32_UPDATE_LINK_IDLE;
  if (ok) {
    request->begin = *begin;
    request->refusals = diagnostics.update_refused;
    update = request;
    handover_since = now_ms();
    update_phase = STM32_UPDATE_LINK_HANDOVER;
  }
  unlock();
  return ok;
}

bool stm32_update_link_peer_ready(void) {
  miot_diagnostics_t diagnostics;
  memset(&diagnostics, 0, sizeof diagnostics);
  miot_uart_get_diagnostics(&diagnostics);
  return !diagnostics.peer_starting;
}

stm32_update_link_phase_t stm32_update_link_phase(void) {
  return (stm32_update_link_phase_t)update_phase;
}

void stm32_update_link_close(void) {
  lock();
  if (update_phase == STM32_UPDATE_LINK_ENDED || update_phase == STM32_UPDATE_LINK_REFUSED) {
    update = NULL;
    update_phase = STM32_UPDATE_LINK_IDLE;
  }
  unlock();
}

stm32_update_boot_t stm32_update_link_watch(stm32_update_link_t *request) {
  miot_diagnostics_t diagnostics;
  stm32_update_mcu_t mcu;
  stm32_update_boot_t seen;
  miot_ext_info_t info;
  if (!mutex || !request)
    return STM32_UPDATE_BOOT_NOT_RUN;
  memset(&diagnostics, 0, sizeof diagnostics);
  memset(&mcu, 0, sizeof mcu);
  miot_uart_get_diagnostics(&diagnostics);
  mcu.miio_ready = diagnostics.state == 0 && diagnostics.readback_seen;
  mcu.refused = diagnostics.update_refused != request->refusals;
  mcu.ext = miot_uart_ext_state(NULL);
  miot_uart_ext_info(&info);
  mcu.has_image = info.has_image;
  mcu.image_len = info.image_len;
  mcu.image_crc32 = info.image_crc32;
  snprintf(mcu.version, sizeof mcu.version, "%s", info.version);
  lock();
  seen = stm32_update_link_observe(request, &mcu);
  unlock();
  return seen;
}

/* One turn of the transfer, without the port lock: nothing else touches the UART now. */
static void update_transfer(void) {
  uint8_t rx[128];
  uart_event_t event;
  int n;
  (void)xQueueReceive(events, &event, pdMS_TO_TICKS(10));
  n = uart_read_bytes(UART_NUM_1, rx, sizeof rx, 0);
  if (n < 0)
    n = 0;
  if (!stm32_update_link_turn(update, rx, (size_t)n, (uint32_t)now_ms(), write_uart))
    return;
  /* The MCU restarts, or never left: either way the MIIO engine starts from a fresh readback. */
  uart_flush_input(UART_NUM_1);
  xQueueReset(events);
  lock();
  /* The MCU announced itself to the sender (`model`): it restarted while the UART was handed
   * over, as surely as after the end of a transfer. */
  if (update->sender.phase == STM32_UPDATE_SENT || update->sender.peer_restarted)
    miot_uart_on_peer_restart((uint32_t)now_ms());
  else {
    /* Whether it restarted is not known: service 91 is asked again all the same, so that no
     * armed state or version of before the transfer is taken for the MCU's now. */
    miot_uart_on_rx_loss((uint32_t)now_ms());
    miot_uart_ext_restart();
  }
  update_phase = STM32_UPDATE_LINK_ENDED;
  unlock();
}

#endif

bool mcu_link_init(void) {
  if (mutex)
    return false;
  mutex = xSemaphoreCreateRecursiveMutex();
  if (!mutex)
    return false;
  tx_scratch = heap_caps_aligned_calloc(8, 1, MIOT_UART_TX_CAP, MALLOC_CAP_DEFAULT);
  if (!tx_scratch || !miot_map_init()) {
    heap_caps_free(tx_scratch);
    tx_scratch = NULL;
    vSemaphoreDelete(mutex);
    mutex = NULL;
    return false;
  }
  return true;
}

/* 4.2 KB of 12 KB used at most in the simulated pair (service_stacks, CONFIG_SERVICE_PLAN_LOG),
 * and the update path's frames add under 1 KB (-fstack-usage): 6 KB keeps a third free. */
#define MCU_PORT_STACK 6144

static void service(void *unused) {
  uint8_t rx[128];
  (void)unused;
  for (;;) {
    uart_event_t event;
    size_t txlen = 0;
    lock();
#if CONFIG_MCU_MIIO_EXT || defined(MIOT_HOST_TEST)
    /* The UART goes to the sender once the MCU has polled after its last identity line (a
     * restart), or after 15 s: an MCU stuck in its bootloader's window polls, one that never
     * polls gets nothing from the sender either (docs/MCU_UPDATE.md). The MIIO engine answers
     * its identity meanwhile and service 91 forgets what it knew. */
    if (update_phase == STM32_UPDATE_LINK_HANDOVER &&
        (stm32_update_link_peer_ready() || now_ms() - handover_since >= 15000))
      update_phase = stm32_update_link_prepare(update, (uint32_t)now_ms());
    if (update_phase == STM32_UPDATE_LINK_TRANSFER) {
      unlock();
      update_transfer();
      continue;
    }
#endif
    if (miot_uart_take_flush()) {
      unlock();
      uart_flush_input(UART_NUM_1);
      xQueueReset(events);
      lock();
    }
    unlock();
    if (xQueueReceive(events, &event, pdMS_TO_TICKS(20)) == pdTRUE) {
      if (event.type == UART_DATA) {
        size_t remaining = event.size;
        /* The driver drops an event when the queue is full, and its bytes stay in the buffer.
         * They go out with the last event, once no error event can be waiting before them. */
        if (uxQueueMessagesWaiting(events) == 0)
          (void)uart_get_buffered_data_len(UART_NUM_1, &remaining);
        while (remaining) {
          int n = uart_read_bytes(UART_NUM_1, rx, remaining < sizeof rx ? remaining : sizeof rx, 0);
          if (n <= 0)
            break;
          lock();
          ingest(rx, (size_t)n, now_ms());
          unlock();
          remaining -= (size_t)n;
        }
      } else if (event.type == UART_FIFO_OVF || event.type == UART_BUFFER_FULL ||
                 event.type == UART_PARITY_ERR || event.type == UART_FRAME_ERR ||
                 event.type == UART_BREAK) {
        ESP_LOGE(TAG, "UART data loss/error");
        uart_flush_input(UART_NUM_1);
        xQueueReset(events);
        lock();
        miot_uart_on_rx_loss((uint32_t)now_ms());
        unlock();
      }
    }
    lock();
    miot_uart_pump((uint32_t)now_ms());
    /* The curve sets and the context switch; what they queue leaves with the MCU's next poll. */
    autocurve_link_poll((uint32_t)now_ms());
    if (autocurve_link_take_reset()) {
      ESP_LOGE(TAG, "No curve state for 25 s; asking again");
      miot_uart_ext_restart();
    }
    txlen = miot_uart_take_tx(tx_scratch, MIOT_UART_TX_CAP);
    unlock();
    if (txlen && !write_uart(tx_scratch, txlen))
      miot_uart_note_tx_fail();
  }
}

bool mcu_link_start(void) {
  const uart_config_t config = {.baud_rate = 115200,
                                .data_bits = UART_DATA_8_BITS,
                                .parity = UART_PARITY_DISABLE,
                                .stop_bits = UART_STOP_BITS_1,
                                .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                                .source_clk = UART_SCLK_DEFAULT};
  if (!mutex || task)
    return false;
  if (uart_param_config(UART_NUM_1, &config) != ESP_OK ||
      uart_set_pin(UART_NUM_1, 17, 16, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK)
    return false;
  if (uart_driver_install(UART_NUM_1, 2048, 0, 32, &events, 0) != ESP_OK)
    return false;
  if (xTaskCreate(service, "mcu_port", MCU_PORT_STACK, NULL, 5, &task) != pdPASS) {
    uart_driver_delete(UART_NUM_1);
    task = NULL;
    return false;
  }
  return true;
}
