#include "matter_ota_link.h"
#include "ota_identity.h"
#include "xdumper_ota.h"
#include "xiaomi_policy.h"
#include "xiaomi_services.h"
#if OTA_HAS_PANEL
extern "C" {
#include "diag_journal.h"
}
#else
#include "rvc_console.h"
#include "rvc_ota.h"
#include "rvc_stock.h"
#endif
#include "sdkconfig.h"
#include "xiaomi_http.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <esp_app_desc.h>
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lib/core/OTAImageHeader.h>
#include <lwip/inet.h>
#include <new>
#include <platform/ConfigurationManager.h>
#include <psa/crypto.h>

namespace {
enum State { Idle, Downloading, Installing, Failed };
std::atomic<State> state{Idle};
std::atomic<unsigned> progress{0};
struct Job {
  char url[256];
  uint8_t digest[16];
  uint8_t buffer[2048];
  bool maintenance, reinstall;
#if !OTA_HAS_PANEL
  bool restore_stock;
#endif
};
/* LAN OTA accepts an explicitly authenticated owner's URL. Restrict this initial
 * transport to literal private IPv4 HTTP origins, without redirects or userinfo.
 * Integrity is provided by the retained app signature, never by MD5/HTTP. */
void update(void *opaque) {
  auto *job = static_cast<Job *>(opaque);
  // Large transfer/HTTP buffers are on the heap; the task stack stays bounded.
  auto *http = new (std::nothrow) XiaomiHttp;
  esp_ota_handle_t ota = 0;
  bool ok = false;
  uint8_t *buffer = job->buffer;
  uint8_t md5_value[16], sha_value[32], expected_sha[32];
  psa_hash_operation_t md5 = psa_hash_operation_init(), sha = psa_hash_operation_init();
  size_t md5_length = 0, sha_length = 0;
  chip::OTAImageHeaderParser parser;
  parser.Init();
  const esp_partition_t *target = esp_ota_get_next_update_partition(nullptr);
  // Where it stopped, for the log and the diagnostic journal (docs/DIAG_JOURNAL.md).
  const char *why = "download not started";
#if !OTA_HAS_PANEL
  size_t received = 0;
  int code = 0;
#endif
  do {
    if (!http || !target || target->address == esp_ota_get_running_partition()->address ||
        !http->open(job->url, target->size + 1040) || !http->read(buffer, 16))
      break;
    uint32_t candidate = 0, current = 0;
    size_t payload_size, part;
#if !OTA_HAS_PANEL
    size_t signed_size;
    if (job->restore_stock) {
      // The owner supplies a signed ESP app, without a Matter container.
      // Pin the original program independently of the owner's signature.
      why = "wrong stock package";
      payload_size = RVC_STOCK_SIZE + RVC_STOCK_SIGNATURE_SIZE;
      signed_size = RVC_STOCK_SIZE;
      part = 16;
      if (http->length() != payload_size || payload_size > target->size || buffer[0] != 0xe9 ||
          !buffer[1] || psa_crypto_init() != PSA_SUCCESS ||
          psa_hash_setup(&md5, PSA_ALG_MD5) != PSA_SUCCESS ||
          psa_hash_setup(&sha, PSA_ALG_SHA_256) != PSA_SUCCESS)
        break;
      memcpy(expected_sha, rvc_stock_sha256, sizeof(expected_sha));
    } else
#endif
    {
      uint32_t magic, header_size;
      uint64_t total;
      // ESP32 is little-endian, matching the Matter fixed OTA header encoding.
      memcpy(&magic, buffer, 4);
      memcpy(&total, buffer + 4, 8);
      memcpy(&header_size, buffer + 12, 4);
      why = "not a Matter OTA container";
      if (magic != chip::kOTAImageFileIdentifier || total != http->length() || !header_size ||
          header_size > 1024 || !http->read(buffer + 16, header_size))
        break;
      why = "wrong product or version";
      chip::ByteSpan encoded(buffer, 16 + header_size);
      chip::OTAImageHeader header;
      if (parser.AccumulateAndDecode(encoded, header) != CHIP_NO_ERROR || !encoded.empty() ||
          header.mVendorId != CONFIG_DEVICE_VENDOR_ID ||
          header.mProductId != CONFIG_DEVICE_PRODUCT_ID || header.mPayloadSize < 288 ||
          header.mPayloadSize > target->size || total != 16 + header_size + header.mPayloadSize ||
          header.mImageDigestType != chip::OTAImageDigestType::kSha256 ||
          header.mImageDigest.size() != 32 || header.mSoftwareVersionString.empty() ||
          header.mSoftwareVersionString.size() >= 32)
        break;
      char candidate_version[32];
      memcpy(candidate_version, header.mSoftwareVersionString.data(),
             header.mSoftwareVersionString.size());
      candidate_version[header.mSoftwareVersionString.size()] = 0;
      if (strlen(candidate_version) != header.mSoftwareVersionString.size() ||
          !xiaomi_version_number(candidate_version, &candidate) ||
          candidate != header.mSoftwareVersion ||
          chip::DeviceLayer::ConfigurationMgr().GetSoftwareVersion(current) != CHIP_NO_ERROR ||
          !xdumper::version_ok(job->maintenance, candidate, current, job->reinstall) ||
          (header.mMinApplicableVersion.HasValue() &&
           current < header.mMinApplicableVersion.Value()) ||
          (header.mMaxApplicableVersion.HasValue() &&
           current > header.mMaxApplicableVersion.Value()))
        break;
      memcpy(expected_sha, header.mImageDigest.data(), 32);
      why = "wrong application or version";
      if (psa_crypto_init() != PSA_SUCCESS || psa_hash_setup(&md5, PSA_ALG_MD5) != PSA_SUCCESS ||
          psa_hash_update(&md5, buffer, 16 + header_size) != PSA_SUCCESS ||
          psa_hash_setup(&sha, PSA_ALG_SHA_256) != PSA_SUCCESS || !http->read(buffer, 288) ||
          buffer[0] != 0xe9 || !buffer[1])
        break;
      esp_app_desc_t incoming;
      memcpy(&incoming, buffer + 32, sizeof(incoming));
      if (incoming.magic_word != ESP_APP_DESC_MAGIC_WORD ||
          !xdumper::descriptor_ok(job->maintenance, incoming.project_name, incoming.version,
                                  ota_identity_project(incoming.project_name), candidate_version))
        break;
      payload_size = header.mPayloadSize;
      part = 288;
#if !OTA_HAS_PANEL
      signed_size = payload_size;
#endif
    }
#if !OTA_HAS_PANEL
    why = "flash begin";
    code = esp_ota_begin(target, payload_size, &ota);
    if (code != ESP_OK)
      break;
    why = "digest update";
#else
    why = "write failed or download stopped";
    if (esp_ota_begin(target, payload_size, &ota) != ESP_OK)
      break;
    size_t received = 0;
#endif
    do {
      if (http->expired() || psa_hash_update(&md5, buffer, part) != PSA_SUCCESS ||
#if !OTA_HAS_PANEL
          (received < signed_size &&
           psa_hash_update(&sha, buffer,
                           part < signed_size - received ? part : signed_size - received) !=
               PSA_SUCCESS))
        break;
      code = esp_ota_write(ota, buffer, part);
      if (code != ESP_OK) {
        why = "flash write";
        break;
      }
#else
          psa_hash_update(&sha, buffer, part) != PSA_SUCCESS ||
          esp_ota_write(ota, buffer, part) != ESP_OK)
        break;
#endif
      received += part;
      progress.store((unsigned)(received * 100 / payload_size));
#if OTA_HAS_PANEL
      // The MCU's step follows what is written to the slot, not what was downloaded.
      (void)mcu_link_progress(update_progress_written(received, payload_size));
#endif
      if (received == payload_size)
        break;
      part = payload_size - received;
      if (part > sizeof(job->buffer))
        part = sizeof(job->buffer);
      if (!http->read(buffer, part))
        break;
    } while (true);
    if (received == payload_size && !http->expired())
      why = "digest mismatch";
    if (received != payload_size || http->expired() ||
        psa_hash_finish(&md5, md5_value, sizeof md5_value, &md5_length) != PSA_SUCCESS ||
        md5_length != 16 || memcmp(md5_value, job->digest, 16) ||
        psa_hash_finish(&sha, sha_value, sizeof sha_value, &sha_length) != PSA_SUCCESS ||
        sha_length != 32 || memcmp(sha_value, expected_sha, 32))
      break;
    // esp_ota_end verifies the retained ECDSA application signature in this build.
    why = "bad signature";
    esp_err_t verified = esp_ota_end(ota);
    ota = 0;
    if (verified != ESP_OK)
      break;
    why = "MCU link not idle in 15 s";
    state.store(Installing);
    for (unsigned wait = 0; wait < 15; ++wait) {
      if (ota_link::quiesce()) {
        // The maintenance image returns to the running application. Keep its confirmation
        // record and its OTA version. Read back the signed descriptor before selecting it.
        esp_app_desc_t installed{};
        bool prepared =
            job->maintenance
                ? esp_ota_get_partition_description(target, &installed) == ESP_OK &&
                      installed.magic_word == ESP_APP_DESC_MAGIC_WORD &&
                      xdumper::descriptor_ok(true, installed.project_name, installed.version,
                                             nullptr, esp_app_get_description()->version)
                :
#if !OTA_HAS_PANEL
                job->restore_stock ||
#endif
                    ota_identity_prepare(target, candidate, current);
        ok = prepared && esp_ota_set_boot_partition(target) == ESP_OK;
        why = "slot not selected";
        break;
      }
      vTaskDelay(pdMS_TO_TICKS(1000));
    }
  } while (false);
  if (ota)
    esp_ota_abort(ota);
  parser.Clear();
  psa_hash_abort(&md5);
  psa_hash_abort(&sha);
#if !OTA_HAS_PANEL
  if (!ok) {
    const auto d = http ? http->diagnostic() : XiaomiHttp::Diagnostic{};
    RVC_LOG(E, "LAN OTA failed: %s code=%d body=%u written=%u", d.reason ? d.reason : why,
            d.reason ? d.code : code, (unsigned)d.offset, (unsigned)received);
  }
#endif
  delete http;
  delete job;
  if (ok) {
#if OTA_HAS_PANEL
    // Written, verified and selected: 50, given 2 s to reach the MCU before the restart
    // (docs/UPDATE_PROGRESS.md). The normal startup gate validates the new image or rolls back.
    (void)mcu_link_progress(UPDATE_STEP_READY);
    ESP_LOGI("xiaomi_ota", "Update installed; restarting into it");
    diag_event(DIAG_RESTART_SCHEDULED, 1);
    vTaskDelay(pdMS_TO_TICKS(2000));
#endif
    esp_restart();
  }
#if OTA_HAS_PANEL
  ESP_LOGE("xiaomi_ota", "Update failed: %s", why);
#endif
  ota_link::release();
  state.store(Failed);
  vTaskDelete(nullptr);
}
} // namespace
enum class Operation { Update, Reinstall, Backup, Restore };
static bool start_job(const char *url, const char *md5, Operation operation) {
  if (!xiaomi_lan_ota_url(url) || !md5 || strlen(md5) != 32)
    return false;
  auto *job = new (std::nothrow) Job{};
  if (!job)
    return false;
  for (unsigned i = 0; i < 16; ++i) {
    unsigned v = 0;
    for (unsigned j = 0; j < 2; ++j) {
      char c = md5[i * 2 + j];
      int digit = c >= '0' && c <= '9'   ? c - '0'
                  : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                         : -1;
      if (digit < 0) {
        delete job;
        return false;
      }
      v = v * 16 + digit;
    }
    job->digest[i] = v;
  }
  State previous = state.load();
  if ((previous != Idle && previous != Failed) ||
      !state.compare_exchange_strong(previous, Downloading)) {
    delete job;
    return false;
  }
  if (!ota_link::begin()) {
    state.store(previous);
    delete job;
    return false;
  }
#if !OTA_HAS_PANEL
  job->restore_stock = operation == Operation::Restore;
#endif
  job->maintenance = operation == Operation::Backup;
  job->reinstall = operation == Operation::Reinstall;
  strcpy(job->url, url);
  progress.store(0);
  if (xTaskCreate(update, "miio_ota", 8192, job, 4, nullptr) != pdPASS) {
    ota_link::release();
    state.store(Failed);
    delete job;
    return false;
  }
  return true;
}
extern "C" bool xiaomi_ota_start(const char *url, const char *md5, bool same_version) {
  return start_job(url, md5, same_version ? Operation::Reinstall : Operation::Update);
}
extern "C" bool xiaomi_xdumper_start(const char *url, const char *md5) {
  return start_job(url, md5, Operation::Backup);
}
#if !OTA_HAS_PANEL
extern "C" bool rvc_restore_stock(const char *url, const char *md5) {
  return start_job(url, md5, Operation::Restore);
}
#endif
extern "C" const char *xiaomi_ota_state(void) {
  switch (state.load()) {
  case Idle:
    return "idle";
  case Downloading:
    return "downloading";
  case Installing:
    return "installing";
  default:
    return "failed";
  }
}
extern "C" unsigned xiaomi_ota_progress(void) { return progress.load(); }
