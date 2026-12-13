#pragma once
#include "xiaomi_property_report.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
/* MCU event occurrences waiting for the Cloud, oldest first, never coalesced. One producer
 * (the UART engine's event callback, serialized by that engine) and one consumer (the Cloud
 * transport task). push() neither blocks nor allocates. Figures: docs/DECISIONS.md. */
class XiaomiEventReport {
public:
  static constexpr unsigned Capacity = 4, MaxArguments = 4;
  static constexpr size_t ArgumentsSize = 96, MinOutput = 320;
  /* As the stock firmware: an occurrence is sent again until acknowledged or 30 min old. */
  static constexpr uint64_t MaxAgeMs = 1800000;
  struct Argument {
    uint16_t piid;
    const char *json; /* One JSON scalar, as the UART engine validated it. */
  };
  /* Producer. False: the occurrence was not kept, and is counted in dropped(). */
  bool push(uint16_t siid, uint16_t eiid, const Argument *arguments, size_t count, uint64_t now_ms);
  /* Consumer. expire() runs whether or not a session exists, so that occurrences nobody can
   * be told about in time do not hold the places of later ones. */
  void expire(uint64_t now_ms);
  /* The stock envelope: `retry` counts the earlier sends of this occurrence, `timestamp` is
   * `utc_s` (UTC seconds), `tick` the uptime in tenths of a second. */
  bool build(uint64_t did, uint32_t id, uint64_t now_ms, char *output, size_t capacity,
             uint32_t utc_s = 0);
  void acknowledge(bool success);
  unsigned dropped() const { return mDropped.load(); }

private:
  struct Entry {
    uint64_t at_ms;
    uint16_t siid, eiid;
    char arguments[ArgumentsSize];
  };
  void drop();
  Entry mEntries[Capacity]{};
  std::atomic<unsigned> mHead{0}, mTail{0}, mDropped{0};
  uint32_t mAttempts = 0;
  bool mSent = false;
};
/* One upload in flight for both kinds. An occurrence goes before a property batch; after a
 * failed occurrence the next upload is a property batch if there is one. */
class XiaomiUploads {
public:
  XiaomiUploads(XiaomiEventReport &events, XiaomiPropertyReport &properties)
      : mEvents(events), mProperties(properties) {}
  bool build(uint64_t did, uint32_t id, uint64_t now_ms, char *output, size_t capacity,
             uint32_t utc_s = 0);
  void acknowledge(bool success);

private:
  XiaomiEventReport &mEvents;
  XiaomiPropertyReport &mProperties;
  bool mEvent = false, mYield = false;
};
