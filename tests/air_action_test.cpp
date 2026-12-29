#include "air_command_stub.h"
#include "matter_air.cpp"
#include <cassert>
#include <cstdio>

static bool enabled;
static unsigned presentations;
static uint8_t last_action;
bool air_bridge_participate(bool active) {
  enabled = active;
  return true;
}
bool air_bridge_present(uint8_t action, uint8_t slot) {
  assert(slot == (action == air_action::Show ? 7 : 0));
  last_action = action;
  ++presentations;
  return true;
}
static air_mode_t negotiated = AIR_COOPERATIVE;
air_mode_t air_bridge_mode() { return negotiated; }
bool matter_binding_slot(uint8_t fabric, uint64_t node, uint16_t endpoint, uint8_t *slot) {
  *slot = 7;
  return fabric == 2 && node == 123 && endpoint == 4;
}

int main() {
  using namespace air_action;
  using namespace chip;
  esp_matter::endpoint_t ep = 1;
  assert(matter_air_init(&ep));
  app::CommandHandler handler;
  app::ConcreteCommandPath path;
  auto send = [&](std::initializer_list<TLV::Field> fields) {
    TLV::TLVReader reader{fields};
    handler.responses = 0;
    assert(esp_matter::command::registered(path, reader, &handler) == ESP_OK);
    assert(handler.responses == 1);
    return handler.status;
  };
  path.mCommandId = 9;
  assert(send({{0, Participate}}) == Status::InvalidCommand);
  path.mCommandId = 10;
  handler.subject.authMode = Access::AuthMode::kPase;
  assert(send({{0, Participate}}) == Status::UnsupportedAccess);
  handler.subject.authMode = Access::AuthMode::kCase;
  handler.subject.fabricIndex = 0;
  assert(send({{0, Participate}}) == Status::UnsupportedAccess);
  handler.subject.fabricIndex = 1;
  Access::GetAccessControl().admin = false;
  assert(send({{0, Participate}}) == Status::UnsupportedAccess);
  Access::GetAccessControl().admin = true;
  handler.timed = false;
  assert(send({{0, Participate}}) == Status::NeedsTimedInteraction);
  handler.timed = true;
  negotiated = AIR_LOCAL_ONLY;
  assert(send({{0, Participate}}) == Status::InvalidInState);
  negotiated = AIR_COOPERATIVE;
  assert(send({}) == Status::InvalidCommand);
  assert(send({{0, 256}}) == Status::InvalidCommand);
  assert(send({{0, 6}}) == Status::InvalidCommand);
  assert(send({{0, Compare, TLV::kTLVType_UTF8String}}) == Status::InvalidCommand);
  assert(send({{0, Show}, {1, 123}}) == Status::InvalidCommand);
  assert(send({{0, Show}, {2, 4}, {1, 123}}) == Status::InvalidCommand);
  assert(send({{0, Compare}, {1, 123}}) == Status::InvalidCommand);
  assert(send({{0, Show}, {1, 123}, {2, 4}, {3, 2}}) == Status::InvalidCommand);
  assert(send({{0, Show}, {1, 123}, {2, 4}}) == Status::Failure);
  assert(!presentations && !enabled);
  handler.subject.fabricIndex = 2;
  assert(send({{0, Show}, {1, 123}, {2, 3}}) == Status::Failure);
  assert(send({{0, Participate}}) == Status::Success && enabled);
  assert(send({{0, Local}}) == Status::Success && !enabled);
  for (uint8_t i = 0; i < 3; ++i)
    assert(send({{0, i}}) == Status::Success && last_action == i);
  assert(send({{0, Show}, {1, 123}, {2, 4}}) == Status::Success && last_action == Show);
  assert(presentations == 4);
  puts("Cooperative Auto simulated app: command, timed CASE/ACL decisions, TLV fields and actions "
       "passed");
}
