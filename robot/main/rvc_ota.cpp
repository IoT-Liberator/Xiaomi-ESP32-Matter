#include "rvc_ota.h"
#include "boot_health.h"
#include "matter_rvc.h"
#include "robot_link.h"
#include "wifi_broker_platform.h"
#include "xiaomi_services.h"
#include <atomic>
extern "C" {
#include "miot_uart.h"
}

#ifndef RVC_OTA_HOST_TEST
#include "sdkconfig.h"
#if !CONFIG_ENABLE_OTA_REQUESTOR || RVC_BENCH_J1 || !CONFIG_SECURE_SIGNED_ON_UPDATE ||             \
    !CONFIG_SECURE_SIGNED_APPS_ECDSA_SCHEME || CONFIG_BOOTLOADER_APP_ANTI_ROLLBACK
#error "RVC OTA requires signed ECDSA updates on the broker profile without eFuse anti-rollback"
#endif
#endif

extern bool matter_ota_configure();
extern void matter_ota_apply_failed();
extern void matter_ota_image_checked(bool valid);

namespace {
// The app task owns boot_health. Keep the indication for the RPC task independent
// of the MCU transport lock. Only release the trial block once, never an OTA lease.
std::atomic<bool> trial_block{false};

boot_health_evidence_t evidence() {
  boot_health_evidence_t e{};
  rvc_miot_t state{};
  robot_link_snapshot(&state);
  constexpr unsigned required =
      RVC_HAVE_STATUS | RVC_HAVE_FAULT | RVC_HAVE_BATTERY | RVC_HAVE_CHARGING;
  e.local = wifi_broker_boot_ready() && !robot_link_desynchronized() &&
            (state.have & required) == required;
  e.configured = wifi_broker_network_configured();
  e.addressed = wifi_broker_station_addressed();
  e.lan = xiaomi_lan_serving();
  e.answered = xiaomi_lan_answered();
  // Use the state already sampled on the CHIP task by matter_rvc_tick.
  e.fabric = matter_rvc_commissioned();
  e.window = matter_rvc_window_open();
  return e;
}
} // namespace

extern "C" void rvc_ota_begin() { boot_health_begin(); }
extern "C" void rvc_ota_storage_ready() { boot_health_storage_ready(); }
extern "C" void rvc_ota_fail() { boot_health_fail(); }

extern "C" bool rvc_ota_configure() {
  // UART is now initialized, and neither of the update transports has started.
  bool pending = boot_health_may_return();
  trial_block.store(pending);
  miot_uart_maintenance_blocked(pending);
  return matter_ota_configure();
}

extern "C" void rvc_ota_image_checked(bool valid) { matter_ota_image_checked(valid); }
extern "C" void rvc_ota_apply_failed() { matter_ota_apply_failed(); }

extern "C" bool rvc_ota_busy() { return trial_block.load() || miot_uart_update_leased(); }

extern "C" void rvc_ota_tick(unsigned elapsed_seconds) {
  if (!boot_health_pending())
    return;
  const auto current = evidence();
  (void)boot_health_tick(&current, elapsed_seconds);
  if (trial_block.load() && (!boot_health_pending() || boot_health_kept())) {
    miot_uart_maintenance_blocked(false);
    trial_block.store(false);
  }
}
