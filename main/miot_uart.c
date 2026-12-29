#include "miot_uart.h"
#include "decimal64.h"
#ifndef MIOT_HOST_TEST
#include "sdkconfig.h"
#endif
#if defined(CONFIG_MCU_MIIO_EXT) || defined(MIOT_EXT_HOST_TEST)
#define MIOT_EXT 1
#include "air_session.h"
#include "air_sources.h"
#include "miot_ext.h"
#include "miot_uart_ext.h"
#endif
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifndef MIOT_HOST_TEST
#if defined(RVC_BENCH_AMICRO)
#include "bench_peer.h"
#elif !defined(CONFIG_MCU_MIIO_EXT)
#include "driver/uart.h"
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
#include "rvc_console.h"
#endif
#endif
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
#include "esp_task_wdt.h"
#include "rvc_watchdog.h"
#endif
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "time_sntp.h"
#if defined(CONFIG_MCU_MIIO_EXT)
#include "esp_heap_caps.h"
#include "miot_uart_external.h"
#endif
static SemaphoreHandle_t mutex;
#if !defined(CONFIG_MCU_MIIO_EXT)
static TaskHandle_t task;
#ifndef RVC_BENCH_AMICRO
static QueueHandle_t events;
#if !defined(MIOT_PRODUCT_MJSTG1) || !MIOT_PRODUCT_MJSTG1
static const char *TAG = "miot_uart";
#endif
#endif
#endif
static nvs_handle_t guard_nvs;
static bool guard_persisted;
RTC_NOINIT_ATTR static uint32_t retained_rpc_guard;
#if defined(CONFIG_MCU_MIIO_EXT)
/* MIOT_UART_TX_CAP bytes, allocated once by miot_uart_init() and never freed: as a static array
 * it would take the room the image's static data segment has left (docs/SIZE_BUDGET.md). */
static uint8_t *tx_buf;
static size_t tx_len;
static bool external_flush;
#endif
static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static void lock(void) { xSemaphoreTake(mutex, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(mutex); }
#else
static uint32_t test_now;
static uint32_t retained_rpc_guard;
bool miot_uart_test_guard_armed(void) { return retained_rpc_guard == 0x33485250u; }
static bool (*test_write)(void *, const char *, size_t);
static void *test_context;
static uint32_t now_ms(void) { return test_now; }
static void (*before_lock)(void);
void miot_uart_test_before_lock(void (*hook)(void)) { before_lock = hook; }
void miot_uart_test_time(uint32_t now) { test_now = now; }
static void lock(void) {
  if (before_lock) {
    void (*hook)(void) = before_lock;
    before_lock = NULL;
    hook();
  }
}
static void unlock(void) {}
#endif

#define RPC_GUARD_MAGIC 0x33485250u
static miot_protocol_t protocol;
static bool initialized;
static uint32_t tracked_ticket, next_ticket;
static bool tracked_ready;
static miot_tracked_result_t tracked_result;
static miot_callbacks_t upstream_callbacks;
static miot_lifecycle_t lifecycle;
static bool maintenance_blocked;
static bool lifecycle_paused, saved_heartbeat, lifecycle_busy;
static bool (*lifecycle_hook)(miot_lifecycle_action_t, miot_lifecycle_phase_t, uint32_t);
static bool maintenance_paused, maintenance_heartbeat;
/* While an update holds the maintenance lease, or a start after an update reports its steps, the
 * MCU is shown `updating` (docs/UPDATE_PROGRESS.md); the state the network reports meanwhile is
 * kept here and shown again when its owner ends it. */
enum { SHOW_NONE, SHOW_LEASE, SHOW_START };
/* Read by the xiaomi task without the lock: a stale answer only delays or repeats one check. */
static volatile bool update_leased;
static int showing_update;
static char real_network[sizeof protocol.network];
__attribute__((noinline)) static void show_update(int owner) {
  if (showing_update)
    return;
  strcpy(real_network, protocol.network);
  showing_update = owner;
}
__attribute__((noinline)) static void end_update(int owner) {
  if (showing_update != owner)
    return;
  showing_update = SHOW_NONE;
  miot_protocol_network(&protocol, real_network);
}

static bool write_line(void *context, const char *bytes, size_t length) {
  (void)context;
  if (!strncmp(bytes, "down set_properties ", 20) || !strncmp(bytes, "down action ", 12))
    retained_rpc_guard = RPC_GUARD_MAGIC;
#if defined(MIOT_HOST_TEST)
  return test_write && test_write(test_context, bytes, length);
#elif defined(RVC_BENCH_AMICRO)
  return bench_peer_receive(bytes, length, now_ms());
#elif defined(CONFIG_MCU_MIIO_EXT)
  if (!tx_buf || length > MIOT_UART_TX_CAP || tx_len > MIOT_UART_TX_CAP - length)
    return false;
  memcpy(tx_buf + tx_len, bytes, length);
  tx_len += length;
  return true;
#else
  return uart_write_bytes(UART_NUM_1, bytes, length) == (int)length &&
         uart_wait_tx_done(UART_NUM_1, pdMS_TO_TICKS(100)) == ESP_OK;
#endif
}

static bool clock_reply(void *context, bool posix, char *reply, size_t size) {
  (void)context;
#ifndef MIOT_HOST_TEST
  if (!time_sync_is_valid())
    return false;
  time_t now = time(NULL);
  if (posix)
    return decimal_i64(reply, size, (int64_t)now) > 0;
  struct tm calendar;
  if (!gmtime_r(&now, &calendar))
    return false;
  return snprintf(reply, size, "%04d-%02d-%02d %d:%02d:%02d", calendar.tm_year + 1900,
                  calendar.tm_mon + 1, calendar.tm_mday, calendar.tm_hour, calendar.tm_min,
                  calendar.tm_sec) > 0;
#else
  (void)posix;
  (void)reply;
  (void)size;
  return false;
#endif
}

static void completed(void *context, const miot_request_t *request, miot_outcome_t outcome,
                      const int32_t *status) {
#ifdef MIOT_EXT
  if (miot_ext_complete(request, outcome, status)) {
    if (!protocol.desynchronized &&
        (outcome == MIOT_DONE || outcome == MIOT_REJECTED || outcome == MIOT_EXPIRED))
      retained_rpc_guard = 0;
    return;
  }
#endif
  if (request->completion_id && request->completion_id == tracked_ticket) {
    tracked_result.outcome = outcome;
    for (size_t i = 0; i < MIOT_BATCH_MAX; ++i)
      tracked_result.status[i] = status && i < request->count ? status[i] : -1;
    tracked_ready = true;
  }

  /* An expired write is released as stock releases it (docs/MIOT_PROTOCOL.md): nothing of it
   * is kept armed for the next start. */
  if (!protocol.desynchronized &&
      (outcome == MIOT_DONE || outcome == MIOT_REJECTED || outcome == MIOT_EXPIRED))
    retained_rpc_guard = 0;
  if (upstream_callbacks.complete)
    upstream_callbacks.complete(context, request, outcome, status);
}
void miot_uart_set_lifecycle_hook(bool (*hook)(miot_lifecycle_action_t, miot_lifecycle_phase_t,
                                               uint32_t)) {
  lifecycle_hook = hook;
}
static bool lifecycle_callback(void *context, miot_lifecycle_action_t action,
                               miot_lifecycle_phase_t phase) {
  (void)context;
  if (phase == MIOT_LIFE_RESERVE) {
    uint32_t now;
    bool admitted;
    if (maintenance_blocked || lifecycle_busy ||
        (action != MIOT_LIFE_COMMISSION && (protocol.active || protocol.queue_count)))
      return false;
    now = now_ms();
    if (lifecycle_hook && !lifecycle_hook(action, MIOT_LIFE_RESERVE, now))
      return false;
    admitted = miot_lifecycle_reserve(&lifecycle, action, now);
    if (!admitted) {
      if (lifecycle_hook)
        (void)lifecycle_hook(action, MIOT_LIFE_CANCEL, now);
      return false;
    }
    lifecycle_busy = true;
    if (action != MIOT_LIFE_COMMISSION) {
      lifecycle_paused = true;
      saved_heartbeat = protocol.heartbeat_enabled;
      protocol.heartbeat_enabled = false;
    }
    return true;
  }
  if (lifecycle_hook)
    (void)lifecycle_hook(action, phase, now_ms());
  miot_lifecycle_finish(&lifecycle, phase == MIOT_LIFE_COMMIT);
  if (phase == MIOT_LIFE_CANCEL)
    lifecycle_busy = false;
  if (phase == MIOT_LIFE_CANCEL && lifecycle_paused) {
    lifecycle_paused = false;
    protocol.heartbeat_enabled = saved_heartbeat;
  }
  return true;
}

#ifdef MIOT_EXT
/* Service 16 (docs/MIIO_EXTENSIONS.md). The engine's callbacks run with the MIIO lock held: they
 * touch miot_ext and this file's state only. */
static bool allow_air(void) {
  return miot_ext_state() == MIOT_EXT_ARMED && !lifecycle.action && !lifecycle_paused &&
         !maintenance_paused && !maintenance_blocked && !showing_update;
}

void air_bridge_bind(uint8_t slot, uint8_t channels, const char *name, size_t length) {
  lock();
  // Keep the authorized snapshot current across companion changes. Only READY dispatches it.
  air_bind(slot, channels, name, length);
  unlock();
}
void air_bridge_unbind(uint8_t slot) {
  lock();
  air_unbind(slot);
  unlock();
}
void air_bridge_report(uint8_t slot, uint8_t channel, air_state_t state, uint16_t value,
                       uint32_t observed, uint32_t lifetime) {
  lock();
  if (now_ms() - observed < lifetime)
    air_report(slot, channel, state, value, observed, lifetime);
  unlock();
}
air_mode_t air_bridge_mode(void) {
  lock();
  air_mode_t mode = air_mode();
  unlock();
  return mode;
}
bool air_bridge_participate(bool enabled) {
  lock();
  bool ok = (!enabled || allow_air()) && air_participate(enabled);
  unlock();
  return ok;
}
bool air_bridge_enabled(void) {
  lock();
  bool active = air_enabled();
  unlock();
  return active;
}
bool air_bridge_present(uint8_t action, uint8_t slot) {
  lock();
  bool ok = allow_air() && air_present(action, slot);
  unlock();
  return ok;
}
static void reset_air(void) {
  for (unsigned i = 0; i < AIR_SLOTS; ++i)
    air_unbind(i);
  miot_ext_restart();
  air_participate(false);
}
void air_bridge_cancel_commands(void) {
  lock();
  air_cancel_commands();
  unlock();
}
void air_bridge_reset(void) {
  lock();
  reset_air();
  unlock();
}

static bool (*fabric_room)(void);
static void ext_property(void *context, const miot_property_t *property) {
  if (upstream_callbacks.property)
    upstream_callbacks.property(context, property);
  miot_ext_property(property, now_ms());
}
static void ext_identity(void *context) {
  (void)context;
  miot_ext_restart();
}
/* `event_occured 91 1`: the panel asks for a commissioning window (section 6). Admitted as the
 * same lifecycle action as Matter's and the vendor's: `ok`; refused (not armed, no controller slot
 * left, another window, reset or restart pending): `error`. */
static bool ext_event(void *context, uint16_t siid, uint16_t eiid, const miot_property_t *arguments,
                      size_t count) {
  if (siid != MIOT_EXT_SIID)
    return !upstream_callbacks.event ||
           upstream_callbacks.event(context, siid, eiid, arguments, count);
  if (eiid != 1 || count || miot_ext_state() != MIOT_EXT_ARMED)
    return false;
  if (fabric_room && !fabric_room())
    return false;
  if (!lifecycle_callback(context, MIOT_LIFE_COMMISSION, MIOT_LIFE_RESERVE))
    return false;
  return lifecycle_callback(context, MIOT_LIFE_COMMISSION, MIOT_LIFE_COMMIT);
}
static bool ext_enqueue(void *ctx, miot_operation_t op, const miot_property_t *values, size_t count,
                        uint32_t tag) {
  (void)ctx;
  /* Nothing of service 91 while a lifecycle action or the MCU update holds the link. */
  if (lifecycle.action || lifecycle_paused || maintenance_paused)
    return false;
  return miot_protocol_enqueue_internal(&protocol, op, values, count, now_ms(), tag);
}

void miot_uart_ext_set_fabric_room(bool (*room)(void)) {
  if (!initialized)
    return;
  lock();
  fabric_room = room;
  unlock();
}
bool miot_uart_ext_request(miot_operation_t op, const miot_property_t *values, size_t count,
                           uint32_t tag) {
  bool ok;
  if (!initialized || !tag || (tag & ~MIOT_EXT_USER_MASK))
    return false;
  lock();
  ok = miot_ext_state() == MIOT_EXT_ARMED &&
       ext_enqueue(NULL, op, values, count, MIOT_EXT_TAG | tag);
  unlock();
  return ok;
}
bool miot_uart_ext_take_result(miot_ext_result_t *out) {
  bool ok;
  if (!initialized)
    return false;
  lock();
  ok = miot_ext_take_result(out);
  unlock();
  return ok;
}
bool miot_uart_ext_take_curve(autocurve_report_t *out) {
  bool ok;
  if (!initialized)
    return false;
  lock();
  ok = miot_ext_take_curve(out);
  unlock();
  return ok;
}
miot_ext_state_t miot_uart_ext_state(uint32_t *generation) {
  miot_ext_state_t state = MIOT_EXT_UNKNOWN;
  if (generation)
    *generation = 0;
  if (!initialized)
    return state;
  lock();
  state = miot_ext_state();
  if (generation)
    *generation = miot_ext_generation();
  unlock();
  return state;
}
void miot_uart_ext_info(miot_ext_info_t *out) {
  if (!initialized) {
    memset(out, 0, sizeof *out);
    return;
  }
  lock();
  miot_ext_info(out);
  unlock();
}
void miot_uart_ext_pairing(const char *qr, const char *manual, uint16_t timeout_s) {
  if (!initialized)
    return;
  lock();
  (void)miot_ext_pairing(qr, manual, timeout_s, now_ms());
  unlock();
}
void miot_uart_ext_identify(uint16_t seconds) {
  if (!initialized)
    return;
  lock();
  miot_ext_identify(seconds, now_ms());
  unlock();
}
void miot_uart_ext_restart(void) {
  if (!initialized)
    return;
  lock();
  miot_ext_restart();
  unlock();
}
bool miot_uart_ext_set_pending(uint16_t siid, uint16_t piid) {
  bool pending;
  if (!initialized)
    return false;
  lock();
  pending = miot_protocol_set_pending(&protocol, siid, piid);
  unlock();
  return pending;
}
#endif
bool miot_uart_init(const miot_callbacks_t *callbacks) {
  tracked_ticket = next_ticket = 0;
  tracked_ready = false;
#ifndef MIOT_HOST_TEST
  if (initialized)
    return false;
  mutex = xSemaphoreCreateMutex();
  if (!mutex)
    return false;
  uint8_t mac[6];
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
    vSemaphoreDelete(mutex);
    return false;
  }
  char mac_text[13];
  snprintf(mac_text, sizeof(mac_text), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5]);
#else
  const char *mac_text = "020000000001";
#endif
#if defined(CONFIG_MCU_MIIO_EXT) && !defined(MIOT_HOST_TEST)
  if (!tx_buf)
    tx_buf = heap_caps_malloc(MIOT_UART_TX_CAP, MALLOC_CAP_DEFAULT);
  if (!tx_buf) {
    vSemaphoreDelete(mutex);
    return false;
  }
#endif
#ifndef MIOT_HOST_TEST
  if (nvs_open("uart_guard", NVS_READWRITE, &guard_nvs) != ESP_OK) {
    vSemaphoreDelete(mutex);
    return false;
  }
#endif
  miot_callbacks_t cb = {0};
  if (callbacks)
    cb = *callbacks;
  upstream_callbacks = cb;
  cb.complete = completed;
  cb.lifecycle = lifecycle_callback;
  cb.write = write_line;
  cb.time = clock_reply;
#if defined(CONFIG_MCU_MIIO_EXT) && !defined(MIOT_HOST_TEST)
  tx_len = 0;
  external_flush = false;
#endif
#ifdef MIOT_EXT
  cb.property = ext_property;
  cb.event = ext_event;
  cb.identity = ext_identity;
  cb.allow_air = allow_air;
  reset_air();
  miot_ext_init();
  fabric_room = NULL;
#endif
  miot_protocol_init(&protocol, &cb, mac_text, now_ms());
  /* The MCU may still show what the previous image last sent (`updating` after an update): its
   * first poll gets the state, even one that never changes from `unprov`. */
  protocol.network_dirty = true;
  lifecycle = (miot_lifecycle_t){0};
  maintenance_blocked = false;
  update_leased = false;
  lifecycle_paused = false;
  lifecycle_busy = false;
  maintenance_paused = false;
  maintenance_heartbeat = false;
  showing_update = SHOW_NONE;
  saved_heartbeat = false;
#ifndef MIOT_HOST_TEST
  uint8_t ambiguous = 0;
  esp_err_t guard_read = nvs_get_u8(guard_nvs, "ambiguous", &ambiguous);
  guard_persisted = guard_read == ESP_OK && ambiguous;
  if (guard_persisted || retained_rpc_guard == RPC_GUARD_MAGIC ||
      (guard_read != ESP_OK && guard_read != ESP_ERR_NVS_NOT_FOUND)) {
    protocol.desynchronized = true;
    protocol.diagnostics.fault = MIOT_FAULT_RETAINED;
  }
#endif
  initialized = true;
  return true;
}

#ifndef MIOT_HOST_TEST
static void persist_guard(void) {
  if (protocol.desynchronized && !guard_persisted) {
    retained_rpc_guard = RPC_GUARD_MAGIC;
    guard_persisted =
        nvs_set_u8(guard_nvs, "ambiguous", 1) == ESP_OK && nvs_commit(guard_nvs) == ESP_OK;
  }
}
#endif

#if !defined(MIOT_HOST_TEST) && !defined(CONFIG_MCU_MIIO_EXT)
static void service(void *unused) {
  (void)unused;
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
  rvc_watchdog_uart_progress();
#endif
#ifdef RVC_BENCH_AMICRO
  // Isolated Wi-Fi board only. Use the same parser, lock, queue and task
  // without ever routing UART1 to a pin. No API accepts external peer data.
  char frame[BENCH_PEER_FRAME_MAX];
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(20));
    lock();
    uint32_t now = now_ms();
    size_t n = bench_peer_next(frame, sizeof(frame), now);
    if (n)
      miot_protocol_feed(&protocol, (const uint8_t *)frame, n, now);
#else
  uint8_t bytes[128];
  for (;;) {
    uart_event_t event;
    if (xQueueReceive(events, &event, pdMS_TO_TICKS(20)) == pdTRUE) {
      if (event.type == UART_DATA) {
        size_t remaining = event.size;
        while (remaining) {
          lock();
          int n = uart_read_bytes(UART_NUM_1, bytes,
                                  remaining < sizeof(bytes) ? remaining : sizeof(bytes), 0);
          if (n <= 0) {
            unlock();
            break;
          }
          miot_protocol_feed(&protocol, bytes, (size_t)n, now_ms());
          unlock();
          remaining -= (size_t)n;
        }
      } else if (event.type == UART_FIFO_OVF || event.type == UART_BUFFER_FULL ||
                 event.type == UART_PARITY_ERR || event.type == UART_FRAME_ERR ||
                 event.type == UART_BREAK) {
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
        RVC_LOG(E, "UART data loss: dispatch paused");
#else
        ESP_LOGE(TAG, "UART data loss: dispatch paused");
#endif
        lock();
#ifdef MIOT_UART_STATS
        miot_diagnostics_t *d = &protocol.diagnostics;
        d->fifo_overflow += event.type == UART_FIFO_OVF;
        d->buffer_full += event.type == UART_BUFFER_FULL;
        d->parity_errors += event.type == UART_PARITY_ERR;
        d->frame_errors += event.type == UART_FRAME_ERR;
        d->breaks += event.type == UART_BREAK;
#endif
        miot_protocol_rx_loss(&protocol, now_ms());
        unlock();
        uart_flush_input(UART_NUM_1);
        xQueueReset(events);
      }
    }
    lock();
#endif
    miot_protocol_tick(&protocol, now_ms());
    persist_guard();
    unlock();
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
    // A completed poll counts even when the MCU has sent no data.
    ESP_ERROR_CHECK(esp_task_wdt_reset());
    rvc_watchdog_uart_progress();
#endif
  }
}
#endif

bool miot_uart_start(void) {
  if (!initialized)
    return false;
#if !defined(MIOT_HOST_TEST) && !defined(CONFIG_MCU_MIIO_EXT)
  if (task)
    return false;
#ifdef RVC_BENCH_AMICRO
  bench_peer_init();
#else
  const uart_config_t config = {.baud_rate = 115200,
                                .data_bits = UART_DATA_8_BITS,
                                .parity = UART_PARITY_DISABLE,
                                .stop_bits = UART_STOP_BITS_1,
                                .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
                                .source_clk = UART_SCLK_DEFAULT};
  if (uart_param_config(UART_NUM_1, &config) != ESP_OK ||
      uart_set_pin(UART_NUM_1, 17, 16, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK)
    return false;
  if (uart_driver_install(UART_NUM_1, 2048, 0, 32, &events, 0) != ESP_OK)
    return false;
#endif
  if (xTaskCreate(service, "miot_ascii", MIOT_ASCII_STACK_BYTES, NULL, 5, &task) != pdPASS) {
#ifndef RVC_BENCH_AMICRO
    uart_driver_delete(UART_NUM_1);
#endif
    return false;
  }
#endif
  return true;
}

bool miot_uart_request(miot_operation_t op, const miot_property_t *values, size_t count) {
  if (!initialized)
    return false;
  lock();
  bool ok = !lifecycle.action && !lifecycle_paused && !maintenance_paused &&
            miot_protocol_enqueue(&protocol, op, values, count, now_ms());
  unlock();
  return ok;
}

void miot_uart_snapshot(miot_cache_entry_t *values, size_t count, uint32_t *reference_ms,
                        bool *link_ok) {
  if (!initialized) {
    for (size_t i = 0; i < count; ++i)
      values[i].property.value[0] = 0;
    *reference_ms = now_ms();
    *link_ok = false;
    return;
  }
  lock();
  for (size_t i = 0; i < count; ++i) {
    const miot_cache_entry_t *entry =
        initialized
            ? miot_protocol_cached(&protocol, values[i].property.siid, values[i].property.piid)
            : NULL;
    if (entry)
      values[i] = *entry;
    else
      values[i].property.value[0] = 0;
  }
  *reference_ms = now_ms();
  *link_ok = initialized && !protocol.desynchronized && !protocol.readback_required;
  unlock();
}

bool miot_uart_cached(uint16_t siid, uint16_t piid, miot_cache_entry_t *out) {
  if (!initialized || !out)
    return false;
  lock();
  const miot_cache_entry_t *value = miot_protocol_cached(&protocol, siid, piid);
  if (value)
    *out = *value;
  unlock();
  return value != NULL;
}

void miot_uart_start_heartbeat(void) {
  if (!initialized)
    return;
  lock();
  miot_protocol_heartbeat(&protocol, true, now_ms());
  unlock();
}

bool miot_uart_set_network(const char *state) {
  if (!initialized)
    return false;
  lock();
  bool ok;
  if (showing_update) {
    ok = miot_protocol_network_token(state);
    if (ok)
      strcpy(real_network, state);
  } else
    ok = miot_protocol_network(&protocol, state);
  unlock();
  return ok;
}

bool miot_uart_progress(int request) {
  if (!initialized || request < MCU_PROGRESS_POLL)
    return false;
  lock();
  if (request == MCU_PROGRESS_END)
    end_update(SHOW_START);
  else if (request >= -1) {
    show_update(SHOW_START);
    (void)miot_protocol_progress(&protocol, request);
  }
  bool pending = protocol.network_dirty;
  unlock();
  return pending;
}

bool miot_uart_mcu_version(char out[5]) {
  bool known = false;
  out[0] = 0;
  if (!initialized)
    return false;
  lock();
  if (protocol.mcu_version[0]) {
    memcpy(out, protocol.mcu_version, 5);
    known = true;
  }
  unlock();
  return known;
}
bool miot_uart_requests_pending(void) {
  if (!initialized)
    return true;
  lock();
  bool pending = protocol.active || protocol.queue_count != 0 || protocol.desynchronized ||
                 protocol.readback_required || lifecycle.action || lifecycle_paused ||
                 maintenance_paused;
  unlock();
  return pending;
}

bool miot_uart_desynchronized(void) {
  if (!initialized)
    return true;
  lock();
  bool failed = protocol.desynchronized || protocol.readback_required;
  unlock();
  return failed;
}

void miot_uart_ble_config(uint16_t *product, uint16_t *version) {
  *product = 0;
  *version = 0;
  if (!initialized)
    return;
  lock();
  *product = protocol.ble_product;
  *version = protocol.ble_version;
  unlock();
}

#ifdef MIOT_HOST_TEST
void miot_uart_test_io(bool (*write)(void *, const char *, size_t), void *context) {
  test_write = write;
  test_context = context;
}
void miot_uart_test_feed(const char *line, uint32_t now) {
  test_now = now;
  miot_protocol_feed(&protocol, (const uint8_t *)line, strlen(line), now);
}
void miot_uart_test_rx_loss(uint32_t now) {
  test_now = now;
  miot_protocol_rx_loss(&protocol, now);
}
void miot_uart_test_tick(uint32_t now) {
  test_now = now;
  miot_protocol_tick(&protocol, now);
#ifdef MIOT_EXT
  air_sources_expire(now);
  miot_ext_tick(now, ext_enqueue, NULL);
#endif
}
/* miot_uart_on_peer_restart() without the retained guard in NVS. */
void miot_uart_test_peer_restart(uint32_t now) {
  test_now = now;
  miot_protocol_peer_reset(&protocol, now);
#ifdef MIOT_EXT
  miot_ext_restart();
#endif
}
#endif

void miot_uart_maintenance_blocked(bool blocked) {
  if (!initialized)
    return;
  lock();
#ifdef MIOT_EXT
  if (maintenance_blocked && !blocked)
    miot_ext_restart();
#endif
  maintenance_blocked = blocked;
  if (!blocked)
    update_leased = false;
  if (!blocked && maintenance_paused) {
    maintenance_paused = false;
    protocol.heartbeat_enabled = maintenance_heartbeat;
  }
  if (!blocked)
    end_update(SHOW_LEASE);
  unlock();
}
bool miot_uart_schedule_lifecycle(miot_lifecycle_action_t action) {
  if (!initialized)
    return false;
  lock();
  bool ok = lifecycle_callback(NULL, action, MIOT_LIFE_RESERVE);
  if (ok)
    miot_lifecycle_finish(&lifecycle, true);
  unlock();
  return ok;
}
miot_lifecycle_action_t miot_uart_take_lifecycle(void) {
  if (!initialized)
    return MIOT_LIFE_NONE;
  lock();
  miot_lifecycle_action_t result = miot_lifecycle_take(&lifecycle, now_ms());
#ifdef MIOT_EXT
  if (result == MIOT_LIFE_FACTORY_RESET)
    reset_air();
#endif
  unlock();
  return result;
}
bool miot_uart_confirm_peer_reset(void) {
  if (!initialized)
    return false;
  lock();
  if (maintenance_blocked || lifecycle_busy || protocol.active || lifecycle.action) {
    unlock();
    return false;
  }
#ifndef MIOT_HOST_TEST
  if (nvs_set_u8(guard_nvs, "ambiguous", 0) != ESP_OK || nvs_commit(guard_nvs) != ESP_OK) {
    unlock();
    return false;
  }
  retained_rpc_guard = 0;
  guard_persisted = false;
#if defined(CONFIG_MCU_MIIO_EXT)
  external_flush = true;
#elif defined(RVC_BENCH_AMICRO)
  bench_peer_init();
#else
  uart_flush_input(UART_NUM_1);
  xQueueReset(events);
#endif
#endif
  miot_protocol_peer_reset(&protocol, now_ms());
#ifdef MIOT_EXT
  miot_ext_restart();
#endif
  unlock();
  return true;
}
void miot_uart_get_diagnostics(miot_diagnostics_t *out) {
  if (!out)
    return;
  if (!initialized) {
    *out = (miot_diagnostics_t){.state = 2};
    return;
  }
  lock();
  miot_protocol_diagnostics(&protocol, out);
  out->reference_ms = now_ms();
  unlock();
}

void miot_uart_lifecycle_finished(void) {
  if (!initialized)
    return;
  lock();
  lifecycle_busy = false;
  if (lifecycle_paused) {
    lifecycle_paused = false;
    protocol.heartbeat_enabled = saved_heartbeat;
  }
  unlock();
}
bool miot_uart_begin_maintenance(void) {
  if (!initialized)
    return false;
  lock();
  bool ok = !maintenance_blocked && !lifecycle_busy && !lifecycle.action;
  if (ok) {
    maintenance_blocked = true;
    update_leased = true;
#if !defined(MIOT_PRODUCT_MJSTG1) || !MIOT_PRODUCT_MJSTG1
    show_update(SHOW_LEASE);
    miot_protocol_progress(&protocol, -1);
#endif
  }
  unlock();
  return ok;
}

bool miot_uart_update_leased(void) { return update_leased; }

bool miot_uart_quiesce_for_maintenance(void) {
  if (!initialized)
    return false;
  lock();
  bool ok = maintenance_blocked && !lifecycle_busy && !protocol.active && !protocol.queue_count &&
            !protocol.desynchronized && !protocol.readback_required;
  if (ok && !maintenance_paused) {
    maintenance_paused = true;
    maintenance_heartbeat = protocol.heartbeat_enabled;
    protocol.heartbeat_enabled = false;
  }
  unlock();
  return ok;
}

uint32_t miot_uart_request_tracked(miot_operation_t op, const miot_property_t *values,
                                   size_t count) {
  if (!initialized)
    return 0;
  lock();
  uint32_t ticket = 0;
  if (!tracked_ticket && !lifecycle.action && !lifecycle_paused && !maintenance_paused) {
    next_ticket = (next_ticket + 1u) & 0x7fffffffu; /* MIOT_EXT_TAG is never a ticket */
    if (!next_ticket)
      ++next_ticket;
    if (miot_protocol_enqueue_tracked(&protocol, op, values, count, now_ms(), next_ticket)) {
      tracked_ticket = ticket = next_ticket;
      tracked_ready = false;
    }
  }
  unlock();
  return ticket;
}
bool miot_uart_take_result(uint32_t ticket, miot_tracked_result_t *result) {
  if (!initialized || !ticket || !result)
    return false;
  lock();
  bool ready = ticket == tracked_ticket && tracked_ready;
  if (ready) {
    *result = tracked_result;
    tracked_ticket = 0;
    tracked_ready = false;
  }
  unlock();
  return ready;
}
void miot_uart_abandon_result(uint32_t ticket) {
  if (!initialized || !ticket)
    return;
  lock();
  if (ticket == tracked_ticket) {
    tracked_ticket = 0;
    tracked_ready = false;
  }
  unlock();
}

#if defined(CONFIG_MCU_MIIO_EXT) && !defined(MIOT_HOST_TEST)
size_t miot_uart_feed(const uint8_t *bytes, size_t length, uint32_t now) {
  size_t used;
  if (!initialized || (!bytes && length))
    return 0;
  lock();
  used = miot_protocol_feed(&protocol, bytes, length, now);
  unlock();
  return used;
}

size_t miot_uart_take_tx(uint8_t *out, size_t cap) {
  size_t n;
  lock();
  if (!out || cap < tx_len) {
    unlock();
    return 0;
  }
  n = tx_len;
  if (n)
    memcpy(out, tx_buf, n);
  tx_len = 0;
  unlock();
  return n;
}

void miot_uart_note_tx_fail(void) {
  if (!initialized)
    return;
  lock();
  protocol.desynchronized = true;
  protocol.diagnostics.fault = MIOT_FAULT_TX;
  persist_guard();
  unlock();
}

void miot_uart_on_rx_loss(uint32_t now) {
  if (!initialized)
    return;
  lock();
  miot_protocol_rx_loss(&protocol, now);
  unlock();
}

/* The MCU has restarted for certain: its bootloader acknowledged the end of an update, after
 * which it resets. What an unanswered request left open is closed with that restart. */
void miot_uart_on_peer_restart(uint32_t now) {
  if (!initialized)
    return;
  lock();
  if (guard_persisted &&
      (nvs_set_u8(guard_nvs, "ambiguous", 0) != ESP_OK || nvs_commit(guard_nvs) != ESP_OK)) {
    miot_protocol_rx_loss(&protocol, now);
  } else {
    retained_rpc_guard = 0;
    guard_persisted = false;
    miot_protocol_peer_reset(&protocol, now);
  }
  miot_ext_restart();
  unlock();
}

void miot_uart_pump(uint32_t now) {
  if (!initialized)
    return;
  lock();
  miot_protocol_tick(&protocol, now);
  air_sources_expire(now);
  miot_ext_tick(now, ext_enqueue, NULL);
  persist_guard();
  unlock();
}

int miot_uart_take_flush(void) {
  int flush;
  lock();
  flush = external_flush;
  external_flush = false;
  unlock();
  return flush;
}
#endif

bool miot_uart_cancel_tracked(uint32_t ticket) {
  if (!initialized || !ticket)
    return false;
  lock();
  bool dispatched = false;
  if (ticket == tracked_ticket) {
    dispatched =
        (protocol.active && protocol.pending.completion_id == ticket) ||
        (tracked_ready && tracked_result.outcome == MIOT_DONE && tracked_result.status[0] == 0);
    /* Only the ticket owner withdraws this request. Leave the in-flight RPC,
     * its guard and unrelated queued reads intact. */
    for (size_t i = 0; i < protocol.queue_count; ++i) {
      if (protocol.queue[i].completion_id != ticket)
        continue;
      --protocol.queue_count;
      memmove(protocol.queue + i, protocol.queue + i + 1,
              (protocol.queue_count - i) * sizeof(protocol.queue[0]));
      break;
    }
    tracked_ticket = 0;
    tracked_ready = false;
  }
  unlock();
  return dispatched;
}
