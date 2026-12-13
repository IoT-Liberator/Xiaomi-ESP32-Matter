// Use the same fake Matter requestor as the 3H driver tests. The RVC takes a
// UART pause and never schedules a display callback, even while a transfer runs.
#include "main/matter_ota.cpp"
#include <cassert>
#include <cstdio>

namespace {
boot_health_other_t other;
}

extern "C" boot_health_other_t boot_health_other(char *) { return other; }
extern "C" bool miot_uart_begin_maintenance() { return mcu_link_begin_maintenance(); }
extern "C" bool miot_uart_quiesce_for_maintenance() { return quiescent; }
extern "C" void miot_uart_maintenance_blocked(bool value) { mcu_link_maintenance_blocked(value); }

int main() {
  using Delay = chip::System::Clock::Seconds32;
  assert(matter_ota_configure());
  for (auto reason : {BOOT_HEALTH_OTHER_TRIAL, BOOT_HEALTH_OTHER_UNKNOWN}) {
    other = reason;
    unsigned cancels = driver.requestor.cancels;
    driver.UpdateAvailable({}, Delay(1));
    chip::System::drain();
    assert(driver.requestor.cancels == cancels + 1 && !driver.requestor.downloads && !blocked);
  }

  // Explicit cancellation can precede Idle, follow Idle or be the only callback.
  other = BOOT_HEALTH_OTHER_PREVIOUS;
  for (int order : {0, 1, 2, 3}) {
    const unsigned before = releases, before_aborts = aborts;
    driver.UpdateAvailable({}, Delay(1));
    chip::System::drain();
    const unsigned downloads = driver.requestor.downloads;
    image_open = true;
    driver.processor.Abort();
    if (order == 1 || order == 3)
      driver.HandleIdleStateEnter(chip::IdleStateReason::kInvalidSession);
    if (order != 3)
      driver.UpdateCancelled();
    if (order == 2)
      driver.HandleIdleStateEnter(chip::IdleStateReason::kIdle);
    assert(blocked && abort_pending && image_open && releases == before);
    assert(chip::System::timers.size() == 1);
    // An offer while Abort is queued must not consume the cleanup timer.
    const unsigned cancelled = driver.requestor.cancels;
    driver.UpdateAvailable({}, Delay(1));
    assert(driver.requestor.cancels == cancelled + 1);
    assert(blocked && chip::System::timers.size() == 1);
    chip::System::drain_work();
    assert(blocked && !abort_pending && !image_open && aborts == before_aborts + 1);
    assert(releases == before);
    chip::System::drain();
    assert(!blocked && releases == before + 1 && chip::System::timers.empty());
    assert(driver.requestor.downloads == downloads && shown.empty());
  }
  puts(
      "PASS explicit BDX cancellation and Idle hold the lease across pending Abort and new offers");

  // Idle can also occur before the download timer fires and before Abort is queued.
  const unsigned pending_downloads = driver.requestor.downloads;
  driver.UpdateAvailable({}, Delay(1));
  assert(blocked);
  image_open = true;
  driver.HandleIdleStateEnter(chip::IdleStateReason::kInvalidSession);
  driver.processor.Abort();
  chip::System::drain_work();
  assert(blocked && !image_open);
  chip::System::drain();
  assert(!blocked && driver.requestor.downloads == pending_downloads);
  assert(shown.empty() && chip::System::timers.empty());

  for (auto allowed :
       {BOOT_HEALTH_OTHER_NONE, BOOT_HEALTH_OTHER_STOCK, BOOT_HEALTH_OTHER_PREVIOUS}) {
    other = allowed;
    blocked = true;
    unsigned downloads = driver.requestor.downloads;
    driver.UpdateAvailable({}, Delay(1));
    driver.UpdateCancelled();
    chip::System::drain();
    assert(blocked && driver.requestor.downloads == downloads);
    blocked = false;
    driver.UpdateAvailable({}, Delay(1));
    assert(blocked);
    chip::System::drain();
    assert(driver.requestor.downloads == downloads + 1 && chip::System::timers.empty());
    auto requested = driver.requestor.apply_requests;
    driver.UpdateDownloaded();
    assert(driver.requestor.apply_requests == requested); // EOF can precede esp_ota_end.
    driver.UpdateDownloaded();
    assert(driver.requestor.apply_requests == requested);
    matter_ota_image_checked(true);
    matter_ota_image_checked(true);
    driver.UpdateDownloaded();
    assert(driver.requestor.apply_requests == requested + 1);
    identity_valid = false;
    driver.UpdateConfirmed(Delay(1));
    const auto checks = identity_checks;
    chip::System::drain();
    assert(identity_checks == checks + 1 && !driver.processor.applies);
    driver.UpdateCancelled();
    chip::System::drain();
    assert(!blocked && chip::System::timers.empty());
  }

  // The SDK may also signal validation before the requestor observes EOF.
  unsigned requested = driver.requestor.apply_requests;
  driver.UpdateAvailable({}, Delay(1));
  chip::System::drain();
  matter_ota_image_checked(true);
  assert(driver.requestor.apply_requests == requested);
  driver.UpdateDownloaded();
  ++requested;
  assert(driver.requestor.apply_requests == requested);
  driver.UpdateCancelled();
  chip::System::drain();
  for (bool eof : {false, true}) {
    unsigned cancelled = driver.requestor.cancels;
    driver.UpdateAvailable({}, Delay(1));
    chip::System::drain();
    if (eof)
      driver.UpdateDownloaded();
    matter_ota_image_checked(false);
    driver.UpdateDownloaded();
    matter_ota_image_checked(true);
    assert(driver.requestor.cancels == cancelled + 1);
    assert(driver.requestor.apply_requests == requested);
    driver.UpdateCancelled();
    chip::System::drain();
  }
  driver.UpdateAvailable({}, Delay(1));
  chip::System::drain();
  driver.UpdateDownloaded();
  driver.UpdateCancelled();
  chip::System::drain();
  matter_ota_image_checked(true);
  assert(driver.requestor.apply_requests == requested);
  puts("PASS no ApplyUpdateRequest before both BDX EOF and signature validation in either order");
  puts("RVC Matter requestor: protected slots, lease, identity rejection, BDX cleanup and no panel "
       "passed (SDK test doubles)");
}
