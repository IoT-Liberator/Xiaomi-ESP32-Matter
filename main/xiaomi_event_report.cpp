#include "xiaomi_event_report.h"
#include "decimal64.h"
#include <cstdio>
#include <cstring>
namespace {
/* The engine validated the scalar. This only keeps a value from changing the structure of
 * the message around it. */
bool contained(const char *s) {
  if (!s || !*s)
    return false;
  if (*s != '"')
    return !s[strcspn(s, "\",:[]{} ")];
  for (++s; *s && *s != '"'; ++s)
    if (*s == '\\' && !*++s)
      return false;
  return *s == '"' && !s[1];
}
} // namespace
bool XiaomiEventReport::push(uint16_t siid, uint16_t eiid, const Argument *arguments, size_t count,
                             uint64_t now) {
  unsigned tail = mTail.load();
  Entry &entry = mEntries[tail % Capacity];
  size_t used = 0;
  bool ok = siid && eiid && count <= MaxArguments && (arguments || !count) &&
            tail - mHead.load() < Capacity;
  for (size_t i = 0; ok && i < count; ++i) {
    int n = contained(arguments[i].json) ? snprintf(entry.arguments + used, ArgumentsSize - used,
                                                    "%s{\"piid\":%u,\"value\":%s}", i ? "," : "",
                                                    arguments[i].piid, arguments[i].json)
                                         : -1;
    ok = n > 0 && static_cast<size_t>(n) < ArgumentsSize - used;
    used += ok ? n : 0;
  }
  if (!ok) {
    ++mDropped;
    return false;
  }
  entry.arguments[used] = 0;
  entry.siid = siid;
  entry.eiid = eiid;
  entry.at_ms = now;
  mTail.store(tail + 1);
  return true;
}
void XiaomiEventReport::drop() {
  ++mDropped;
  mAttempts = 0;
  mHead.store(mHead.load() + 1);
}
void XiaomiEventReport::expire(uint64_t now) {
  if (mSent)
    return;
  for (unsigned head; (head = mHead.load()) != mTail.load();) {
    uint64_t at = mEntries[head % Capacity].at_ms;
    if (now < at || now - at <= MaxAgeMs)
      break;
    drop();
  }
}
bool XiaomiEventReport::build(uint64_t did, uint32_t id, uint64_t now, char *output,
                              size_t capacity, uint32_t utc_s) {
  if (!did || !id || !output || capacity < MinOutput || mSent)
    return false;
  expire(now);
  unsigned head = mHead.load();
  if (head == mTail.load())
    return false;
  const Entry &entry = mEntries[head % Capacity];
  char did_text[DECIMAL64_SIZE];
  decimal_u64(did_text, sizeof(did_text), did);
  char tick_text[DECIMAL64_SIZE];
  decimal_u64(tick_text, sizeof(tick_text), now / 100);
  /* At most 200 bytes around the arguments: always below MinOutput. */
  snprintf(output, capacity,
           "{\"id\":%u,\"method\":\"event_occured\",\"params\":{\"did\":\"%s\",\"siid\":%u,"
           "\"eiid\":%u,\"arguments\":[%s]},\"retry\":%u,\"timestamp\":%u,\"tick\":%s}",
           static_cast<unsigned>(id), did_text, entry.siid, entry.eiid, entry.arguments,
           static_cast<unsigned>(mAttempts), static_cast<unsigned>(utc_s), tick_text);
  ++mAttempts;
  mSent = true;
  return true;
}
void XiaomiEventReport::acknowledge(bool success) {
  if (!mSent)
    return;
  mSent = false;
  if (success) {
    mAttempts = 0;
    mHead.store(mHead.load() + 1);
  }
}
bool XiaomiUploads::build(uint64_t did, uint32_t id, uint64_t now, char *output, size_t capacity,
                          uint32_t utc_s) {
  bool yield = mYield;
  mYield = false;
  mEvent = !yield && mEvents.build(did, id, now, output, capacity, utc_s);
  if (mEvent || mProperties.build(did, id, output, capacity))
    return true;
  return mEvent = yield && mEvents.build(did, id, now, output, capacity, utc_s);
}
void XiaomiUploads::acknowledge(bool success) {
  if (mEvent) {
    mEvents.acknowledge(success);
    mYield = !success;
  } else
    mProperties.acknowledge(success);
  mEvent = false;
}
