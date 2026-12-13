#include "xiaomi_cloud_session.h"
#include "miot_product.h"
#include "xiaomi_policy.h"
#include <cJSON.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>

namespace {
bool integer(const cJSON *value, uint32_t &out) {
  if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble) || value->valuedouble < 1 ||
      value->valuedouble > INT32_MAX || std::floor(value->valuedouble) != value->valuedouble)
    return false;
  out = static_cast<uint32_t>(value->valuedouble);
  return true;
}
bool unique(const cJSON *node, unsigned depth = 0) {
  if (!node || depth > 4)
    return false;
  unsigned n = 0;
  for (auto *p = node->child; p; p = p->next) {
    if (++n > 32 || !unique(p, depth + 1))
      return false;
    if (cJSON_IsObject(node))
      for (auto *q = node->child; q != p; q = q->next)
        if (!p->string || !q->string || !strcmp(p->string, q->string))
          return false;
  }
  return true;
}
} // namespace
XiaomiCloudSession::XiaomiCloudSession(uint64_t did, Operations operations)
    : mDid(did), mOps(operations) {}
XiaomiCloudSession::~XiaomiCloudSession() { stop(); }
namespace {
void release(char *&text, size_t size) {
  if (!text)
    return;
  volatile char *p = text;
  for (size_t i = 0; i < size; ++i)
    p[i] = 0;
  delete[] text;
  text = nullptr;
}
} // namespace
void XiaomiCloudSession::wipe_json() {
  if (mJson)
    memset(mJson, 0, JsonSize);
}
void XiaomiCloudSession::stop() {
  if (mOps.rpc_cancel)
    mOps.rpc_cancel(mOps.context);
  if (mOps.report_ack)
    mOps.report_ack(mOps.context, false);
  mReportId = 0;
  mReportFailures = 0;
  mReportDeadline = mReportAt = mInfoDeadline = 0;
  mRpcPending = false;
  mCachedId = 0;
  release(mCachedReply, mCachedReply ? strlen(mCachedReply) : 0);
  mState = State::Stopped;
  xiaomi_ots_stream_reset(&mStream);
  release(mJson, JsonSize);
  memset(mRequests, 0, sizeof(mRequests));
  mRequestCount = 0;
  mLoginId = mInfoId = mKeepId = mSyncId = 0;
  mDeadline = mKeepDeadline = mSyncDeadline = 0;
}
bool XiaomiCloudSession::no(const char *why) {
  if (!mWhy) {
    mWhy = why;
    mWhyType = mRecordType;
    mWhyId = mRecordId;
    mWhyState = static_cast<uint8_t>(mState);
  }
  return false;
}
bool XiaomiCloudSession::fail(const char *why) {
  (void)no(why);
  return fail();
}
bool XiaomiCloudSession::fail() {
  (void)no("unspecified");
  stop();
  mState = State::Failed;
  return false;
}
/* An upload that was not acknowledged doubles the wait before the next one, 1.1 s up to
 * 60 s; an acknowledged one restores 1.1 s. The session itself is judged by its keepalive. */
void XiaomiCloudSession::report_done(bool success) {
  if (mOps.report_ack)
    mOps.report_ack(mOps.context, success);
  mReportFailures = success ? 0 : mReportFailures < 6 ? mReportFailures + 1 : 6;
  mReportId = 0;
  mReportDeadline = 0;
  mReportAt = mNow + (mReportFailures < 6 ? 1100u << mReportFailures : 60000u);
}
uint16_t XiaomiCloudSession::next_id() {
  if (!++mSequence)
    ++mSequence;
  return mSequence;
}
bool XiaomiCloudSession::send(uint16_t id, uint8_t type, const void *data, size_t size) {
  auto *tx = new (std::nothrow) uint8_t[XIAOMI_OTS_RECORD_MAX];
  if (!tx)
    return no("no memory for a record to send");
  size_t n = xiaomi_ots_encode(id, type, data, size, tx, XIAOMI_OTS_RECORD_MAX);
  bool ok = n ? (mOps.send && mOps.send(mOps.context, tx, n)) || no("TLS write failed")
              : no("record too large to encode");
  volatile uint8_t *p = tx;
  for (size_t i = 0; i < XIAOMI_OTS_RECORD_MAX; ++i)
    p[i] = 0;
  delete[] tx;
  return ok;
}
bool XiaomiCloudSession::set_identity(uint64_t did) {
  if (mState != State::Stopped || !did)
    return false;
  mDid = did;
  return true;
}
bool XiaomiCloudSession::start(uint64_t now, uint64_t utc) {
  stop();
  mWhy = nullptr;
  mRecordType = 0;
  mRecordId = 0;
  if (!mDid || !mOps.send || !mOps.sign || !mOps.info || !mOps.rpc_submit || !mOps.rpc_poll ||
      !mOps.rpc_cancel)
    return fail("operations or DID missing");
  mJson = new (std::nothrow) char[JsonSize]();
  if (!mJson)
    return fail("no memory for the JSON buffer");
  mNow = now;
  mClockAt = now;
  mClockValue = utc >= UINT64_C(1577836800000) && utc <= UINT64_C(4102444800000) ? utc : 0;
  uint8_t login[24];
  size_t n = xiaomi_ots_login(MIOT_PRODUCT_MODEL, login);
  mLoginId = next_id();
  mState = State::Login;
  mDeadline = now + 10000;
  return send(mLoginId, 0, login, n) || fail("login not sent");
}
bool XiaomiCloudSession::receive(void *context, const xiaomi_ots_record_t *record) {
  return static_cast<XiaomiCloudSession *>(context)->record(*record);
}
bool XiaomiCloudSession::feed(const uint8_t *data, size_t size, uint64_t now) {
  if (mState == State::Stopped || mState == State::Failed)
    return no("data after the session ended");
  if (now < mNow)
    return no("clock went backwards");
  mNow = now;
  if (!tick(now))
    return fail("tick");
  if (!xiaomi_ots_stream_feed(&mStream, data, size, receive, this))
    return fail("stream rejected (bad header or a record refused)");
  return true;
}
uint64_t XiaomiCloudSession::synchronized_ms(uint64_t now) const {
  return mClockValue ? mClockValue + (now >= mClockAt ? now - mClockAt : 0) : 0;
}
bool XiaomiCloudSession::record(const xiaomi_ots_record_t &r) {
  mRecordType = r.type;
  mRecordId = r.id;
  if (!mJson)
    return no("record without a JSON buffer");
  if (mState == State::Login || mState == State::Verify) {
    if (!xiaomi_ots_ack_matches(&r, mLoginId, 1))
      return no("login: answer is not the ack of our login record");
    char challenge[33];
    auto ack = xiaomi_ots_login_ack(r.payload, r.size, challenge);
    if (ack == XIAOMI_OTS_CHALLENGE && mState == State::Login) {
      bool ok = xiaomi_ots_verify_json(mDid, challenge, mOps.sign, mOps.context, mJson, JsonSize);
      memset(challenge, 0, sizeof(challenge));
      if (!ok)
        return no("login: challenge could not be signed");
      mLoginId = next_id();
      mState = State::Verify;
      mDeadline = mNow + 10000;
      ok = send(mLoginId, 0, mJson, strlen(mJson));
      wipe_json();
      return ok;
    }
    if (ack != XIAOMI_OTS_ACCEPTED)
      return no(ack == XIAOMI_OTS_CHALLENGE ? "login: second challenge after verify"
                                            : "login: refused by the server");
    mState = State::Metadata;
    mInfoId = next_id();
    mDeadline = mNow + 10000;
    mInfoAt = mNow + 1800000;
    mReportAt = mNow + 1100;
    if (!mOps.info(mOps.context, mInfoId, mJson, JsonSize))
      return no("_otc.info could not be built");
    bool ok = send(mInfoId, 6, mJson, strlen(mJson));
    wipe_json();
    mKeepAt = mNow + 16000;
    mSyncAt = mNow;
    return ok;
  }
  if (r.type == 2)
    return (r.size == 0 || no("server keepalive with a payload")) && send(r.id, 3, nullptr, 0);
  if (r.type == 3)
    return r.size == 0 && mKeepId && r.id == mKeepId ? (mKeepId = 0, mKeepDeadline = 0, true)
                                                     : no("keepalive ack not for our keepalive");
  if (r.type == 5) {
    uint64_t value;
    if (!mSyncId || r.id != mSyncId || !xiaomi_ots_sync_ack(r.payload, r.size, &value) ||
        value < UINT64_C(1577836800000) || value > UINT64_C(4102444800000))
      return no("time sync answer refused");
    mClockValue = value;
    mClockAt = mNow;
    mSyncId = 0;
    mSyncDeadline = 0;
    return true;
  }
  /* A request or answer with no payload is passed over, as the stock firmware does
   * (OtsHandleIncomingPacket): the backend sent an empty answer (type 7, id 0) after the login on
   * the Dormitor unit, 2026-12-10. A payload may end in NUL bytes, which C strings carry; a NUL
   * before its end is refused. */
  if ((r.type == 6 || r.type == 7) && !r.size)
    return true;
  size_t size = r.size;
  while (size && !r.payload[size - 1])
    --size;
  if ((r.type != 6 && r.type != 7) || !size || r.size > XIAOMI_OTS_PAYLOAD_MAX ||
      memchr(r.payload, 0, size))
    return no("record type, size or NUL refused");
  memcpy(mJson, r.payload, size);
  mJson[size] = 0;
  if (!miio_json_bounded(mJson))
    return no("JSON out of bounds");
  const char *end;
  cJSON *root = cJSON_ParseWithOpts(mJson, &end, true);
  uint32_t id = 0;
  bool ok = (cJSON_IsObject(root) && unique(root) &&
             integer(cJSON_GetObjectItemCaseSensitive(root, "id"), id)) ||
            no("JSON not an object, duplicate keys or no integer id");
  if (ok && r.type == 7) {
    bool success = cJSON_GetObjectItemCaseSensitive(root, "result") &&
                   !cJSON_GetObjectItemCaseSensitive(root, "error") &&
                   !cJSON_GetObjectItemCaseSensitive(root, "method");
    /* An answer is matched by its JSON id alone, as the stock firmware does
     * (OtUpRpcDelegateAckHandle): the backend sends record id 0 with the answer to _otc.info and
     * other record ids with the answers to reports (the Dormitor unit, 2026-12-10). */
    if (mInfoId && id == mInfoId) {
      ok = success || no("_otc.info answered with an error");
      if (ok) {
        mInfoId = 0;
        mInfoDeadline = 0;
        if (mState == State::Metadata) {
          mState = State::Online;
          mDeadline = 0;
        }
      }
    } else if (mReportId && id == mReportId) {
      report_done(success);
    } else {
      /* An answer nobody waits for is passed over, online or not, as the stock firmware does: a
       * late ACK after a report timeout, or one the backend sends on its own. It never
       * acknowledges a newer batch. */
      mUnknownAnswers++;
      mUnknownId = id;
      mUnknownRecord = r.id;
    }
  } else if (ok) {
    ok = (mState == State::Online || no("server request before online")) &&
         ((cJSON_IsString(cJSON_GetObjectItemCaseSensitive(root, "method")) &&
           !cJSON_GetObjectItemCaseSensitive(root, "result") &&
           !cJSON_GetObjectItemCaseSensitive(root, "error")) ||
          no("server request not a method call"));
    bool seen = false;
    for (unsigned i = 0; i < mRequestCount; ++i)
      seen |= mRequests[i] == id;
    if (ok && seen && mCachedReply && id == mCachedId) {
      ok = send(r.id, 7, mCachedReply, strlen(mCachedReply));
    } else if (ok && (seen || mRpcPending || mRequestCount == 64)) {
      int n = snprintf(
          mJson, JsonSize,
          "{\"id\":%u,\"error\":{\"code\":-32001,\"message\":\"Busy or duplicate request\"}}",
          static_cast<unsigned>(id));
      ok = n > 0 && static_cast<size_t>(n) < JsonSize && send(r.id, 7, mJson, n);
    } else if (ok) {
      if (mOps.rpc_submit(mOps.context, reinterpret_cast<const char *>(r.payload))) {
        mRequests[mRequestCount++] = id;
        mRpcPending = true;
        mRpcHeaderId = r.id;
        mRpcId = id;
      } else {
        int n =
            snprintf(mJson, JsonSize,
                     "{\"id\":%u,\"error\":{\"code\":-32000,\"message\":\"Control worker busy\"}}",
                     static_cast<unsigned>(id));
        ok = n > 0 && static_cast<size_t>(n) < JsonSize && send(r.id, 7, mJson, n);
      }
    }
  }
  cJSON_Delete(root);
  wipe_json();
  return ok;
}
bool XiaomiCloudSession::tick(uint64_t now) {
  if (mState == State::Failed || mState == State::Stopped)
    return no("tick after the session ended");
  if (now < mNow)
    return no("clock went backwards");
  mNow = now;
  if (mDeadline && now >= mDeadline)
    return fail(mState == State::Login      ? "timeout: no login answer"
                : mState == State::Verify   ? "timeout: no answer to the signed challenge"
                : mState == State::Metadata ? "timeout: no answer to _otc.info"
                                            : "timeout: session rotation");
  if (mKeepDeadline && now >= mKeepDeadline)
    return fail("timeout: keepalive not acknowledged");
  if (mSyncDeadline && now >= mSyncDeadline)
    return fail("timeout: time sync not answered");
  if (mInfoDeadline && now >= mInfoDeadline)
    return fail("timeout: periodic _otc.info not answered");
  if (mReportDeadline && now >= mReportDeadline)
    report_done(false);
  if (mRpcPending) {
    int complete = mOps.rpc_poll(mOps.context, mJson, JsonSize);
    if (complete < 0)
      return fail("control request failed");
    if (complete > 0) {
      if (!send(mRpcHeaderId, 7, mJson, strlen(mJson)))
        return fail("send");
      release(mCachedReply, mCachedReply ? strlen(mCachedReply) : 0);
      size_t length = strlen(mJson);
      mCachedReply = new (std::nothrow) char[length + 1];
      if (mCachedReply) {
        memcpy(mCachedReply, mJson, length + 1);
        mCachedId = mRpcId; // without memory a repeat is answered "busy or duplicate"
      } else
        mCachedId = 0;
      wipe_json();
      mRpcPending = false;
      if (mRequestCount == 64) {
        /* Rotate the authenticated session instead of rejecting commands forever. */
        mState = State::Rotating;
        mDeadline = now + 1000;
      }
    }
  }
  if (mState == State::Metadata || mState == State::Online) {
    if (!mKeepId && now >= mKeepAt) {
      mKeepId = next_id();
      mKeepDeadline = now + 45000;
      mKeepAt = now + 16000;
      if (!send(mKeepId, 2, nullptr, 0))
        return fail("send");
    }
    if (!mSyncId && now >= mSyncAt) {
      uint8_t request[16];
      xiaomi_ots_sync_request(synchronized_ms(now), request);
      mSyncId = next_id();
      mSyncDeadline = now + 10000;
      mSyncAt = now + 60000;
      if (!send(mSyncId, 4, request, sizeof(request)))
        return fail("send");
    }
  }
  if (mState == State::Online) {
    if (!mInfoId && now >= mInfoAt) {
      mInfoId = next_id();
      if (!mOps.info(mOps.context, mInfoId, mJson, JsonSize) ||
          !send(mInfoId, 6, mJson, strlen(mJson)))
        return fail("send");
      wipe_json();
      mInfoDeadline = now + 10000;
      mInfoAt = now + 1800000;
    }
    if (mOps.report && !mReportId && now >= mReportAt) {
      mReportAt = now + 1100;
      uint16_t id = next_id();
      if (mOps.report(mOps.context, id, mJson, JsonSize)) {
        mReportId = id;
        mReportDeadline = now + 4000;
        if (!send(id, 6, mJson, strlen(mJson)))
          return fail("send");
      }
      wipe_json();
    }
  }
  return true;
}
