// MJSTG1 host model. SoftAP, station association and DHCP are synthetic events.
// The transaction core, journal codec and fake storage are shared with the 3H
// tests. No radio, AP server, provisioning protocol or Xiaomi account is involved.
#include "wifi_broker.h"
#include "wifi_broker_fake_storage.h"

#include <cassert>
#include <cstdio>

namespace {
using namespace wifi_broker;

// The core distinguishes an empty profile from one with a non-empty SSID.
// Use a single opaque byte per simulated network. No input from the host.
State Profile(uint8_t id) {
  State profile;
  profile.wifi.ssid_size = 1;
  profile.wifi.ssid[0] = id;
  return profile;
}

constexpr Owner setup = Owner::Xiaomi;
enum class Link { SoftAP, Station, Associated, Addressed };

// Radio transitions and visibility to a peer are test assumptions. Publication
// and recovery decisions belong to Broker, including across object lifetimes.
struct Board {
  Broker broker;
  State radio;
  Link link = Link::SoftAP;
  uint64_t generation = 0;

  explicit Board(Storage &storage, const State &bootstrap = {}) : broker(storage) {
    assert(broker.Open(bootstrap) == Result::Ok);
    Recover();
  }

  void Recover() {
    assert(!broker.CommittedState());
    assert(broker.RecoveryTarget());
    radio = *broker.RecoveryTarget();
    link = radio.wifi.ssid_size ? Link::Station : Link::SoftAP;
    assert(broker.FinishRecovery(broker.Generation(), radio) == Result::Ok);
    assert(broker.CommittedState() && Equal(*broker.CommittedState(), radio));
  }

  void Select(const State &candidate) {
    assert(link == Link::SoftAP);
    assert(broker.Prepare(setup, candidate, true, generation) == Result::Ok);
    assert(broker.DurablePhase() == Phase::Prepared);
    assert(!broker.CommittedState());
    radio = candidate;
    link = Link::Station;
    assert(broker.Applied(setup, generation, radio) == Result::Ok);
  }

  void Associate() {
    assert(link == Link::Station);
    assert(broker.Associated(setup, generation) == Result::Ok);
    link = Link::Associated;
  }

  void GetAddress() {
    assert(link == Link::Associated);
    assert(broker.IpReady(setup, generation) == Result::Ok);
    link = Link::Addressed;
    assert(broker.ReadyToCommit());
  }

  void Cancel() {
    assert(broker.BeginRollback(setup, generation) == Result::Ok);
    Recover();
    assert(link == Link::SoftAP);
  }

  bool VisibleOn(const State &network) const {
    const State *published = broker.CommittedState();
    return link == Link::Addressed && published && Equal(*published, network);
  }
};

void FailureAndCancellation() {
  FakeStorage storage;
  Board board(storage);
  assert(board.link == Link::SoftAP);
  board.Select(Profile(1));
  assert(board.broker.IpReady(setup, board.generation) == Result::NotReady);
  board.Associate();
  // DHCP failed: association alone cannot publish the profile.
  assert(!board.broker.ReadyToCommit());
  assert(board.broker.DecideCommit(setup, board.generation) == Result::NotReady);
  board.Cancel();
  const auto previous = board.generation;
  board.Select(Profile(2));
  assert(board.broker.IpReady(setup, previous) == Result::Stale);
  board.Cancel(); // User abandons setup before association.
  assert(board.broker.IpReady(setup, board.generation) == Result::NotReady);
  puts("PASS factory SoftAP -> STA, DHCP failure, late events, cancellation -> SoftAP");
}

void CompetingOwners() {
  FakeStorage storage;
  Board board(storage);
  auto &b = board.broker;
  uint64_t competing = 0;
  assert(b.Prepare(setup, Profile(1), false, competing) == Result::Busy); // Matter fail-safe
  assert(b.Prepare(Owner::Matter, Profile(2), true, competing) == Result::Ok);
  assert(b.Prepare(setup, Profile(1), true, board.generation) == Result::Busy);
  assert(b.CurrentOwner() == Owner::Matter);
  assert(b.BeginRollback(Owner::Matter, competing) == Result::Ok);
  board.Recover();
  board.Select(Profile(1));
  assert(b.Prepare(Owner::Matter, Profile(2), true, competing) == Result::Busy);
  assert(b.CurrentOwner() == setup);
  assert(b.Associated(Owner::Matter, board.generation) == Result::Stale);
  board.Cancel();
  puts("PASS Matter fail-safe and mutual exclusion in both directions");
}

void InterruptedSetup() {
  FakeStorage storage;
  {
    Board board(storage);
    board.Select(Profile(1));
    board.Associate();
    board.GetAddress();
    assert(!board.VisibleOn(Profile(1)));
    assert(board.broker.LinkLost(setup, board.generation) == Result::Ok);
    assert(!board.broker.ReadyToCommit());
    assert(board.broker.DecideCommit(setup, board.generation) == Result::NotReady);
    // Cut power with a Prepared journal, after address loss.
  }
  {
    Board board(storage);
    assert(board.link == Link::SoftAP);
    board.Select(Profile(2));
    board.Associate();
    board.GetAddress();
    assert(board.broker.DecideCommit(setup, board.generation) == Result::Ok);
    assert(board.broker.DurablePhase() == Phase::Committed);
    assert(!board.VisibleOn(Profile(2)));
    // Cut power after the durable decision, before FinishCommit.
  }
  Board restarted(storage);
  assert(restarted.link == Link::Station);
  assert(Equal(restarted.radio, Profile(2)));
  assert(!restarted.VisibleOn(Profile(2))); // Reconnect still needs a fresh address.
  puts("PASS link loss and reboot on both sides of the commit decision");
}

void SameNetworkAndReset() {
  FakeStorage storage;
  const State selected = Profile(1);
  {
    Board board(storage);
    board.Select(selected);
    board.Associate();
    board.GetAddress();
    assert(!board.VisibleOn(selected));
    assert(board.broker.DecideCommit(setup, board.generation) == Result::Ok);
    assert(board.broker.FinishCommit(setup, board.generation, Profile(2)) == Result::Invalid);
    assert(!board.VisibleOn(selected));
    assert(board.broker.FinishCommit(setup, board.generation, board.radio) == Result::Ok);
    assert(board.VisibleOn(selected) && !board.VisibleOn(Profile(2)));
  }
  {
    Board restarted(storage);
    assert(restarted.link == Link::Station && Equal(restarted.radio, selected));
    assert(!restarted.VisibleOn(selected));
    restarted.link = Link::Addressed; // Simulated IP on the saved station.
    assert(restarted.VisibleOn(selected));
  }

  // Model only the network portion of a local factory reset at rest. Retain
  // a valid empty journal so even an obsolete bootstrap cannot bring Wi-Fi back.
  Blob bytes;
  Record record;
  assert(storage.Read(bytes) == Result::Ok && Decode(bytes, record));
  assert(record.phase == Phase::Steady && record.owner == Owner::None);
  record.candidate.wifi = Wifi{};
  record.previous = record.candidate;
  assert(Encode(record, bytes) && storage.Write(bytes) == Result::Ok);
  Board reset(storage, selected);
  assert(reset.link == Link::SoftAP && !reset.VisibleOn(selected));
  assert(Equal(*reset.broker.CommittedState(), State{}));
  puts("PASS verified IP commit, same-network visibility, reboot and local network reset");
}
} // namespace

int main() {
  FailureAndCancellation();
  CompetingOwners();
  InterruptedSetup();
  SameNetworkAndReset();
  puts("MJSTG1: 4 synthetic SoftAP groups passed (shared broker, fake storage, no network I/O)");
}
