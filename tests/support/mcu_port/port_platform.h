#pragma once
/* ESP-IDF and FreeRTOS calls used by the UART owner and the MCU update job. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_LOGE(tag, ...) ((void)(tag))
#define ESP_LOGI(tag, ...) ((void)(tag))
int64_t esp_timer_get_time(void);
#define MALLOC_CAP_DEFAULT 0
void *heap_caps_aligned_calloc(size_t align, size_t n, size_t size, uint32_t caps);
void heap_caps_free(void *p);

typedef void *SemaphoreHandle_t;
typedef void *QueueHandle_t;
typedef void *TaskHandle_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
#define pdTRUE 1
#define pdPASS 1
#define portMAX_DELAY 0xffffffffu
#define pdMS_TO_TICKS(ms) (ms)
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t mutex, TickType_t wait);
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t mutex);
void vSemaphoreDelete(SemaphoreHandle_t mutex);
BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t wait);
BaseType_t xQueueReset(QueueHandle_t queue);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t queue);
BaseType_t xTaskCreate(void (*entry)(void *), const char *name, uint32_t stack, void *arg,
                       UBaseType_t priority, TaskHandle_t *out);

void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t task);

typedef enum {
  UART_DATA,
  UART_BREAK,
  UART_BUFFER_FULL,
  UART_FIFO_OVF,
  UART_FRAME_ERR,
  UART_PARITY_ERR,
} uart_event_type_t;
typedef struct {
  uart_event_type_t type;
  size_t size;
  bool timeout_flag;
} uart_event_t;
typedef struct {
  int baud_rate, data_bits, parity, stop_bits, flow_ctrl, source_clk;
} uart_config_t;
enum {
  UART_NUM_1 = 1,
  UART_DATA_8_BITS = 3,
  UART_PARITY_DISABLE = 0,
  UART_STOP_BITS_1 = 1,
  UART_HW_FLOWCTRL_DISABLE = 0,
  UART_SCLK_DEFAULT = 0,
  UART_PIN_NO_CHANGE = -1,
};
esp_err_t uart_param_config(int port, const uart_config_t *config);
esp_err_t uart_set_pin(int port, int tx, int rx, int rts, int cts);
esp_err_t uart_driver_install(int port, int rx, int tx, int depth, QueueHandle_t *queue, int flags);
esp_err_t uart_driver_delete(int port);
int uart_write_bytes(int port, const void *data, size_t size);
esp_err_t uart_wait_tx_done(int port, TickType_t wait);
int uart_read_bytes(int port, void *out, uint32_t size, TickType_t wait);
esp_err_t uart_get_buffered_data_len(int port, size_t *size);
esp_err_t uart_flush_input(int port);
