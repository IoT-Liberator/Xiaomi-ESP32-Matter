#include "xiaomi_enrollment.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <thread>

int main() {
  XiaomiEnrollment hub;
  XiaomiEnrollment::Snapshot snapshot;
  assert(!hub.Read(snapshot) && !hub.Current(0) && !hub.Acquire(0));
  wifi_broker::Enrollment e;
  e.lan_token_present = true;
  e.lan_token.fill(0x42);
  e.account_uid = 41;
  e.cloud_enabled = true;
  assert(hub.Publish(e));
  assert(hub.Read(snapshot) && snapshot.data.account_uid == 41);
  const uint64_t old = snapshot.epoch;
  assert(hub.Acquire(old));
  assert(!hub.Pause() && hub.Current(old)); // Failed acquisition is non-mutating.
  assert(!hub.Publish(e));
  hub.Release();
  hub.Release(); // Safe release underflow handling.
  assert(hub.Pause() && !hub.Read(snapshot) && !hub.Current(old));
  assert(!hub.Acquire(old));
  e.account_uid = 42;
  assert(hub.Publish(e) && !hub.Acquire(old));
  assert(hub.Read(snapshot) && snapshot.data.account_uid == 42 && snapshot.epoch > old);
  assert(hub.Pause());
  e.cloud_region[0] = 'x';
  assert(!hub.Publish(e));
  e.cloud_region[0] = 'd';
  assert(hub.Publish(e));
  // A change of region is a new publication like any other: consumers holding the old epoch
  // lose it and read the new region with the new one.
  assert(hub.Read(snapshot));
  const uint64_t german = snapshot.epoch;
  assert(hub.Pause());
  e.cloud_region = {{'u', 's'}};
  assert(hub.Publish(e) && !hub.Current(german) && !hub.Acquire(german));
  assert(hub.Read(snapshot) && snapshot.epoch > german &&
         (snapshot.data.cloud_region == deployment_region::Code{{'u', 's'}}));
  assert(hub.Pause());
  e.cloud_region = {{'c', 'n'}};
  assert(!hub.Publish(e));
  e.cloud_region = {{'d', 'e'}};
  assert(hub.Publish(e));

  // Race copied epochs against publication. A held operation prevents replacement,
  // and a stale copy must never acquire the new identity's lease.
  std::atomic<bool> done{false};
  std::atomic<unsigned> reads{0};
  std::thread reader([&] {
    while (!done.load()) {
      XiaomiEnrollment::Snapshot s;
      if (hub.Read(s) && hub.Acquire(s.epoch)) {
        assert(hub.Current(s.epoch));
        XiaomiEnrollment::Snapshot again;
        assert(hub.Read(again));
        assert(again.epoch == s.epoch && again.data.account_uid == s.data.account_uid);
        hub.Release();
        ++reads;
      }
    }
  });
  for (unsigned i = 0; i < 10000; ++i) {
    if (hub.Pause()) {
      e.account_uid = 100 + i;
      assert(hub.Publish(e));
    }
    std::this_thread::yield();
  }
  done = true;
  reader.join();
  assert(reads.load());

  auto &global = xiaomi_enrollment();
  assert(global.Pause());
  assert(global.Publish(e));
  assert(global.Read(snapshot));
  {
    XiaomiEnrollmentLease lease(snapshot.epoch);
    assert(lease);
    assert(!global.Pause());
  }
  assert(global.Pause());
  {
    XiaomiEnrollmentLease stale(snapshot.epoch);
    assert(!stale);
  }
  puts("xiaomi_enrollment: publication, busy, stale epoch and concurrent lease tests pass");
}
