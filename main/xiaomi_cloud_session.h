#pragma once
#include "xiaomi_ots.h"
#include <cstddef>
#include <cstdint>

/* Runs on one transport task. Callbacks must finish before another session call.
 * TLS peer verification is a prerequisite of start(). No socket/Wi-Fi ownership here. */
class XiaomiCloudSession {
public:
  struct Operations {
    void *context;
    bool (*send)(void *, const uint8_t *, size_t);
    xiaomi_ots_sign_t sign;
    bool (*info)(void *, uint32_t id, char *, size_t);
    bool (*rpc_submit)(void *, const char *);
    int (*rpc_poll)(void *, char *, size_t);
    void (*rpc_cancel)(void *);
    bool (*report)(void *, uint32_t id, char *, size_t);
    void (*report_ack)(void *, bool success);
  };
  enum class State { Stopped, Login, Verify, Metadata, Online, Rotating, Failed };
  XiaomiCloudSession(uint64_t did, Operations operations);
  ~XiaomiCloudSession();
  XiaomiCloudSession(const XiaomiCloudSession &) = delete;
  XiaomiCloudSession &operator=(const XiaomiCloudSession &) = delete;
  /* The JSON scratch a connected session holds: from start() to stop(). */
  static constexpr size_t JsonSize = XIAOMI_OTS_PAYLOAD_MAX + 1;
  bool set_identity(uint64_t did);
  bool start(uint64_t now_ms, uint64_t utc_ms = 0);
  bool feed(const uint8_t *data, size_t size, uint64_t now_ms);
  bool tick(uint64_t now_ms);
  void stop();
  State state() const { return mState; }
  bool online() const { return mState == State::Online; }
  uint32_t unknown_answers() const { return mUnknownAnswers; }
  uint32_t unknown_id() const { return mUnknownId; }
  uint16_t unknown_record() const { return mUnknownRecord; }
  uint32_t report_id() const { return mReportId; }
  /* Why the session last failed, for the log: nullptr if it did not. The record that failed it
   * (type, id) and the state it was in come with it. */
  const char *why() const { return mWhy; }
  uint8_t why_type() const { return mWhyType; }
  uint16_t why_id() const { return mWhyId; }
  uint8_t why_state() const { return mWhyState; }
  uint64_t synchronized_ms(uint64_t now_ms) const;

private:
  static bool receive(void *context, const xiaomi_ots_record_t *record);
  bool record(const xiaomi_ots_record_t &record);
  bool send(uint16_t id, uint8_t type, const void *payload, size_t size);
  bool fail();
  bool fail(const char *why);
  bool no(const char *why); // records why (the first reason wins) and returns false
  const char *mWhy = nullptr;
  uint8_t mWhyType = 0, mWhyState = 0;
  uint16_t mWhyId = 0, mRecordId = 0;
  uint8_t mRecordType = 0;
  uint16_t next_id();
  void report_done(bool success);
  void wipe_json();
  uint64_t mDid, mNow = 0, mDeadline = 0, mKeepAt = 0, mKeepDeadline = 0;
  uint64_t mInfoAt = 0, mInfoDeadline = 0, mReportAt = 0, mReportDeadline = 0;
  uint16_t mReportId = 0;
  uint8_t mReportFailures = 0;
  uint64_t mSyncAt = 0, mSyncDeadline = 0, mClockAt = 0, mClockValue = 0;
  Operations mOps;
  State mState = State::Stopped;
  uint32_t mUnknownAnswers = 0; /* passed over, for the log */
  uint32_t mUnknownId = 0;      /* JSON id of the last of them */
  uint16_t mUnknownRecord = 0;  /* and its record id */
  uint16_t mSequence = 0, mLoginId = 0, mInfoId = 0, mKeepId = 0, mSyncId = 0;
  xiaomi_ots_stream_t mStream{};
  /* Memory (Dormitor bench, 2026-12-09: the Cloud's state did not fit in one block): the
   * record being sent is allocated for that send only, the JSON scratch while connected, and
   * the cached reply at its own length. */
  char *mJson = nullptr;
  /* Prevent duplicate actuation within a TLS session. Reconnect starts a new session. */
  uint32_t mRequests[64]{};
  unsigned mRequestCount = 0;
  bool mRpcPending = false;
  uint16_t mRpcHeaderId = 0;
  uint32_t mRpcId = 0, mCachedId = 0;
  char *mCachedReply = nullptr;
};
