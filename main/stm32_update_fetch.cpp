#include "stm32_update.h"
#include "xiaomi_http.h"
#include <cstdio>
#include <cstring>
#include <new>

namespace {
constexpr uint32_t kDeadlineMs = 120000; // an MCU image is at most 208 KiB
constexpr size_t kChunk = 1024;
// The reader with its 2 KiB of buffer and the chunk: on the heap for the time of one download.
struct Download {
  XiaomiHttp http{kDeadlineMs};
  uint8_t chunk[kChunk];
};
} // namespace

extern "C" stm32_update_result_t stm32_update_fetch(const char *url, stm32_update_kind_t kind,
                                                    const uint8_t sha256[32], bool replace,
                                                    void (*progress)(unsigned percent)) {
  const bool image = kind != STM32_UPDATE_EEPROM;
  uint32_t stored;
  uint8_t digest[32];
  // What is stored already and verifies: the same content needs no write, and a backup is not
  // replaced by another one unless the request says so.
  if (stm32_update_store_verify(kind, &stored, digest)) {
    if (!memcmp(digest, sha256, 32))
      return STM32_UPDATE_DONE;
    if (kind != STM32_UPDATE_APP && !replace)
      return STM32_UPDATE_E_KEPT;
  }
  auto *download = new (std::nothrow) Download;
  if (!download)
    return STM32_UPDATE_E_BUSY;
  stm32_update_result_t result = STM32_UPDATE_E_DOWNLOAD;
  stm32_update_writer_t writer;
  do {
    if (!download->http.open(url, image ? STM32_UPDATE_IMAGE_MAX : STM32_UPDATE_EEPROM_BYTES))
      break;
    const uint32_t length = download->http.length();
    size_t part = length < kChunk ? length : kChunk;
    if (length < (image ? STM32_UPDATE_IMAGE_MIN : STM32_UPDATE_EEPROM_BYTES)) {
      result = STM32_UPDATE_E_FORMAT;
      break;
    }
    if (!download->http.read(download->chunk, part))
      break;
    // Before anything in the store is touched: what arrives must start like a slot image of
    // exactly the length the server announced.
    if (image && !stm32_update_image_head(download->chunk, length)) {
      result = STM32_UPDATE_E_FORMAT;
      break;
    }
    // This project's firmware also carries a signature that verifies with the key of this
    // image; a wrong or missing one ends here too, and the stored image stays.
    if (!stm32_update_store_admit(kind, download->chunk, length)) {
      result = STM32_UPDATE_E_SIGNATURE;
      break;
    }
    // From the release server: the version this application belongs with, and no older one.
    stm32_update_signed_t fields;
    static const uint8_t any[32]{};
    char version[20];
    if (kind == STM32_UPDATE_APP && !memcmp(sha256, any, 32) &&
        (!stm32_update_image_signed(download->chunk, &fields) ||
         snprintf(version, sizeof version, "%u.%u.%u", fields.major, fields.minor, fields.patch) <
             0 ||
         strcmp(version, MCU_RELEASE))) {
      result = STM32_UPDATE_E_FORMAT;
      break;
    }
    if (!stm32_update_store_begin(&writer, kind, length)) {
      result = STM32_UPDATE_E_STORE;
      break;
    }
    uint32_t received = 0;
    for (;;) {
      if (!stm32_update_store_append(&writer, download->chunk, part)) {
        result = STM32_UPDATE_E_STORE;
        break;
      }
      received += part;
      if (progress)
        progress((unsigned)((uint64_t)received * 100 / length));
      if (received == length)
        break;
      part = length - received < kChunk ? length - received : kChunk;
      if (!download->http.read(download->chunk, part))
        break;
    }
    if (received != length) {
      stm32_update_store_commit(&writer, nullptr);
      break;
    }
    result = stm32_update_store_commit(&writer, sha256) ? STM32_UPDATE_DONE : STM32_UPDATE_E_VERIFY;
  } while (false);
  delete download;
  return result;
}
