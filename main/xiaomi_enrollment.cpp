#include "xiaomi_enrollment.h"
#include <climits>
#include <limits>
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif
#ifdef CONFIG_XIAOMI_BLE
#include "ble_coordinator.h"
#endif

XiaomiEnrollment &xiaomi_enrollment() {
  static XiaomiEnrollment instance;
  return instance;
}
bool XiaomiEnrollment::Read(Snapshot &out) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (paused_) {
    wifi_broker::Wipe(&out, sizeof(out));
    return false;
  }
  out = snapshot_;
  return true;
}
bool XiaomiEnrollment::Current(uint64_t epoch) {
  std::lock_guard<std::mutex> lock(mutex_);
  return !paused_ && epoch != 0 && epoch == snapshot_.epoch;
}
bool XiaomiEnrollment::Pause() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (operations_)
    return false;
  paused_ = true;
  return true;
}
bool XiaomiEnrollment::Publish(const wifi_broker::Enrollment &data) {
  std::lock_guard<std::mutex> lock(mutex_);
  wifi_broker::State check;
  check.enrollment = data;
  // Consumers get the enrollment without the radio: judge it beside its own region's country.
  if (const auto *region = deployment_region::Find(data.cloud_region))
    check.radio_country = region->radio;
  bool valid = wifi_broker::Valid(check);
  wifi_broker::Wipe(&check, sizeof(check));
  if (!valid || !paused_ || operations_ || snapshot_.epoch == std::numeric_limits<uint64_t>::max())
    return false;
  snapshot_.data = data;
  ++snapshot_.epoch;
  paused_ = false;
#ifdef CONFIG_XIAOMI_BLE
  // What the vendor's advertisement offers, and the registration a phone logs in with, follow
  // the committed enrollment: a unit without one offers nothing (docs/XIAOMI_BLE.md).
  ble_coordinator_set_vendor_token(data.ble_registration_present ? data.ble_registration.data()
                                                                 : nullptr);
  ble_coordinator_set_vendor_offer(data.ble_registration_present ? BLE_VENDOR_PROVISIONED
                                                                 : BLE_VENDOR_UNPROVISIONED);
#endif
  return true;
}
bool XiaomiEnrollment::Acquire(uint64_t epoch) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (paused_ || epoch == 0 || epoch != snapshot_.epoch || operations_ == UINT_MAX)
    return false;
  ++operations_;
  return true;
}
void XiaomiEnrollment::Release() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (operations_)
    --operations_;
}
