#ifdef MIOT_HOST_TEST
#include "tests/support/matter_ota_platform.h"
#else
#include "ota_identity.h"
#include <app/clusters/ota-requestor/OTARequestorInterface.h>
#include <esp_log.h>
#include <esp_matter_ota.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <platform/CHIPDeviceLayer.h>

#endif
#include "matter_ota_link.h"
#if !OTA_HAS_PANEL
#include "boot_health.h"
#endif

// The requestor's driver: the MCU's maintenance lease, the progress on its panel, and the
// candidate's identity and version checked before apply. The checks do not depend on a
// synchronized wall clock (docs/OTA.md).
class TimedOTA final : public chip::DeviceLayer::ExtendedOTARequestorDriver {
  // On ESP32, BDX acknowledges EOF before the queued esp_ota_end has
  // necessarily validated the signature. Both callbacks run on CHIP.
  enum class Download { Idle, InProgress, Eof, Verified };

  bool owns_maintenance = false;
  unsigned apply_waits = 0;
  using Delay = chip::System::Clock::Seconds32;
#if !OTA_HAS_PANEL
  Download download_state = Download::Idle;
  bool cleanup_pending = false;
  void complete(Download event) {
    if (download_state == Download::Idle || download_state == event)
      return;
    if (download_state == Download::InProgress) {
      download_state = event;
      return;
    }
    download_state = Download::Idle;
    ExtendedOTARequestorDriver::UpdateDownloaded();
  }
#endif
  static void download(chip::System::Layer *, void *context) {
    auto *self = static_cast<TimedOTA *>(context);
#if !OTA_HAS_PANEL
    self->download_state = Download::InProgress;
#endif
    self->mRequestor->DownloadUpdate();
#if OTA_HAS_PANEL
    self->ScheduleDelayedAction(Delay(1), written, self);
#endif
  }
#if OTA_HAS_PANEL
  // Once a second while the image is written: the MCU's step follows the bytes the image
  // processor wrote to the slot (docs/UPDATE_PROGRESS.md).
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
  // GCC 15 reports the local Nullable read through std::optional::value_or as dangling; it is
  // a value held by this frame.
#pragma GCC diagnostic ignored "-Wdangling-pointer"
#endif
  static void written(chip::System::Layer *, void *context) {
    auto *self = static_cast<TimedOTA *>(context);
    if (!self->owns_maintenance)
      return;
    const auto percent = self->mImageProcessor->GetPercentComplete();
    if (!percent.IsNull())
      (void)mcu_link_progress(update_progress_written(percent.ValueOr(0), 100));
    self->ScheduleDelayedAction(Delay(1), written, self);
  }
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
#endif
  static void apply_watchdog(chip::System::Layer *, void *context) {
    auto *self = static_cast<TimedOTA *>(context);
    if (!self->owns_maintenance)
      return;
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *boot = esp_ota_get_boot_partition();
    if (running && boot && running->address != boot->address) {
      // Apply selected the signed candidate, but the SDK restart timer did not complete.
      // UART is still quiesced; finish the intended restart without an in-flight RPC.
      esp_restart();
      return;
    }
    self->mRequestor->CancelImageUpdate();
  }
  static void apply(chip::System::Layer *, void *context) {
    auto *self = static_cast<TimedOTA *>(context);
    if (!self->owns_maintenance) {
      self->mRequestor->CancelImageUpdate();
      return;
    }
    if (!ota_link::quiesce()) {
      if (++self->apply_waits <= 15)
        self->ScheduleDelayedAction(Delay(1), apply, self);
      else
        self->mRequestor->CancelImageUpdate();
      return;
    }
    if (chip::DeviceLayer::SystemLayer().StartTimer(chip::System::Clock::Seconds32(20),
                                                    apply_watchdog, self) != CHIP_NO_ERROR) {
      self->mRequestor->CancelImageUpdate();
      return;
    }
    uint32_t current;
    if (chip::DeviceLayer::ConfigurationMgr().GetSoftwareVersion(current) != CHIP_NO_ERROR ||
        self->mRequestor->GetTargetVersion() <= current ||
        !ota_identity_prepare(esp_ota_get_next_update_partition(nullptr),
                              self->mRequestor->GetTargetVersion(), current)) {
      ESP_LOGE("ota", "Candidate identity/version mismatch");
      self->mRequestor->CancelImageUpdate();
      return;
    }
#if OTA_HAS_PANEL
    // Written, verified at download's end and checked above: 50, before the image processor
    // selects the slot and restarts after its delay (docs/UPDATE_PROGRESS.md).
    self->CancelDelayedAction(written, self);
    (void)mcu_link_progress(UPDATE_STEP_READY);
#endif
    // Keep the UART pause through the image processor's asynchronous reboot.
    if (self->mImageProcessor->Apply() != CHIP_NO_ERROR)
      self->mRequestor->CancelImageUpdate();
  }

  static void idle_cleanup(chip::System::Layer *, void *context) {
#if OTA_HAS_PANEL
    static_cast<TimedOTA *>(context)->UpdateCancelled();
#else
    auto *self = static_cast<TimedOTA *>(context);
    self->cleanup_pending = false;
    self->owns_maintenance = false;
    ota_link::release();
#endif
  }

public:
  void HandleIdleStateEnter(chip::IdleStateReason reason) override {
#if OTA_HAS_PANEL
    // BDX queues Abort around the Idle notification. Release on a later CHIP turn,
    // after that cleanup, including paths that never invoke UpdateCancelled().
    CancelDelayedAction(download, this);
    CancelDelayedAction(apply, this);
    chip::DeviceLayer::SystemLayer().CancelTimer(apply_watchdog, this);
    if (owns_maintenance)
      ScheduleDelayedAction(Delay(1), idle_cleanup, this);
#else
    // BDX errors may enter Idle without an explicit cancellation.
    UpdateCancelled();
#endif
    ExtendedOTARequestorDriver::HandleIdleStateEnter(reason);
  }
  void ApplyFailed() {
    if (owns_maintenance)
      mRequestor->CancelImageUpdate();
  }
  void UpdateAvailable(const chip::UpdateDescription &, Delay delay) override {
#if OTA_HAS_PANEL
    CancelDelayedAction(idle_cleanup, this);
#else
    // An overlapping offer must leave the previous transfer's cleanup armed.
    if (cleanup_pending) {
      mRequestor->CancelImageUpdate();
      return;
    }
    // MJSTG1 identifies stock by the exact OEM program digest. Unknown slots stay protected.
    char version[33];
    auto other = boot_health_other(version);
    if (other != BOOT_HEALTH_OTHER_PREVIOUS && other != BOOT_HEALTH_OTHER_NONE &&
        other != BOOT_HEALTH_OTHER_STOCK) {
      mRequestor->CancelImageUpdate();
      return;
    }
#endif
    if (!ota_link::begin()) {
      mRequestor->CancelImageUpdate();
      return;
    }
    owns_maintenance = true;
    ScheduleDelayedAction(delay, download, this);
  }
#if OTA_HAS_PANEL
  void UpdateDownloaded() override { ExtendedOTARequestorDriver::UpdateDownloaded(); }
#else
  void UpdateDownloaded() override { complete(Download::Eof); }
  void ImageChecked(bool valid) {
    if (valid) {
      complete(Download::Verified);
    } else if (download_state != Download::Idle) {
      download_state = Download::Idle;
      mRequestor->CancelImageUpdate();
    }
  }
#endif
  void UpdateConfirmed(Delay delay) override {
    apply_waits = 0;
    ScheduleDelayedAction(delay, apply, this);
  }
  void UpdateCancelled() override {
#if OTA_HAS_PANEL
    CancelDelayedAction(idle_cleanup, this);
    if (owns_maintenance) {
      ota_link::release();
      owns_maintenance = false;
    }
#else
    download_state = Download::Idle;
    // EndDownload queues the processor's Abort on CHIP. Keep the UART lease
    // through that work and arm only once, regardless of Idle callback order.
    if (owns_maintenance && !cleanup_pending) {
      cleanup_pending = true;
      ScheduleDelayedAction(Delay(1), idle_cleanup, this);
    }
#endif
    chip::DeviceLayer::SystemLayer().CancelTimer(apply_watchdog, this);
    CancelDelayedAction(download, this);
#if OTA_HAS_PANEL
    CancelDelayedAction(written, this);
#endif
    CancelDelayedAction(apply, this);
    ExtendedOTARequestorDriver::UpdateCancelled();
  }
};
static TimedOTA driver;
#if !OTA_HAS_PANEL
void matter_ota_image_checked(bool valid) { driver.ImageChecked(valid); }
#endif
void matter_ota_apply_failed() { driver.ApplyFailed(); }
bool matter_ota_configure() {
  static esp_matter_ota_requestor_impl_t implementation;
  implementation.driver = &driver;
  driver.SetPeriodicQueryTimeout(86400);
  driver.SetWatchdogTimeout(300);
  esp_matter_ota_config_t config{};
  config.periodic_query_timeout = 86400;
  config.watchdog_timeout = 300;
  config.impl = &implementation;
  // Pinned SDK binds these pointers at kDnssdInitialized. Configure before start
  // to avoid a race when Wi-Fi/fabrics are already provisioned (see SDK_INTEGRATION.md).
  return esp_matter_ota_requestor_set_config(config) == ESP_OK;
}
