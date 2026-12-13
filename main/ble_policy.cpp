#include "ble_policy.h"

#include <app/server/Server.h>
#include <atomic>
#include <esp_bt.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lib/core/TLV.h>
#include <lib/support/DefaultStorageKeyAllocator.h>
#include <platform/CHIPDeviceLayer.h>
#include <platform/KeyValueStoreManager.h>
#include <sdkconfig.h>
extern "C" {
#include "service_plan.h"
// Public in NimBLE (host/src/ble_gap.c) but not declared in its headers: every connection the
// host holds, whoever made it.
typedef int ble_gap_conn_foreach_handle_fn(uint16_t conn_handle, void *arg);
void ble_gap_conn_foreach_handle(ble_gap_conn_foreach_handle_fn *cb, void *arg);
int ble_gap_terminate(uint16_t conn_handle, uint8_t hci_reason); // host/ble_gap.h
}
#if CONFIG_XIAOMI_BLE
extern "C" {
#include "ble_coordinator.h"
}
#endif

namespace {
std::atomic<bool> off;
bool released;
service_ble_boot_t boot_mode = SERVICE_BLE_ON;

bool stored(const chip::StorageKeyName &key) {
  size_t bytes = 0;
  CHIP_ERROR err = chip::DeviceLayer::PersistedStorage::KeyValueStoreMgr().Get(key.KeyName(),
                                                                               nullptr, 0, &bytes);
  return err == CHIP_NO_ERROR || err == CHIP_ERROR_BUFFER_TOO_SMALL;
}

// Before the fabric table is loaded (it is, by the server's start, after the BLE manager's first
// turn): a fabric is an index of the fabric table's list (`g/fidx`, as FabricTable stores it)
// whose operational certificate is stored. The table skips one whose certificate is missing.
bool fabric_stored() {
  using chip::DefaultStorageKeyAllocator;
  uint8_t buffer[64];
  size_t size = 0;
  if (chip::DeviceLayer::PersistedStorage::KeyValueStoreMgr().Get(
          DefaultStorageKeyAllocator::FabricIndexInfo().KeyName(), buffer, sizeof buffer, &size) !=
      CHIP_NO_ERROR)
    return false;
  chip::TLV::ContiguousBufferTLVReader reader;
  chip::TLV::TLVType outer, list;
  reader.Init(buffer, size);
  if (reader.Next(chip::TLV::kTLVType_Structure, chip::TLV::AnonymousTag()) != CHIP_NO_ERROR ||
      reader.EnterContainer(outer) != CHIP_NO_ERROR ||
      reader.Next(chip::TLV::ContextTag(0)) != CHIP_NO_ERROR ||
      reader.Next(chip::TLV::kTLVType_Array, chip::TLV::ContextTag(1)) != CHIP_NO_ERROR ||
      reader.EnterContainer(list) != CHIP_NO_ERROR)
    return true; // unreadable: assume a fabric, Bluetooth LE stays off as before
  while (reader.Next() == CHIP_NO_ERROR) {
    chip::FabricIndex index = chip::kUndefinedFabricIndex;
    if (reader.Get(index) == CHIP_NO_ERROR && stored(DefaultStorageKeyAllocator::FabricNOC(index)))
      return true;
  }
  return false;
}

void release(intptr_t) {
  // The BLE manager's first turn has run by now (it was queued at the stack's start, before
  // this): it found the service disabled and the host never started, and it reads nothing of
  // the Bluetooth component again. Only then may that memory go to the heap. After a stop at
  // runtime, the host task ends and the controller goes idle a moment after the BLE manager's
  // own deinit: tried again until then.
  if (released || !off.load())
    return;
  static unsigned waits;
  if (xTaskGetHandle("nimble_host") ||
      esp_bt_controller_get_status() != ESP_BT_CONTROLLER_STATUS_IDLE) {
    if (++waits > 30) { // a minute: the controller did not stop; its memory stays where it is
      ESP_LOGE("ble", "BLE did not stop; memory kept");
      return;
    }
    (void)chip::DeviceLayer::SystemLayer().StartTimer(
        chip::System::Clock::Seconds32(2), [](chip::System::Layer *, void *) { release(0); },
        nullptr);
    return;
  }
  released = true;
  size_t before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
  if (esp_bt_mem_release(ESP_BT_MODE_BTDM) != ESP_OK)
    ESP_LOGE("ble", "BLE memory not released");
  else
    ESP_LOGI("ble", "Bluetooth LE memory released: free heap %u -> %u, largest block %u",
             (unsigned)before, (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

// The BLE manager's shutdown, before or after the host started. Never undone in this start: the
// SDK's manager cannot start the host again (docs/SERVICE_LIFECYCLE.md, step 2).
void stop() {
  off.store(true);
#if CONFIG_XIAOMI_BLE
  // Latches the coordinator released before the queue goes: no later event of the stack can
  // re-arm its timer on a queue a shutdown deletes (tests/ble_coordinator_test.c, release()).
  (void)ble_coordinator_release();
#endif
  chip::DeviceLayer::Internal::BLEMgr().Shutdown();
}
} // namespace

extern "C" void threeh_ble_boot(bool network_configured) {
  boot_mode = service_ble_boot(network_configured, network_configured && fabric_stored());
  if (boot_mode != SERVICE_BLE_OFF)
    return;
  // Before the CHIP task runs: its first DriveBLEState sees the service disabled and does not
  // start the NimBLE host (the SDK's BLEManagerImpl::_Shutdown(); nothing was started to stop).
  stop();
}

extern "C" void ble_policy_release(void) {
  if (off.load())
    (void)chip::DeviceLayer::PlatformMgr().ScheduleWork(release, 0);
}

namespace {
// Connections the NimBLE host holds. CHIPoBLE's NumConnections() counts only the links it took
// over: an iPhone that connected 100 ms into a shutdown was not in it (Dormitor unit).
bool connected() {
  if (boot_mode == SERVICE_BLE_OFF)
    return false; // the host never started
  unsigned count = 0;
  ble_gap_conn_foreach_handle(
      [](uint16_t, void *arg) {
        ++*static_cast<unsigned *>(arg);
        return 0;
      },
      &count);
  return count != 0 || chip::DeviceLayer::Internal::BLEMgr().NumConnections() != 0;
}

int64_t quiet_since = -1; // ms, when advertising went off for a stop; -1: it did not
std::atomic<bool> commissioning, fail_safe_armed;
} // namespace

extern "C" void ble_policy_window(bool window_open, bool fabric) {
  bool fail_safe = chip::Server::GetInstance().GetFailSafeContext().IsFailSafeArmed();
  bool linked = !off.load() && connected();
  commissioning.store(fail_safe || linked);
  fail_safe_armed.store(fail_safe);
  if (off.load())
    return;
  int64_t now = esp_timer_get_time() / 1000;
  int32_t quiet = quiet_since < 0 ? -1 : (int32_t)(now - quiet_since);
  /* A commissioner's link left open after commissioning (Dormitor bench, fl3: an iPhone kept its
   * Bluetooth LE connection after CommissioningComplete, so the stop below never came). With a
   * fabric, no window and no fail-safe, nobody has business on it: it is closed, at most every
   * 5 s, and the stop rule then goes on unchanged. */
  static int64_t closed_at = -1;
  if (boot_mode == SERVICE_BLE_WINDOW && fabric && !window_open && !fail_safe && linked &&
      (closed_at < 0 || now - closed_at >= 5000)) {
    closed_at = now;
    unsigned count = 0;
    ble_gap_conn_foreach_handle(
        [](uint16_t handle, void *arg) {
          if (ble_gap_terminate(handle, 0x13 /* BLE_ERR_REM_USER_CONN_TERM */) == 0)
            ++*static_cast<unsigned *>(arg);
          return 0;
        },
        &count);
    ESP_LOGI("ble", "Commissioned: closing %u Bluetooth LE connection(s) left open", count);
  }
  switch (service_ble_stop(boot_mode, fabric, window_open, linked, fail_safe, quiet)) {
  case SERVICE_BLE_KEEP:
    if (quiet_since >= 0)
      ESP_LOGI("ble", "Bluetooth LE stop cancelled: a connection, a fail-safe or a window");
    quiet_since = -1;
    return;
  case SERVICE_BLE_QUIET:
    // Step one: no new peer can find the unit. The shutdown comes at a later look, at least
    // SERVICE_BLE_QUIET_MS on, and only if no connection and no fail-safe appeared meanwhile.
    (void)chip::DeviceLayer::ConnectivityMgr().SetBLEAdvertisingEnabled(false);
    quiet_since = now;
    ESP_LOGI("ble",
             "Commissioned: Bluetooth LE advertising off; shutdown in %u ms if nothing "
             "connects",
             (unsigned)SERVICE_BLE_QUIET_MS);
    return;
  case SERVICE_BLE_WAIT:
    return;
  case SERVICE_BLE_SHUTDOWN:
    break;
  }
  // Commissioned: no window, no connection, no fail-safe, advertising off for 5 s.
  ESP_LOGI("ble", "Commissioned: Bluetooth LE shut down; its memory goes to the heap");
  stop();
  release(0);
}

extern "C" bool ble_policy_off(void) { return off.load(); }

extern "C" bool ble_policy_commissioning(void) { return commissioning.load(); }
extern "C" bool ble_policy_fail_safe(void) { return fail_safe_armed.load(); }
