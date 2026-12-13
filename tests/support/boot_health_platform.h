#pragma once
/* Narrow fake of what main/boot_health.c uses from ESP-IDF, for tests/boot_health_test.c:
 * partitions over a model flash, the OTA queries, one NVS blob, RTC memory, SHA-256. */
#include <openssl/evp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_NVS_NOT_FOUND 0x1102
#define ESP_ERR_INVALID_CRC 0x109

/* RTC memory is ordinary memory here; the fixture clears it to model a loss of power. */
#define RTC_NOINIT_ATTR
#define ESP_LOGE(tag, ...) ((void)(tag))
/* Warnings are kept by the test: the check's restarts must say why. */
void boot_health_test_warning(const char *format, ...);
#define ESP_LOGW(tag, ...) ((void)(tag), boot_health_test_warning(__VA_ARGS__))

#define ESP_PARTITION_TYPE_APP 0
#define ESP_PARTITION_TYPE_DATA 1
#define ESP_PARTITION_SUBTYPE_APP_OTA_MIN 0x10
#define ESP_PARTITION_SUBTYPE_DATA_OTA 0
typedef struct {
  int type, subtype;
  uint32_t address, size, erase_size;
} esp_partition_t;
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label);
esp_err_t esp_partition_read(const esp_partition_t *partition, size_t offset, void *data,
                             size_t size);
esp_err_t esp_partition_erase_range(const esp_partition_t *partition, size_t offset, size_t size);
esp_err_t esp_partition_write(const esp_partition_t *partition, size_t offset, const void *data,
                              size_t size);

typedef int esp_ota_img_states_t;
#define ESP_OTA_IMG_NEW 0
#define ESP_OTA_IMG_PENDING_VERIFY 1
#define ESP_OTA_IMG_VALID 2
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *start);
unsigned esp_ota_get_app_partition_count(void);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition,
                                      esp_ota_img_states_t *state);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);

/* The layout of ESP-IDF's application descriptor, up to the ELF hash. */
typedef struct {
  uint32_t magic_word, secure_version, reserv1[2];
  char version[32], project_name[32], time[16], date[16], idf_ver[32];
  uint8_t app_elf_sha256[32];
} esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);

typedef unsigned nvs_handle_t;
#define NVS_READONLY 0
#define NVS_READWRITE 1
esp_err_t nvs_open(const char *name, int mode, nvs_handle_t *handle);
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *data, size_t *size);
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t size);
esp_err_t nvs_commit(nvs_handle_t handle);
void nvs_close(nvs_handle_t handle);

void vTaskDelay(unsigned ticks);
void esp_restart(void);

/* The PSA SHA-256 calls, on the host's library. */
typedef int psa_status_t;
#define PSA_SUCCESS 0
#define PSA_ALG_SHA_256 0x02000009
typedef struct {
  EVP_MD_CTX *context;
} psa_hash_operation_t;
static inline psa_status_t psa_crypto_init(void) { return PSA_SUCCESS; }
static inline psa_hash_operation_t psa_hash_operation_init(void) {
  psa_hash_operation_t op = {EVP_MD_CTX_new()};
  return op;
}
static inline psa_status_t psa_hash_setup(psa_hash_operation_t *op, int alg) {
  return alg != PSA_ALG_SHA_256 || !op->context ||
         EVP_DigestInit_ex(op->context, EVP_sha256(), NULL) != 1;
}
static inline psa_status_t psa_hash_update(psa_hash_operation_t *op, const void *data,
                                           size_t size) {
  return EVP_DigestUpdate(op->context, data, size) != 1;
}
static inline psa_status_t psa_hash_finish(psa_hash_operation_t *op, uint8_t *digest, size_t size,
                                           size_t *length) {
  unsigned n = 0;
  int bad = size < 32 || EVP_DigestFinal_ex(op->context, digest, &n) != 1;
  *length = n;
  return bad;
}
static inline psa_status_t psa_hash_abort(psa_hash_operation_t *op) {
  EVP_MD_CTX_free(op->context);
  op->context = NULL;
  return PSA_SUCCESS;
}

/* Fixture access to the retained record of main/boot_health.c. */
void *boot_health_test_retained(size_t *size);
