#include "stm32_update.h"
#include "stm32_update_link.h"
#include "xiaomi_policy.h"
extern "C" {
#include "mcu_link.h"
}
#include <atomic>
#include <cstdio>
#include <cstring>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <new>

namespace {
enum State { Idle, Downloading, Installing, Failed };
std::atomic<State> state{Idle};
std::atomic<unsigned> percent{0};
std::atomic<stm32_update_result_t> last{STM32_UPDATE_DONE};
std::atomic<stm32_update_eeprom_t> eeprom{STM32_UPDATE_EEPROM_NOT_CHECKED};
std::atomic<stm32_update_boot_t> boot{STM32_UPDATE_BOOT_NOT_RUN};
/* How long the MCU is watched after the end of a transfer (docs/MIIO_EXTENSIONS.md section 7). */
constexpr uint32_t kBootWatchMs = 60000;
/* A transfer that the bootloader started and that did not finish leaves it inside its session,
 * in which a second transfer cannot succeed (STOCK_BOOTLOADER.md section 6). The session ends
 * by itself: 16 s of the receiver's waits, then what is left of a 20 s window. The real
 * durations are unmeasured (its question Q2), hence the margin. */
constexpr uint32_t kSessionSeconds = 90;
std::atomic<uint32_t> not_before{0}; // seconds since start
uint32_t seconds() { return (uint32_t)(esp_timer_get_time() / 1000000); }

struct Job {
  char url[256];
  uint8_t digest[32];
  stm32_update_kind_t kind;
  bool fetch, install, replace, without_backup;
  bool resumed;
  bool release; // from the release server: what it does not have is no fault of the unit
  stm32_update_link_t link;
};
void progress(unsigned value) { percent.store(value); }

stm32_update_result_t install(Job *job) {
  stm32_update_begin_t begin{};
  if (seconds() < not_before.load())
    return STM32_UPDATE_E_WAIT;
  // Verified now, from flash: the image with its signature, and beside this project's firmware
  // the way back.
  if (!stm32_update_link_describe(&job->link, job->kind, job->without_backup, &begin))
    return STM32_UPDATE_E_NOTHING;
#if PURIFIER_WITH_RAW_LOADER
  // From here on a power cut may leave the MCU without an application.
  if (PURIFIER_RAW_LOADER && !stm32_update_store_pending_set(job->kind, begin.sha256))
    return STM32_UPDATE_E_STORE;
#endif
  job->link.source = stm32_update_store_source;
  job->link.context = &job->kind;
  percent.store(0);
  state.store(Installing);
  // A request in flight gets its answer first. A link that stays unhealthy does not hold the
  // update back: an MCU that sits in its bootloader's window is exactly that, and the update is
  // its way out. The sender sends nothing to a peer that does not poll.
  // After a restart the bootloader's window is open now: no wait for an answer it never gives.
  const unsigned quiet_s = job->resumed ? 1 : 15;
  for (unsigned wait = 0; wait < quiet_s && !mcu_link_quiesce_for_maintenance(); ++wait)
    vTaskDelay(pdMS_TO_TICKS(1000));
  // An MCU that has just restarted announces itself before it polls: the hand-over waits for
  // its first poll, bounded (the sender answers its announcement too, should it restart later).
  for (unsigned wait = 0; wait < 50 && !stm32_update_link_peer_ready(); ++wait)
    vTaskDelay(pdMS_TO_TICKS(100));
  if (!stm32_update_link_start(&job->link, &begin))
    return STM32_UPDATE_E_BUSY;
  stm32_update_link_phase_t phase;
  while ((phase = stm32_update_link_phase()) == STM32_UPDATE_LINK_HANDOVER ||
         phase == STM32_UPDATE_LINK_TRANSFER) {
    if (phase == STM32_UPDATE_LINK_TRANSFER) {
      // All data bytes may be acknowledged while EOT is still outstanding.
      unsigned data = stm32_update_sender_percent(&job->link.sender);
      percent.store(data < 100 ? data : 99);
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  stm32_update_link_close();
  // Nothing is asked about the EEPROM any more (docs/MCU_UPDATE.md, "The EEPROM on the way back").
  if (job->kind == STM32_UPDATE_STOCK)
    eeprom.store(job->link.eeprom);
  if (phase == STM32_UPDATE_LINK_REFUSED)
    return STM32_UPDATE_E_REFUSED;
  const stm32_update_sender_t &sender = job->link.sender;
  if (sender.phase == STM32_UPDATE_SENT) {
    // The final block and EOT can both be acknowledged between two progress samples.
    percent.store(100);
    boot.store(STM32_UPDATE_BOOT_WAITING);
    return STM32_UPDATE_DONE; // transferred; what the MCU starts is watched next (watch_boot)
  }
  if (!stm32_update_sender_started(&sender))
    return STM32_UPDATE_E_NOT_STARTED;
  not_before.store(seconds() + kSessionSeconds);
  return sender.error == STM32_UPDATE_NOT_CONFIRMED ? STM32_UPDATE_E_UNCONFIRMED
                                                    : STM32_UPDATE_E_TRANSFER;
}

/* After the transfer, with the maintenance lease given back so that the port can find the MCU
 * again (MIIO readback, the probe of service 91): what it started, for up to kBootWatchMs. The
 * job's state stays "installing" meanwhile. The way back waits the whole time, since the probe
 * may still find this project's firmware after the MIIO readback. */
void watch_boot(Job *job) {
  stm32_update_boot_t seen = STM32_UPDATE_BOOT_WAITING;
  for (uint32_t waited = 0; waited < kBootWatchMs; waited += 200) {
    seen = stm32_update_link_watch(&job->link);
    boot.store(seen);
    if (seen == STM32_UPDATE_BOOT_CONFIRMED || seen == STM32_UPDATE_BOOT_MISMATCH)
      break;
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  if (seen == STM32_UPDATE_BOOT_WAITING)
    seen = STM32_UPDATE_BOOT_NOT_SEEN;
  boot.store(seen);
  ESP_LOGI("mcu_update", "After the transfer: %d", (int)seen);
}

#if PURIFIER_WITH_RAW_LOADER
/* The start of the new application can restart this chip too, right after the last block. What
 * runs now decides how the update ended. Nothing is sent. */
stm32_update_result_t settle(Job *job) {
  if (!stm32_update_link_describe(&job->link, job->kind, true, &job->link.begin))
    return STM32_UPDATE_E_NOTHING;
  job->link.sender.phase = STM32_UPDATE_SENT;
  boot.store(STM32_UPDATE_BOOT_WAITING);
  watch_boot(job);
  return boot.load() == STM32_UPDATE_BOOT_MISMATCH ? STM32_UPDATE_E_NOT_STARTED : STM32_UPDATE_DONE;
}
/* The bootloader writes over the application, so a transfer that started is repeated until one is
 * complete. The record is dropped when the MCU has an application: after a complete transfer, or
 * when the first offer was never taken and the MCU answers as before. */
constexpr unsigned kAttempts = 20;
stm32_update_result_t install_until_complete(Job *job) {
  stm32_update_result_t result = STM32_UPDATE_E_BUSY;
  bool started = job->resumed, transferred = false;
  for (unsigned attempt = 0; attempt < kAttempts; ++attempt) {
    // Every other attempt comes at once: a bootloader that starts over takes it, and one that
    // does not has nothing left to lose. The one after it waits until the old session is over.
    if (attempt % 2)
      not_before.store(0);
    while (seconds() < not_before.load())
      vTaskDelay(pdMS_TO_TICKS(1000));
    result = install(job);
    if (result == STM32_UPDATE_DONE) {
      // The end of the transfer says nothing of what runs. Only an application that answers does.
      started = transferred = true;
      mcu_link_maintenance_blocked(false);
      watch_boot(job);
      if (boot.load() != STM32_UPDATE_BOOT_NOT_SEEN) {
        if (!stm32_update_store_pending_clear())
          ESP_LOGE("mcu_update", "The update record stays");
        return result;
      }
      result = STM32_UPDATE_E_UNCONFIRMED;
      while (!mcu_link_begin_maintenance())
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (result == STM32_UPDATE_E_NOTHING || result == STM32_UPDATE_E_STORE)
      break;
    // An application that announced itself, to the sender or between two attempts, runs. It gets no
    // second transfer. A version known from before the update says nothing, hence `transferred`.
    char version[5];
    if (result == STM32_UPDATE_E_NOT_STARTED &&
        (job->link.sender.peer_restarted ||
         (job->resumed && !transferred && mcu_link_mcu_version(version)))) {
      mcu_link_maintenance_blocked(false);
      result = settle(job);
      if (boot.load() != STM32_UPDATE_BOOT_NOT_SEEN) {
        (void)stm32_update_store_pending_clear();
        return result;
      }
      while (!mcu_link_begin_maintenance())
        vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    transferred |= result == STM32_UPDATE_E_TRANSFER || result == STM32_UPDATE_E_UNCONFIRMED;
    started |= result == STM32_UPDATE_E_TRANSFER || result == STM32_UPDATE_E_UNCONFIRMED;
    if (!started) {
      (void)stm32_update_store_pending_clear();
      break;
    }
    ESP_LOGE("mcu_update", "Attempt %u ended with %d, again", attempt + 1, (int)result);
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
  return result;
}
/* An application answers a readback or says its version, the bootloader only polls. After a power
 * cut the bootloader may poll for no more than 20 s, so this decides early and asks by itself: the
 * start of Matter may still be going on. */
bool application_runs() {
  char version[5];
  bool known = false;
  for (unsigned waited = 0; waited < (known ? 400u : 80u); ++waited) {
    if (waited % 10 == 0 && !mcu_link_requests_pending())
      (void)mcu_link_poll();
    if (mcu_link_readback_healthy())
      return true;
    known = known || mcu_link_mcu_version(version);
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  return known;
}
#endif

void run(void *opaque) {
  auto *job = static_cast<Job *>(opaque);
  stm32_update_result_t result = STM32_UPDATE_DONE;
  if (job->install)
    boot.store(STM32_UPDATE_BOOT_NOT_RUN);
  if (job->fetch)
    result = stm32_update_fetch(job->url, job->kind, job->digest, job->replace, progress);
#if PURIFIER_WITH_RAW_LOADER
  if (job->resumed) {
    // Without the lease, which stops the readbacks this looks for.
    const bool runs = application_runs();
    // The image is checked here, on this task's stack. Without it there is nothing to go on with.
    if (runs || !stm32_update_store_pending(&job->kind)) {
      if (runs && stm32_update_store_pending(&job->kind))
        result = settle(job);
      (void)stm32_update_store_pending_clear();
      delete job;
      last.store(result);
      state.store(result == STM32_UPDATE_DONE ? Idle : Failed);
      vTaskDelete(nullptr);
      return;
    }
    while (!mcu_link_begin_maintenance())
      vTaskDelay(pdMS_TO_TICKS(1000));
  }
  if (PURIFIER_RAW_LOADER && result == STM32_UPDATE_DONE && job->install)
    result = install_until_complete(job);
#endif
  if (!PURIFIER_RAW_LOADER && result == STM32_UPDATE_DONE && job->install)
    result = install(job);
  mcu_link_maintenance_blocked(false);
  if (!PURIFIER_RAW_LOADER && result == STM32_UPDATE_DONE && job->install)
    watch_boot(job);
  const State end = result == STM32_UPDATE_DONE || job->release ? Idle : Failed;
  delete job;
  last.store(result);
  state.store(end);
  vTaskDelete(nullptr);
}
// Takes the job over, also when it cannot start.
bool launch(Job *job) {
  State previous = state.load();
  job->fetch = job->url[0] != 0;
  if ((previous != Idle && previous != Failed) ||
      !state.compare_exchange_strong(previous, job->fetch ? Downloading : Installing)) {
    delete job;
    return false;
  }
  // The maintenance lease is the one the application's own updates take: one update at a time.
  if (!mcu_link_begin_maintenance()) {
    state.store(previous);
    delete job;
    return false;
  }
  percent.store(0);
  if (xTaskCreate(run, "mcu_update", 8192, job, 4, nullptr) != pdPASS) {
    mcu_link_maintenance_blocked(false);
    last.store(STM32_UPDATE_E_BUSY);
    state.store(Failed);
    delete job;
    return false;
  }
  return true;
}
} // namespace

extern "C" bool stm32_update_start(const char *url, const char *sha256_hex,
                                   stm32_update_kind_t kind, bool install, bool replace,
                                   bool without_backup) {
  // Only MCU images are offered to the MCU; the EEPROM is stored and nothing else.
  if ((install && kind == STM32_UPDATE_EEPROM) || (!url && !install) ||
      (url && (!xiaomi_lan_ota_url(url) || !sha256_hex || strlen(sha256_hex) != 64)))
    return false;
  auto *job = new (std::nothrow) Job{};
  if (!job)
    return false;
  for (unsigned i = 0; url && i < 64; ++i) {
    char c = sha256_hex[i];
    int digit = c >= '0' && c <= '9'   ? c - '0'
                : c >= 'a' && c <= 'f' ? c - 'a' + 10
                : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                       : -1;
    if (digit < 0) {
      delete job;
      return false;
    }
    job->digest[i / 2] = (uint8_t)(job->digest[i / 2] << 4 | digit);
  }
  if (url)
    strcpy(job->url, url);
  job->kind = kind;
  job->install = install;
  job->replace = replace;
  job->without_backup = without_backup;
  return launch(job);
}
extern "C" bool stm32_update_start_release(void) {
  auto *job = new (std::nothrow) Job{};
  if (!job)
    return false;
  // The digest stays zero: any, as long as it is signed (main/stm32_update_store.h).
  snprintf(job->url, sizeof job->url, MCU_RELEASE_URL "/v" MCU_RELEASE "/%s.signed.bin",
           strrchr(MIOT_PRODUCT_MODEL, '.') + 1);
  job->kind = STM32_UPDATE_APP;
  job->release = true;
  return launch(job);
}
extern "C" void stm32_update_resume(void) {
#if PURIFIER_WITH_RAW_LOADER
  State idle = Idle;
  if (!stm32_update_store_pending_recorded() || !state.compare_exchange_strong(idle, Installing))
    return;
  auto *job = new (std::nothrow) Job{};
  if (!job) {
    state.store(Idle);
    return;
  }
  job->install = job->resumed = job->without_backup = true;
  percent.store(0);
  if (xTaskCreate(run, "mcu_update", 8192, job, 4, nullptr) != pdPASS) {
    state.store(Idle);
    delete job;
  }
#endif
}
extern "C" const char *stm32_update_state(void) {
  switch (state.load()) {
  case Downloading:
    return "downloading";
  case Installing:
    return "installing";
  case Failed:
    return "failed";
  default:
    return nullptr;
  }
}
extern "C" unsigned stm32_update_progress(void) { return percent.load(); }
extern "C" stm32_update_result_t stm32_update_last_result(void) { return last.load(); }
extern "C" stm32_update_eeprom_t stm32_update_eeprom_check(void) { return eeprom.load(); }
extern "C" stm32_update_boot_t stm32_update_boot(void) { return boot.load(); }
