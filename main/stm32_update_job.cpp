#include "stm32_update.h"
#include "stm32_update_link.h"
#include "xiaomi_policy.h"
extern "C" {
#include "mcu_link.h"
}
#include <atomic>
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
  job->link.source = stm32_update_store_source;
  job->link.context = &job->kind;
  percent.store(0);
  state.store(Installing);
  // A request in flight gets its answer first. A link that stays unhealthy does not hold the
  // update back: an MCU that sits in its bootloader's window is exactly that, and the update is
  // its way out. The sender sends nothing to a peer that does not poll.
  for (unsigned wait = 0; wait < 15 && !mcu_link_quiesce_for_maintenance(); ++wait)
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
    if (phase == STM32_UPDATE_LINK_TRANSFER)
      percent.store(stm32_update_sender_percent(&job->link.sender));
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

void run(void *opaque) {
  auto *job = static_cast<Job *>(opaque);
  stm32_update_result_t result = STM32_UPDATE_DONE;
  if (job->install)
    boot.store(STM32_UPDATE_BOOT_NOT_RUN);
  if (job->fetch)
    result = stm32_update_fetch(job->url, job->kind, job->digest, job->replace, progress);
  if (result == STM32_UPDATE_DONE && job->install)
    result = install(job);
  mcu_link_maintenance_blocked(false);
  if (result == STM32_UPDATE_DONE && job->install)
    watch_boot(job);
  delete job;
  last.store(result);
  state.store(result == STM32_UPDATE_DONE ? Idle : Failed);
  vTaskDelete(nullptr);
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
  State previous = state.load();
  if ((previous != Idle && previous != Failed) ||
      !state.compare_exchange_strong(previous, url ? Downloading : Installing)) {
    delete job;
    return false;
  }
  // The maintenance lease is the one the application's own updates take: one update at a time.
  if (!mcu_link_begin_maintenance()) {
    state.store(previous);
    delete job;
    return false;
  }
  if (url)
    strcpy(job->url, url);
  job->fetch = url != nullptr;
  job->kind = kind;
  job->install = install;
  job->replace = replace;
  job->without_backup = without_backup;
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
