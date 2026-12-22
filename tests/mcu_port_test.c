/* The UART task of main/mcu_port.c against a model of ESP-IDF's UART driver: a byte buffer and a
 * queue of events. As in esp_driver_uart/src/uart.c, an event that finds the queue full is dropped
 * and its bytes stay in the buffer. The task's endless loop is left with a jump once the model has
 * nothing more to deliver. */
#include "../main/mcu_port.c"

#include <assert.h>
#include <setjmp.h>
#include <stdlib.h>

static jmp_buf out_of_the_task;
static uint8_t buffer[2048];
static size_t buffered;
static uart_event_t queue[64];
static unsigned waiting, depth;
static uint8_t fed[4096];
static size_t fed_count, fed_at_loss;
static unsigned losses, pumps, flushes, resets, idle_turns, reads, longest_turn;
static bool steady; /* a byte arrives, with its event, at each read */
static bool want_flush;
static uint32_t sequence;

static void event(uart_event_type_t type, size_t size) {
  if (waiting < depth)
    queue[waiting++] = (uart_event_t){.type = type, .size = size};
}
/* `size` bytes that the driver announces with one event. */
static void arrive(size_t size) {
  for (size_t i = 0; i < size; i++) {
    assert(buffered < sizeof buffer);
    buffer[buffered++] = (uint8_t)sequence++;
  }
  event(UART_DATA, size);
}
static void reset_model(void) {
  buffered = waiting = 0;
  fed_count = fed_at_loss = 0;
  losses = pumps = flushes = resets = idle_turns = reads = longest_turn = 0;
  steady = want_flush = false;
  sequence = 0;
}
static void run(void) {
  if (!setjmp(out_of_the_task))
    service(NULL);
}
static void fed_in_order(size_t count) {
  assert(fed_count == count);
  for (size_t i = 0; i < count; i++)
    assert(fed[i] == (uint8_t)i);
}

int64_t esp_timer_get_time(void) { return 1000000; }
void *heap_caps_aligned_calloc(size_t align, size_t n, size_t size, uint32_t caps) {
  (void)align;
  (void)caps;
  return calloc(n, size);
}
void heap_caps_free(void *p) { free(p); }
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void) { return &depth; }
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t m, TickType_t wait) {
  (void)m;
  (void)wait;
  return pdTRUE;
}
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t m) {
  (void)m;
  return pdTRUE;
}
void vSemaphoreDelete(SemaphoreHandle_t m) { (void)m; }
BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait) {
  (void)q;
  (void)wait;
  if (reads > longest_turn)
    longest_turn = reads;
  reads = 0;
  if (steady && pumps >= 8)
    longjmp(out_of_the_task, 1);
  if (!waiting) {
    if (++idle_turns > 3)
      longjmp(out_of_the_task, 1);
    return 0;
  }
  memcpy(item, &queue[0], sizeof queue[0]);
  memmove(queue, queue + 1, --waiting * sizeof queue[0]);
  return pdTRUE;
}
BaseType_t xQueueReset(QueueHandle_t q) {
  (void)q;
  waiting = 0;
  resets++;
  return pdTRUE;
}
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q) {
  (void)q;
  return waiting;
}
BaseType_t xTaskCreate(void (*entry)(void *), const char *name, uint32_t stack, void *arg,
                       UBaseType_t priority, TaskHandle_t *out) {
  (void)name;
  (void)stack;
  (void)arg;
  (void)priority;
  assert(entry == service);
  *out = &depth;
  return pdPASS;
}
esp_err_t uart_param_config(int port, const uart_config_t *config) {
  (void)port;
  (void)config;
  return ESP_OK;
}
esp_err_t uart_set_pin(int port, int tx, int rx, int rts, int cts) {
  (void)port;
  (void)tx;
  (void)rx;
  (void)rts;
  (void)cts;
  return ESP_OK;
}
esp_err_t uart_driver_install(int port, int rx, int tx, int events_depth, QueueHandle_t *q,
                              int flags) {
  (void)port;
  (void)tx;
  (void)flags;
  assert(rx == (int)sizeof buffer);
  depth = (unsigned)events_depth;
  *q = queue;
  return ESP_OK;
}
esp_err_t uart_driver_delete(int port) {
  (void)port;
  return ESP_OK;
}
int uart_write_bytes(int port, const void *data, size_t size) {
  (void)port;
  (void)data;
  return (int)size;
}
esp_err_t uart_wait_tx_done(int port, TickType_t wait) {
  (void)port;
  (void)wait;
  return ESP_OK;
}
int uart_read_bytes(int port, void *out, uint32_t size, TickType_t wait) {
  size_t n = size < buffered ? size : buffered;
  (void)port;
  (void)wait;
  memcpy(out, buffer, n);
  buffered -= n;
  memmove(buffer, buffer + n, buffered);
  reads++;
  if (steady)
    arrive(1);
  return (int)n;
}
esp_err_t uart_get_buffered_data_len(int port, size_t *size) {
  (void)port;
  *size = buffered;
  return ESP_OK;
}
esp_err_t uart_flush_input(int port) {
  (void)port;
  buffered = 0;
  flushes++;
  return ESP_OK;
}

/* The MIIO engine, the curve and the update around the task. */
bool miot_map_init(void) { return true; }
size_t miot_uart_feed(const uint8_t *bytes, size_t length, uint32_t now) {
  (void)now;
  assert(fed_count + length <= sizeof fed);
  memcpy(fed + fed_count, bytes, length);
  fed_count += length;
  return length;
}
size_t miot_uart_take_tx(uint8_t *out, size_t cap) {
  (void)out;
  (void)cap;
  return 0;
}
void miot_uart_note_tx_fail(void) {}
void miot_uart_on_rx_loss(uint32_t now) {
  (void)now;
  losses++;
  fed_at_loss = fed_count;
}
void miot_uart_on_peer_restart(uint32_t now) { (void)now; }
void miot_uart_pump(uint32_t now) {
  (void)now;
  pumps++;
}
int miot_uart_take_flush(void) {
  bool flush = want_flush;
  want_flush = false;
  return flush;
}
void miot_uart_get_diagnostics(miot_diagnostics_t *out) { (void)out; }
miot_ext_state_t miot_uart_ext_state(uint32_t *generation) {
  (void)generation;
  return 0;
}
void miot_uart_ext_info(miot_ext_info_t *out) { memset(out, 0, sizeof *out); }
void miot_uart_ext_restart(void) {}
bool miot_uart_ext_set_pending(uint16_t siid, uint16_t piid) {
  (void)siid;
  (void)piid;
  return false;
}
bool mcu_link_set_power(bool on) { return on; }
bool mcu_link_set_power_mode(bool on, uint8_t mode) { return on && mode; }
void autocurve_link_poll(uint32_t now) { (void)now; }
bool autocurve_link_take_reset(void) { return false; }
static size_t transferred;
stm32_update_link_phase_t stm32_update_link_prepare(stm32_update_link_t *link, uint32_t now) {
  (void)link;
  (void)now;
  return STM32_UPDATE_LINK_TRANSFER;
}
/* The transfer ends with its second turn. Bytes that come after it belong to nobody. */
bool stm32_update_link_turn(stm32_update_link_t *link, const uint8_t *rx, size_t size, uint32_t now,
                            int (*write_fn)(const void *, size_t)) {
  static unsigned turns;
  (void)link;
  (void)rx;
  (void)now;
  (void)write_fn;
  transferred += size;
  if (++turns < 2)
    return false;
  for (int i = 0; i < 40; i++)
    arrive(1);
  return true;
}
stm32_update_boot_t stm32_update_link_observe(stm32_update_link_t *link,
                                              const stm32_update_mcu_t *mcu) {
  (void)link;
  (void)mcu;
  return STM32_UPDATE_BOOT_NOT_RUN;
}

/* An answer of 113 bytes with an event each, while the task does not run: more than the queue
 * holds. All of it reaches the engine now, not when a later frame pushes it out. */
static void dropped_events_leave_no_byte_behind(void) {
  reset_model();
  for (int i = 0; i < 113; i++)
    arrive(1);
  assert(waiting == 32 && buffered == 113);
  run();
  fed_in_order(113);
  assert(buffered == 0 && losses == 0 && flushes == 0);
}
static void a_queue_that_never_filled_is_read_as_before(void) {
  reset_model();
  arrive(120);
  arrive(120);
  arrive(7);
  run();
  fed_in_order(247);
  assert(losses == 0);
}
/* What came before an error is read, what came with and after it is flushed, and the engine is
 * told: also when the queue overflowed behind the error. */
static void errors_still_reach_the_engine(void) {
  static const uart_event_type_t errors[] = {UART_FIFO_OVF, UART_BUFFER_FULL, UART_PARITY_ERR,
                                             UART_FRAME_ERR, UART_BREAK};
  for (size_t e = 0; e < sizeof errors / sizeof *errors; e++) {
    for (int after = 1; after <= 60; after += 59) {
      reset_model();
      arrive(3);
      arrive(2);
      event(errors[e], 0);
      for (int i = 0; i < after; i++)
        arrive(1);
      run();
      fed_in_order(5);
      assert(losses == 1 && fed_at_loss == 5 && flushes == 1 && resets == 1 && buffered == 0);
    }
  }
}
/* Bytes that keep coming do not hold the task: each turn reads what was there when it began. */
static void a_steady_stream_does_not_starve_the_pump(void) {
  reset_model();
  steady = true;
  arrive(1);
  run();
  assert(pumps == 8 && longest_turn == 1);
}
static void a_flush_the_engine_asks_for_comes_first(void) {
  reset_model();
  for (int i = 0; i < 40; i++)
    arrive(1);
  want_flush = true;
  run();
  assert(fed_count == 0 && flushes == 1 && resets == 1 && waiting == 0);
}
/* While the sender has the UART the engine gets nothing, and it starts from an empty buffer. */
static void the_hand_over_flushes_and_resets_the_queue(void) {
  static stm32_update_link_t link;
  static const stm32_update_begin_t begin;
  reset_model();
  assert(stm32_update_link_start(&link, &begin));
  for (int i = 0; i < 113; i++)
    arrive(1);
  run();
  assert(transferred == 113 && fed_count == 0);
  assert(flushes == 1 && resets == 1 && buffered == 0 && waiting == 0);
  assert(stm32_update_link_phase() == STM32_UPDATE_LINK_ENDED);
}

int main(void) {
  assert(mcu_link_init() && mcu_link_start());
  assert(depth == 32);
  dropped_events_leave_no_byte_behind();
  a_queue_that_never_filled_is_read_as_before();
  errors_still_reach_the_engine();
  a_steady_stream_does_not_starve_the_pump();
  a_flush_the_engine_asks_for_comes_first();
  the_hand_over_flushes_and_resets_the_queue();
  puts("mcu port: 6 tests passed");
  heap_caps_free(tx_scratch);
  return 0;
}
