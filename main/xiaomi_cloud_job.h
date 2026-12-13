#pragma once
#include "xiaomi_ots.h"
#include <atomic>
#include <cstring>
#include <new>
/* Single producer (TLS task), single worker. Cancellation invalidates a generation,
 * never overwrites a request still owned by the UART worker. The request and the response are
 * allocated by submit() and freed when the job is cleared: no memory is held between requests
 * (Dormitor bench, 2026-12-09). The producer allocates and frees them; the worker touches them
 * only while it runs the job. */
class XiaomiCloudJob {
public:
  using Execute = bool (*)(void *, const char *, char *, size_t);
  static constexpr size_t ResponseSize = XIAOMI_OTS_PAYLOAD_MAX + 1;
  XiaomiCloudJob(void *context, Execute execute) : mContext(context), mExecute(execute) {}
  ~XiaomiCloudJob() { release(); }
  XiaomiCloudJob(const XiaomiCloudJob &) = delete;
  XiaomiCloudJob &operator=(const XiaomiCloudJob &) = delete;
  bool running() const { return mState.load() == Running; }
  void cancel() {
    ++mGeneration;
    State expected = Ready;
    if (mState.compare_exchange_strong(expected, Done) || mState.load() == Done)
      clear();
  }
  bool submit(const char *request) {
    if (!request || strlen(request) > XIAOMI_OTS_PAYLOAD_MAX)
      return false;
    if (mState.load() == Done && mJobGeneration != mGeneration)
      clear();
    if (mState.load() != Idle)
      return false;
    size_t length = strlen(request);
    mRequest = new (std::nothrow) char[length + 1];
    mResponse = mRequest ? new (std::nothrow) char[ResponseSize]() : nullptr;
    if (!mResponse) {
      release();
      return false;
    }
    mRequestSize = length + 1;
    memcpy(mRequest, request, length + 1);
    mJobGeneration = mGeneration;
    mState.store(Ready);
    return true;
  }
  /* Called on the transport task; 0 pending, 1 completed, -1 failed. */
  int poll(char *output, size_t capacity) {
    if (mState.load() != Done)
      return 0;
    int result = 0;
    if (mJobGeneration == mGeneration) {
      size_t n = strlen(mResponse);
      result = mSuccess && output && capacity > n ? 1 : -1;
      if (result == 1)
        memcpy(output, mResponse, n + 1);
    }
    clear();
    return result;
  }
  void work() {
    State expected = Ready;
    if (!mState.compare_exchange_strong(expected, Running))
      return;
    mResponse[0] = 0;
    mSuccess = mExecute && mExecute(mContext, mRequest, mResponse, ResponseSize);
    mResponse[ResponseSize - 1] = 0;
    mState.store(Done);
  }

private:
  enum State { Idle, Ready, Running, Done };
  void release() {
    if (mRequest) {
      volatile char *p = mRequest;
      for (size_t i = 0; i < mRequestSize; ++i)
        p[i] = 0;
      delete[] mRequest;
    }
    if (mResponse) {
      volatile char *p = mResponse;
      for (size_t i = 0; i < ResponseSize; ++i)
        p[i] = 0;
      delete[] mResponse;
    }
    mRequest = mResponse = nullptr;
    mRequestSize = 0;
  }
  void clear() {
    release();
    mState.store(Idle);
  }
  void *mContext;
  Execute mExecute;
  std::atomic<State> mState{Idle};
  uint64_t mGeneration = 0, mJobGeneration = 0;
  bool mSuccess = false;
  char *mRequest = nullptr, *mResponse = nullptr;
  size_t mRequestSize = 0;
};
