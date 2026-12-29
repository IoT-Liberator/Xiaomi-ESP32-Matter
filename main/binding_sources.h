#pragma once

#include "air_bridge.h"
#include <cmath>
#include <cstring>

namespace binding_sources {
constexpr uint8_t capacity = AIR_SLOTS;
enum Channel : uint8_t {
  PM25 = AIR_PM25,
  PM1 = AIR_PM1,
  PM10 = AIR_PM10,
  TVOC = AIR_TVOC,
  Temperature = AIR_TEMPERATURE,
  Humidity = AIR_HUMIDITY,
  Count = AIR_CHANNELS
};
constexpr uint8_t bit(unsigned i) { return 1u << i; }
constexpr uint8_t all = AIR_ALL_CHANNELS;
constexpr uint8_t pollutant_count = TVOC + 1;
constexpr uint8_t pollutants = bit(pollutant_count) - 1;

struct Identity {
  uint64_t node;
  uint16_t endpoint;
  uint8_t fabric;
  bool operator==(const Identity &other) const {
    return node == other.node && endpoint == other.endpoint && fabric == other.fabric;
  }
};

struct Target {
  Identity key{};
  uint8_t channels = 0;
  bool operator==(const Target &other) const {
    return channels == other.channels && key == other.key;
  }
};

// First eight distinct eligible endpoints in table order. Continue scanning so
// later cluster entries still add channels to an already selected endpoint.
struct Selection {
  Target entries[capacity]{};
  uint8_t size = 0;
  void add(Identity key, uint8_t channels) {
    if (!channels)
      return;
    for (unsigned i = 0; i < size; ++i) {
      if (entries[i].key == key) {
        entries[i].channels |= channels;
        return;
      }
    }
    if (size < capacity)
      entries[size++] = {key, channels};
  }
  bool contains(const Target &target) const {
    for (unsigned i = 0; i < size; ++i)
      if (entries[i] == target)
        return true;
    return false;
  }
};

struct Value {
  air_state_t state = AIR_INVALID;
  uint16_t wire = 0;
};

inline Value concentration(float x) {
  if (!std::isfinite(x) || x < 0 || x > UINT16_MAX)
    return {};
  return {AIR_VALID, static_cast<uint16_t>(x + 0.5f)};
}

inline Value temperature(int16_t hundredths) {
  if (hundredths < -27315)
    return {};
  const int tenths = (hundredths + (hundredths < 0 ? -5 : 5)) / 10;
  return {AIR_VALID, static_cast<uint16_t>(tenths)};
}

inline Value humidity(uint16_t hundredths) {
  if (hundredths > 10000)
    return {};
  return {AIR_VALID, static_cast<uint16_t>((hundredths + 5) / 10)};
}

struct Label {
  char bytes[32]{};
  uint8_t size = 0;
  void assign(const char *text, size_t length) {
    size = length <= sizeof(bytes) ? length : 0;
    if (size)
      memcpy(bytes, text, size);
  }
};

struct Cadence {
  uint16_t minimum_s, heartbeat_s;
  constexpr uint32_t heartbeat_ms() const { return heartbeat_s * 1000u; }
  // Accept an early heartbeat within the same 10% margin we allow after it.
  constexpr uint32_t confirm_after_ms() const { return heartbeat_ms() * 9 / 10; }
  constexpr uint32_t lifetime_ms() const { return heartbeat_ms() * 11 / 10; }
};
constexpr Cadence wired{5, 60}, sleepy{30, 300};

// Only positive evidence of wired power can shorten the subscription.
// An ICD takes precedence even with a wired supply.
struct Power {
  enum Kind : uint8_t { Unknown, Mains, Battery, Absent };
  Kind root = Unknown, endpoint = Unknown;
  // Optional attributes can be absent on a perfectly valid ICD or bridge.
  // Until the server reports UnsupportedCluster, allow for both possibilities.
  bool icd = true, bridged = true;
  bool fast() const {
    return !icd && root != Battery &&
           (endpoint == Mains || (!bridged && root == Mains && endpoint == Absent));
  }
};

// One complete Matter report, including any chunks. This staging buffer is
// necessary because the unit can follow the value. It never pairs channels.
struct Report {
  Power power;
  bool root_power_seen = false, endpoint_power_seen = false, icd_seen = false;
  Value values[Count]{};
  uint32_t version[Count]{};
  uint8_t measured = 0, units = 0, qualified = 0, revoked = 0;
  Label root, endpoint;
  bool root_seen = false, endpoint_seen = false;
  uint8_t touched() const { return measured | units | revoked; }
};

inline void update(Power &power, const Report &report) {
  if (report.root_power_seen)
    power.root = report.power.root;
  if (report.endpoint_power_seen)
    power.endpoint = report.power.endpoint;
  if (report.icd_seen)
    power.icd = report.power.icd;
  if (report.endpoint_seen)
    power.bridged = report.power.bridged;
}

class Readings {
public:
  void clear(uint8_t slot) {
    if (granted)
      air_bridge_unbind(slot);
    *this = {};
  }
  bool active() const { return granted != 0; }
  bool confirmation_due(uint64_t now, Cadence cadence) const {
    for (unsigned i = 0; i < Count; ++i)
      if ((granted & bit(i)) && now - observed[i] >= cadence.confirm_after_ms())
        return true;
    return !granted;
  }
  // A scoped Read confirms the server's *current* attributes even if unchanged.
  // Never apply it over a subscription update received while that Read was open.
  void consume(uint8_t slot, const Target &target, const Report &report, uint64_t at,
               Cadence cadence, bool confirm = false, uint8_t superseded = 0) {
    const uint8_t mask = target.channels & ~superseded;
    // An access denial wins even when a newer measurement overlapped the Read.
    const uint8_t lost = report.revoked & target.channels;
    const uint8_t measured = report.measured & mask & ~lost;
    const uint8_t units = report.units & mask;
    const uint8_t next = (granted & ~lost) | measured;
    if (!next && granted)
      air_bridge_unbind(slot);
    granted = next;
    if (report.root_seen)
      root = report.root;
    if (report.endpoint_seen)
      endpoint = report.endpoint;
    if (granted) {
      const auto &name = endpoint.size ? endpoint : root;
      air_bridge_bind(slot, granted, name.bytes, name.size);
    }
    qualified &= ~(units | lost);
    qualified |= report.qualified & units & ~lost;
    versioned &= ~lost;
    for (unsigned i = 0; i < Count; ++i) {
      const uint8_t b = bit(i);
      if (!(granted & b))
        continue;
      const bool bad_unit = (pollutants & b) && !(qualified & b);
      if (!(measured & b) && !(bad_unit && (units & b)))
        continue;
      Value value = bad_unit ? Value{} : report.values[i];
      if ((measured & b) && value.state != AIR_INVALID) {
        if (!confirm && (versioned & b) && versions[i] == report.version[i])
          continue;
        versions[i] = report.version[i];
        versioned |= b;
      }
      observed[i] = at;
      air_bridge_report(slot, i, value.state, value.wire, static_cast<uint32_t>(at),
                        cadence.lifetime_ms());
    }
  }

private:
  Label root, endpoint;
  uint32_t versions[Count]{};
  uint64_t observed[Count]{};
  uint8_t granted = 0, qualified = 0, versioned = 0;
};
} // namespace binding_sources
