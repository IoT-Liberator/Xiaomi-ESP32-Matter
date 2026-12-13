#include "main/matter_ota.cpp"
#include <cassert>
int main() {
  using Delay = chip::System::Clock::Seconds32;
  for (auto reason : {chip::IdleStateReason::kUnknown, chip::IdleStateReason::kIdle,
                      chip::IdleStateReason::kInvalidSession}) {
    for (bool abort_first : {true, false}) {
      driver.UpdateAvailable({}, Delay(1));
      assert(blocked);
      image_open = true;
      // Model both pinned BDX paths: timeout queues Abort before Idle;
      // CleanupOnError queues Abort after Idle. Abort work runs before the 1s timer.
      if (abort_first) driver.processor.Abort();
      driver.HandleIdleStateEnter(reason); // BDX has no UpdateCancelled callback here.
      if (!abort_first) driver.processor.Abort();
      assert(chip::System::timers.size() == 1); // Only deferred cleanup remains.
      assert(blocked); // Abort must finish before UART/lifecycle ownership is released.
      assert(abort_pending && image_open);
      auto previous_aborts = aborts;
      chip::System::drain_work();
      assert(aborts == previous_aborts + 1 && !abort_pending && !image_open && blocked);
      chip::System::drain();
      assert(!blocked);
      auto previous = releases;
      driver.HandleIdleStateEnter(reason);
      chip::System::drain();
      assert(releases == previous);
    }
  }
  driver.UpdateAvailable({}, Delay(1));
  assert(blocked);
  driver.UpdateCancelled();
  assert(!blocked && chip::System::timers.empty());
  // Failed admission never releases another maintenance owner's lease.
  blocked = true;
  driver.UpdateAvailable({}, Delay(1));
  driver.UpdateCancelled();
  assert(blocked);
  blocked = false;
  // No valid clock (owner's decision of 2026-12-09): the update goes through the same checks.
  time_valid = false;
  unsigned cancels = driver.requestor.cancels;
  unsigned downloads = driver.requestor.downloads;
  driver.UpdateAvailable({}, Delay(1));
  assert(blocked);
  chip::System::drain();
  assert(driver.requestor.downloads == downloads + 1 && driver.requestor.cancels == cancels);
  driver.UpdateDownloaded();
  assert(driver.requestor.cancels == cancels);
  // Identity rejection prevents the SDK processor from selecting a boot partition, with or
  // without the clock.
  identity_valid = false;
  driver.UpdateConfirmed(Delay(1));
  cancels = driver.requestor.cancels;
  chip::System::drain();
  assert(identity_checks == 1 && driver.processor.applies == 0);
  assert(driver.requestor.cancels == cancels + 1);
  driver.UpdateCancelled();
  assert(!blocked && chip::System::timers.empty());
  identity_valid = true;
  driver.UpdateAvailable({}, Delay(1));
  chip::System::drain();
  driver.UpdateConfirmed(Delay(1));
  chip::System::drain();
  assert(identity_checks == 2 && driver.processor.applies == 1 && blocked);
  cancels = driver.requestor.cancels;
  chip::System::drain(); // Apply watchdog cancels an unselected candidate.
  assert(driver.requestor.cancels == cancels + 1);
  driver.UpdateCancelled();
  // A selected candidate keeps the pause until the intended restart.
  driver.UpdateAvailable({}, Delay(1)); chip::System::drain();
  driver.UpdateConfirmed(Delay(1)); chip::System::drain();
  boot_selected = true; chip::System::drain();
  assert(restarts == 1 && blocked);
  boot_selected = false; driver.UpdateCancelled();
  // Busy UART retries are bounded and never enter image apply/identity selection.
  quiescent = false;
  driver.UpdateAvailable({}, Delay(1)); chip::System::drain();
  driver.UpdateConfirmed(Delay(1));
  unsigned checks = identity_checks;
  cancels = driver.requestor.cancels;
  for (unsigned attempt = 0; attempt < 16; ++attempt) chip::System::drain();
  assert(identity_checks == checks && driver.requestor.cancels == cancels + 1);
  driver.ApplyFailed();
  assert(driver.requestor.cancels == cancels + 2);
  driver.UpdateCancelled(); quiescent = true;
  cancels = driver.requestor.cancels;
  driver.ApplyFailed(); assert(driver.requestor.cancels == cancels);
  // The MCU's steps (docs/UPDATE_PROGRESS.md): 0..49 from what the processor wrote, once a
  // second while it writes; 50 only at apply, after the identity check; nothing after a cancel.
  shown.clear();
  driver.UpdateAvailable({}, Delay(1));
  chip::System::drain(); // the download starts
  assert(shown.empty());
  chip::System::drain(); // nothing written yet: no percentage
  assert(shown.empty());
  for (unsigned percent : {0u, 1u, 50u, 99u, 100u}) {
    driver.processor.percent = {false, percent};
    chip::System::drain();
  }
  assert((shown == std::vector<int>{0, 0, 24, 48, 49}));
  driver.UpdateDownloaded();
  unsigned applies = driver.processor.applies;
  driver.UpdateConfirmed(Delay(1));
  chip::System::drain();
  assert(shown.back() == 50 && driver.processor.applies == applies + 1);
  driver.UpdateCancelled();
  shown.clear();
  chip::System::drain();
  assert(shown.empty() && chip::System::timers.empty());
  assert(matter_ota_configure());
}
