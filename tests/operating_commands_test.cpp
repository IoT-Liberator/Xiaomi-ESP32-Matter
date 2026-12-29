// Feed independent Matter TLV vectors through the pinned CHIP reader and production decoder.
#include "operating_commands.h"
#include "operating_values.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
using chip::Protocols::InteractionModel::Status;
constexpr auto invalid = Status::InvalidCommand, range = Status::ConstraintError;
constexpr uint8_t begin = 0x15, end = 0x18, u = 0x24, u16 = 0x25, s = 0x20, off = 0x28, on = 0x29,
                  null = 0x34, body = 0x35;
autocurve_state_t state;
uint64_t time_mark = 100;
unsigned count;

bool check(unsigned command, const uint8_t *bytes, size_t size, Status expected) {
  // Compare the persistent representation, independent of host struct padding.
  autocurve_record_t before{1, state};
  uint8_t prior[AUTOCURVE_RECORD_BYTES], after[AUTOCURVE_RECORD_BYTES];
  assert(autocurve_encode(&before, prior, sizeof prior));
  chip::TLV::TLVReader reader;
  reader.Init(bytes, size);
  assert(reader.Next() == CHIP_NO_ERROR);
  bool changed = true;
  auto result = operating_profiles::apply(command, reader, state, ++time_mark, changed);
  assert(result == expected);
  autocurve_record_t next{1, state};
  assert(autocurve_encode(&next, after, sizeof after));
  assert(changed == (memcmp(prior, after, sizeof after) != 0));
  if (expected != Status::Success)
    assert(!changed);
  else
    assert(reader.Next() == CHIP_END_OF_TLV);
  ++count;
  return changed;
}

bool run(unsigned command, std::initializer_list<uint8_t> bytes,
         Status expected = Status::Success) {
  return check(command, bytes.begin(), bytes.size(), expected);
}

void profiles() {
  autocurve_defaults(&state);
  assert(!run(0, {begin, u, 0, 0, u, 1, 0, end}));
  assert(run(0, {begin, u, 0, 2, u, 1, 16, end}));
  assert(state.night == 0 && !state.f_night && !state.set[1].rev);
  assert(autocurve_revise(&state, true));
  assert(run(0, {begin, u, 1, 3, u, 0, 1, end})); // Inactive Away assignment.
  assert(state.away == 3 && !state.f_away && state.set[0].rev == 1 && state.set[1].rev == 1);
  assert(run(0, {begin, u, 0, 2, u, 1, 18, end}));
  assert(state.night == 2 && state.set[1].rev == 2 && state.set[0].rev == 1);
  for (uint8_t scenario : {0, 1, 2, 3}) {
    for (unsigned id = 0; id <= 255; ++id) {
      bool allowed = scenario < 2 ? id <= 3 : scenario == 2 && id >= 16 && id <= 18;
      run(0, {begin, u, 0, scenario, u, 1, uint8_t(id), end}, allowed ? Status::Success : range);
    }
  }
  run(0, {begin, u16, 0, 0, 1, u, 1, 1, end}, range);
  run(0, {begin, u, 0, 0, u16, 1, 1, 1, end}, range);
}

void context() {
  autocurve_defaults(&state);
  assert(autocurve_revise(&state, true));
  state.set[0].rev = 65535;
  assert(run(1, {begin, on, 1, on, 0, end}));
  uint64_t both = time_mark;
  assert(state.f_night && state.f_away && state.t_away == both && state.t_night == both);
  assert(state.set[0].rev == 1 && state.set[1].rev == 2);
  assert(state.set[0].profile == state.away);
  assert(!run(1, {begin, on, 0, on, 1, end}));
  assert(run(1, {begin, off, 0, end}));
  assert(!state.f_away && state.f_night && state.t_away == time_mark && state.t_night == both);
  assert(run(1, {begin, off, 1, end}));
  assert(!state.f_away && !state.f_night);
  run(1, {begin, on, 0, off, 0, end}, invalid);
  run(1, {begin, on, 0, u, 1, 1, end}, invalid);
  run(1, {begin, on, 0, null, 1, end}, invalid);
  run(1, {begin, on, 0, on, 2, end}, invalid);
  run(1, {begin, on, 0}, invalid);
}

void tuning() {
  autocurve_defaults(&state);
  assert(autocurve_revise(&state, true));
  assert(run(2, {begin, u16, 0, 115, 0, s, 1, 10, end}));
  assert(state.set[0].rev == 1 && state.set[1].rev == 1); // No Custom assignment.
  assert(run(0, {begin, u, 0, 0, u, 1, 3, end}));
  assert(state.set[0].params.gamma_x100 == 115 && state.set[0].params.offset == 10);
  assert(run(2, {begin, u, 0, 60, s, 1, 0xEC, end})); // -20
  assert(state.set[0].rev == 3 && state.set[1].rev == 1);
  assert(state.set[0].params.gamma_x100 == 60 && state.set[0].params.offset == -20);
  assert(!run(2, {begin, u, 0, 60, s, 1, 0xEC, end}));
  assert(run(2, {begin, s, 1, 40, u, 0, 200, end}));
  assert(state.gamma_index == 9 && state.offset_index == 12);
  for (uint8_t gamma : {60, 70, 80, 90, 100, 115, 130, 150, 175, 200}) {
    for (int offset = -21; offset <= 41; ++offset) {
      run(2, {begin, u, 0, gamma, s, 1, uint8_t(offset), end},
          offset % 5 ? range : Status::Success);
      if (offset % 5 == 0)
        assert(state.set[0].params.gamma_x100 == gamma && state.set[0].params.offset == offset);
    }
  }
  run(2, {begin, u, 0, 160, s, 1, 0, end}, range); // Valid for Silent only.
  run(2, {begin, u, 0, 60, 0x21, 1, 0, 1, end}, range);
  run(2, {begin, u, 0, 60, u, 1, 10, end}, invalid);
  run(2, {begin, s, 0, 60, s, 1, 0, end}, invalid);
}

void rules() {
  autocurve_defaults(&state);
  // Sunday 23:59, set Away and clear Night. Use a structure inside tag 1.
  assert(run(
      3, {begin, u, 0, 3, body, 1, on, 0, u, 1, 64, u16, 2, 0x9F, 5, u, 3, 1, u, 4, 2, end, end}));
  uint8_t actions[2];
  autocurve_rules_at(state.ctx, 6, 1439, actions);
  assert(actions[0] == 1 && actions[1] == 2);
  assert(!state.f_away && !state.f_night);
  // Disabled, but a first-class stored rule with both actions intact.
  assert(run(3, {begin, u, 0, 0, body, 1, off, 0, u, 1, 127, u, 2, 0, u, 3, 2, u, 4, 1, end, end}));
  assert(state.ctx[0] == 0x7F048000u);
  autocurve_record_t stored{1, state}, loaded{};
  uint8_t raw[AUTOCURVE_RECORD_BYTES];
  assert(autocurve_encode(&stored, raw, sizeof raw) && autocurve_decode(raw, sizeof raw, &loaded));
  operating_profiles::Value disabled{operating_profiles::ContextRules, 0, loaded.state, {}};
  uint8_t bytes[64];
  chip::TLV::TLVWriter writer;
  writer.Init(bytes, sizeof bytes);
  assert(disabled.Encode(writer, chip::TLV::AnonymousTag()) == CHIP_NO_ERROR);
  assert(writer.Finalize() == CHIP_NO_ERROR);
  const uint8_t expected[] = {begin, u, 0, 0, body, 1, off, 0, u, 1,   127,
                              u,     2, 0, u, 3,    2, u,   4, 1, end, end};
  assert(writer.GetLengthWritten() == sizeof expected && !memcmp(bytes, expected, sizeof expected));
  autocurve_rules_at(state.ctx, 0, 0, actions);
  assert(!actions[0] && !actions[1]);
  assert(run(3, {begin, null, 1, u, 0, 3, end}));
  assert(!state.ctx[3] && !run(3, {begin, u, 0, 3, null, 1, end}));
  run(3, {begin, u, 0, 4, null, 1, end}, range);
  run(3, {begin, u, 0, 0, u, 1, 0, end}, invalid);
  run(3, {begin, u, 0, 0, body, 1, end, end}, invalid);
  run(3, {begin, u, 0, 0, body, 1, on, 0, u, 1, 1, u, 2, 0, u, 3, 2, end, end}, invalid);
  run(3, {begin, u, 0, 0, body, 1, on, 0, u, 1, 1, u, 2, 0, u, 3, 2, u, 3, 2, end, end}, invalid);
  run(3, {begin, u, 0, 0, body, 1, on, 0, u, 1, 1, u, 2, 0, u, 3, 2, u, 4, 0, end}, invalid);
  run(3, {begin, u, 0, 0, body, 1, on, 0, u, 1, 1, u16, 2, 0xA0, 5, u, 3, 0, u, 4, 1, end, end},
      range);
  for (uint8_t days : {0, 128, 255})
    run(3, {begin, u, 0, 0, body, 1, off, 0, u, 1, days, u, 2, 0, u, 3, 1, u, 4, 1, end, end},
        range);
  for (uint8_t away : {0, 1, 2, 3, 255})
    for (uint8_t night : {0, 1, 2, 3, 255}) {
      bool ok = (away || night) && away <= 2 && night <= 2;
      run(3, {begin, u, 0, 1, body, 1, off, 0, u, 1, 1, u, 2, 0, u, 3, away, u, 4, night, end, end},
          ok ? Status::Success : range);
    }
}

void startup() {
  autocurve_defaults(&state);
  assert(!run(4, {begin, u, 0, 3, u, 1, 3, end}));
  assert(run(4, {begin, u, 0, 1, u, 1, 2, end}));
  assert(!state.f_away && !state.f_night);
  assert(autocurve_startup(&state) == 3);
  assert(run(4, {begin, u, 0, 0, u, 1, 3, end}));
  assert(state.sou_away == 0 && state.sou_night == AUTOCURVE_POLICY_NULL);
  run(4, {begin, u, 0, 3, u, 1, 4, end}, range);
  run(4, {begin, u, 0, 255, u, 1, 1, end}, range);
}

void read_profiles() {
  using namespace operating_profiles;
  autocurve_state_t example;
  autocurve_defaults(&example);
  auto expect = [&](uint8_t attr, uint8_t scenario, uint8_t id) {
    // The MCU's latest confirmation stays on Home while the selected context changes.
    Value value{attr, 0, example, {AUTOCURVE_SCENARIO_HOME, AUTOCURVE_DAY_STANDARD}};
    uint8_t bytes[32];
    chip::TLV::TLVWriter writer;
    writer.Init(bytes, sizeof bytes);
    assert(value.Encode(writer, chip::TLV::AnonymousTag()) == CHIP_NO_ERROR);
    assert(writer.Finalize() == CHIP_NO_ERROR);
    const uint8_t expected[] = {begin, u, 0, scenario, u, 1, id, end};
    assert(writer.GetLengthWritten() == sizeof expected &&
           !memcmp(bytes, expected, sizeof expected));
  };
  expect(SelectedProfile, 0, 0); // Home, Standard
  example.f_night = true;
  expect(SelectedProfile, 2, 17); // Sleep, Quiet
  example.f_away = true;
  expect(SelectedProfile, 1, 2); // Away takes precedence over Night
  expect(ActiveProfile, 0, 0);
  example.f_night = false;
  expect(SelectedProfile, 1, 2);
}

void roundtrip() {
  autocurve_state_t example;
  autocurve_defaults(&example);
  example.home = 3;
  example.away = 1;
  example.night = 2;
  example.f_night = example.f_away = true;
  example.gamma_index = 5;
  example.offset_index = 2;
  example.sou_night = 2;
  example.ctx[0] = 0x7F048000;
  example.ctx[3] = 0xC003059F;
  autocurve_defaults(&state);
  auto restore = [&](uint8_t attr, uint8_t index, unsigned command,
                     autocurve_assignment_t applied = {}) {
    uint8_t bytes[128];
    chip::TLV::TLVWriter writer;
    writer.Init(bytes, sizeof bytes);
    operating_profiles::Value value{attr, index, example, applied};
    assert(value.Encode(writer, chip::TLV::AnonymousTag()) == CHIP_NO_ERROR);
    assert(writer.Finalize() == CHIP_NO_ERROR);
    check(command, bytes, writer.GetLengthWritten(), Status::Success);
  };
  for (unsigned i = 0; i < 3; i++)
    restore(1, i, 0);
  assert(state.home == example.home && state.away == example.away && state.night == example.night);
  restore(2, 0, 1);
  assert(state.f_away && state.f_night);
  restore(16, 0, 2);
  assert(state.gamma_index == 5 && state.offset_index == 2);
  restore(32, 0, 3);
  restore(32, 3, 3);
  assert(!memcmp(state.ctx, example.ctx, sizeof state.ctx));
  restore(33, 0, 4);
  assert(state.sou_night == 2 && state.sou_away == AUTOCURVE_POLICY_NULL);
  // Same shape as SetProfile. Confirmed Sleep can differ from desired Away.
  autocurve_defaults(&state);
  restore(3, 0, 0);
  assert(state.away == 1 && state.night == 1 && state.home == 0);
  restore(4, 0, 0, {AUTOCURVE_SCENARIO_SLEEP, AUTOCURVE_NIGHT_CLASSIC});
  assert(state.night == 0 && state.home == 0 && state.away == 1);
}
// Portable examples for mobile controller implementations. The outer TLV is anonymous.
void setup_vectors() {
  autocurve_defaults(&state);
  auto *file = fopen("tests/fixtures/operating_profiles_commands.tsv", "r");
  assert(file);
  char line[256];
  assert(fgets(line, sizeof(line), file));
  unsigned tested = 0;
  while (fgets(line, sizeof(line), file)) {
    char name[32], hex[128];
    unsigned command;
    assert(sscanf(line, "%u %31s %127s", &command, name, hex) == 3);
    Status result = Status::Success;
    if (!strcmp(name, "InvalidCommand"))
      result = invalid;
    else if (!strcmp(name, "ConstraintError"))
      result = range;
    else
      assert(!strcmp(name, "Success"));
    uint8_t bytes[64];
    size_t size = strlen(hex);
    assert(size % 2 == 0);
    for (size_t i = 0; i < size; i += 2)
      assert(sscanf(hex + i, "%2hhx", &bytes[i / 2]) == 1);
    check(command, bytes, size / 2, result);
    ++tested;
  }
  fclose(file);
  assert(state.home == 3 && state.away == 2 && state.night == 1);
  assert(!state.f_away && state.f_night && state.ctx[2] == 0);
  assert(state.gamma_index == 5 && state.offset_index == 6);
  assert(state.sou_away == 0 && state.sou_night == AUTOCURVE_POLICY_NULL);
  printf("Mobile setup: %u TLV vectors passed\n", tested);
}
} // namespace

int main() {
  profiles();
  context();
  tuning();
  rules();
  startup();
  read_profiles();
  roundtrip();
  setup_vectors();
  for (unsigned command = 0; command <= 4; ++command) {
    run(command, {begin, end}, invalid);
    run(command, {0x16, end}, invalid);
    run(command, {begin, u, 0, 0, end}, invalid);
  }
  run(5, {begin, end}, Status::UnsupportedCommand);
  std::printf("Operating Profiles: %u CHIP TLV command cases passed\n", count);
}
