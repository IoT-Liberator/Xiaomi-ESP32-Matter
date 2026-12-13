#pragma once
#include "wifi_broker.h"
#include <mutex>

// Shared, copied credentials. Tokens here authenticate existing transports; this
// is not a BLE authenticator or evidence of Xiaomi account binding.
class XiaomiEnrollment {
public:
  struct Snapshot {
    wifi_broker::Enrollment data;
    uint64_t epoch = 0;
  };
  bool Read(Snapshot &out);
  bool Current(uint64_t epoch);
  // Atomically pause only when operations have drained. Busy leaves admission unchanged.
  bool Pause();
  bool Publish(const wifi_broker::Enrollment &data);
  bool Acquire(uint64_t epoch);
  void Release();

private:
  std::mutex mutex_;
  Snapshot snapshot_;
  unsigned operations_ = 0;
  bool paused_ = true;
};
XiaomiEnrollment &xiaomi_enrollment();

class XiaomiEnrollmentLease {
public:
  explicit XiaomiEnrollmentLease(uint64_t epoch) : held_(xiaomi_enrollment().Acquire(epoch)) {}
  ~XiaomiEnrollmentLease() {
    if (held_)
      xiaomi_enrollment().Release();
  }
  explicit operator bool() const { return held_; }
  XiaomiEnrollmentLease(const XiaomiEnrollmentLease &) = delete;
  XiaomiEnrollmentLease &operator=(const XiaomiEnrollmentLease &) = delete;

private:
  bool held_;
};
