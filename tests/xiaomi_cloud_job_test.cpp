#include "xiaomi_cloud_job.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <string>
#include <thread>
struct Worker {
  std::atomic<bool> entered{false}, finish{false};
  bool success = true;
  unsigned calls = 0;
  static bool execute(void *ctx, const char *request, char *reply, size_t capacity) {
    auto &w = *static_cast<Worker *>(ctx);
    ++w.calls;
    w.entered.store(true);
    while (!w.finish.load())
      std::this_thread::yield();
    snprintf(reply, capacity, "%s", request);
    return w.success;
  }
};
int main() {
  /* Nothing is held between requests: the buffers come with submit(). */
  static_assert(sizeof(XiaomiCloudJob) < 128, "request and response are allocated per job");
  Worker worker;
  XiaomiCloudJob job(&worker, Worker::execute);
  char out[32];
  assert(job.poll(out, sizeof(out)) == 0);
  assert(!job.submit(nullptr));
  assert(!job.submit(std::string(2040, 'a').c_str()));
  assert(job.submit("first"));
  assert(!job.submit("second"));
  job.cancel();
  job.work();
  assert(worker.calls == 0);
  assert(job.submit("old-generation"));
  std::thread thread([&] { job.work(); });
  while (!worker.entered.load())
    std::this_thread::yield();
  job.cancel();
  assert(!job.submit("new-generation"));
  worker.finish.store(true);
  thread.join();
  assert(job.poll(out, sizeof(out)) == 0); // discard stale completion
  assert(job.submit("new-generation"));
  job.work();
  assert(!job.submit("cannot-overwrite-unread"));
  assert(job.poll(out, sizeof(out)) == 1 && !strcmp(out, "new-generation"));
  assert(job.submit("discard-ready-result"));
  job.work();
  job.cancel();
  assert(job.poll(out, sizeof(out)) == 0);
  assert(job.submit("capacity"));
  job.work();
  assert(job.poll(out, 1) == -1);
  worker.success = false;
  assert(job.submit("failure"));
  job.work();
  assert(job.poll(out, sizeof(out)) == -1);
  worker.success = true;
  assert(job.submit("discard-before-submit"));
  worker.entered.store(false);
  worker.finish.store(false);
  std::thread thread2([&] { job.work(); });
  while (!worker.entered.load())
    std::this_thread::yield();
  job.cancel();
  worker.finish.store(true);
  thread2.join();
  assert(job.submit("latest"));
  job.work();
  assert(job.poll(out, sizeof(out)) == 1);
  job.work(); // no pending work
  puts("Cloud worker cancellation/concurrency fixtures passed");
}
