#pragma once
#include <cstddef>
#include <cstdint>
/* Latest-value coalescing; ACK commits the sent snapshot, never the newer source
 * value. Poll only validated, fresh scalar values from the canonical UART map. */
class XiaomiPropertyReport {
public:
  static constexpr size_t MaxProperties = 32, MaxBatch = 8, ValueSize = 128, JsonSize = 1368;
  struct Value {
    uint16_t siid, piid;
    char json[ValueSize];
  };
  using Read = bool (*)(void *, size_t index, Value &);
  XiaomiPropertyReport(void *context, Read read) : mContext(context), mRead(read) {}
  void reset();
  bool build(uint64_t did, uint32_t id, char *output, size_t capacity);
  void acknowledge(bool success);

private:
  void *mContext;
  Read mRead;
  /* What the Cloud acknowledged and what was sent, as 64-bit FNV-1a digests of the JSON text,
   * not the text (4.3 KB fewer, Dormitor bench 2026-12-09). 0 is "nothing": a digest of 0 is
   * moved to 1. A collision would leave one change unreported until the next one. */
  static uint64_t digest(const char *json);
  uint64_t mAcknowledged[MaxProperties]{};
  struct Sent {
    size_t index;
    uint64_t json;
  } mSent[MaxBatch]{};
  size_t mCount = 0, mCursor = 0;
};
