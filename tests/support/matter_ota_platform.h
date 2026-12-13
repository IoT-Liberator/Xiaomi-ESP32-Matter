#pragma once
#include <cstdint>
#include <cassert>
#include <functional>
#include <vector>
#define CHIP_NO_ERROR 0
#define ESP_OK 0
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
struct esp_partition_t { unsigned address; };
inline esp_partition_t partition{1};
inline bool blocked = false, time_valid = true, quiescent = true, identity_valid = true,
            boot_selected = false;
inline unsigned identity_checks = 0, restarts = 0;
inline unsigned releases = 0;
inline bool abort_pending = false, image_open = false;
inline unsigned aborts = 0;
inline bool time_sync_wait_valid(unsigned) { return time_valid; }
// The steps the MCU is shown (docs/UPDATE_PROGRESS.md).
inline std::vector<int> shown;
inline bool mcu_link_progress(int step) { shown.push_back(step); return true; }
struct Percent {
  bool null = true;
  unsigned value = 0;
  bool IsNull() const { return null; }
  unsigned ValueOr(unsigned) const { return value; }
};
inline bool mcu_link_begin_maintenance() {
  if (blocked) return false;
  return blocked = true;
}
inline void mcu_link_maintenance_blocked(bool value) {
  assert(!abort_pending && !image_open);
  blocked = value; ++releases;
}
inline bool mcu_link_quiesce_for_maintenance() { return quiescent; }
inline const esp_partition_t *esp_ota_get_running_partition() { return &partition; }
inline const esp_partition_t *esp_ota_get_boot_partition() {
  static esp_partition_t candidate{2};
  return boot_selected ? &candidate : &partition;
}
inline const esp_partition_t *esp_ota_get_next_update_partition(void *) { return &partition; }
inline bool ota_identity_prepare(const esp_partition_t *, uint32_t target, uint32_t current) {
  ++identity_checks;
  return identity_valid && target == 7001 && current == 7000;
}
inline void esp_restart() { ++restarts; }
namespace chip {
enum class IdleStateReason { kUnknown, kIdle, kInvalidSession };
struct UpdateDescription {};
namespace System {
namespace Clock { struct Seconds32 { explicit Seconds32(unsigned) {} }; }
class Layer {};
using Callback = void (*)(Layer *, void *);
struct Timer { Callback cb; void *context; };
inline std::vector<Timer> timers;
inline std::vector<std::function<void()>> work;
struct TestLayer {
  int StartTimer(Clock::Seconds32, Callback cb, void *context) {
    timers.push_back({cb, context}); return 0;
  }
  void CancelTimer(Callback cb, void *context) {
    for (auto i = timers.begin(); i != timers.end();)
      if (i->cb == cb && i->context == context) i = timers.erase(i); else ++i;
  }
};
inline void drain_work() {
  auto pending = work; work.clear();
  for (auto &operation : pending) operation();
}
inline void drain() {
  drain_work();
  auto pending = timers; timers.clear();
  for (auto t : pending) t.cb(nullptr, t.context);
}
}
namespace DeviceLayer {
inline System::TestLayer &SystemLayer() { static System::TestLayer layer; return layer; }
struct Requestor {
  unsigned cancels = 0, downloads = 0, apply_requests = 0;
  void DownloadUpdate() { ++downloads; }
  void CancelImageUpdate() { ++cancels; }
  uint32_t GetTargetVersion() { return 7001; }
};
struct Processor {
  unsigned applies = 0;
  Percent percent;
  Percent GetPercentComplete() { return percent; }
  int Apply() {
    assert(!shown.empty() && shown.back() == 50); // 50 reaches the MCU before the restart
    ++applies;
    return 0;
  }
  void Abort() {
    abort_pending = true;
    System::work.push_back([] {
      assert(blocked && image_open);
      image_open = false;
      abort_pending = false;
      ++aborts;
    });
  }
};
class ExtendedOTARequestorDriver {
public:
  Requestor requestor;
  Processor processor;
  Requestor *mRequestor = &requestor;
  Processor *mImageProcessor = &processor;
  virtual ~ExtendedOTARequestorDriver() = default;
  virtual void HandleIdleStateEnter(IdleStateReason) {}
  virtual void UpdateAvailable(const UpdateDescription &, System::Clock::Seconds32) {}
  virtual void UpdateDownloaded() { ++requestor.apply_requests; }
  virtual void UpdateConfirmed(System::Clock::Seconds32) {}
  virtual void UpdateCancelled() {}
  void SetPeriodicQueryTimeout(unsigned) {}
  void SetWatchdogTimeout(unsigned) {}
  void ScheduleDelayedAction(System::Clock::Seconds32 delay, System::Callback cb, void *ctx) {
    SystemLayer().StartTimer(delay, cb, ctx);
  }
  void CancelDelayedAction(System::Callback cb, void *ctx) { SystemLayer().CancelTimer(cb, ctx); }
};
struct Config { int GetSoftwareVersion(uint32_t &n) { n=7000; return 0; } };
inline Config &ConfigurationMgr() { static Config config; return config; }
}
}
struct esp_matter_ota_requestor_impl_t { chip::DeviceLayer::ExtendedOTARequestorDriver *driver; };
struct esp_matter_ota_config_t {
  unsigned periodic_query_timeout, watchdog_timeout;
  esp_matter_ota_requestor_impl_t *impl;
};
inline int esp_matter_ota_requestor_set_config(esp_matter_ota_config_t) { return 0; }
