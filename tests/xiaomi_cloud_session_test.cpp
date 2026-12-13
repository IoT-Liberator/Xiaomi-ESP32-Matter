#include "xiaomi_cloud_job.h"
#include "xiaomi_cloud_session.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
struct Message {
  uint16_t id;
  uint8_t type;
  std::string body;
};
struct Peer {
  std::vector<Message> sent;
  bool send_ok = true, sign_ok = true, info_ok = true, rpc_ok = true;
  unsigned calls = 0;
  bool report_dirty = false;
  unsigned report_acks = 0;
  bool report_success = false;
  bool hold = false;
  XiaomiCloudJob job;
  Peer() : job(this, rpc) {}
  static bool send(void *p, const uint8_t *data, size_t n) {
    auto &self = *static_cast<Peer *>(p);
    assert(n >= 8 && n == 8u + ((size_t)data[6] << 8 | data[7]));
    self.sent.push_back({(uint16_t)((uint16_t)data[1] << 8 | data[2]), data[5],
                         std::string((const char *)data + 8, n - 8)});
    return self.send_ok;
  }
  static bool sign(void *p, const uint8_t *data, uint8_t *digest) {
    auto &self = *static_cast<Peer *>(p);
    assert(data[0] == 0 && data[32] == 'a');
    memset(digest, 7, 32);
    return self.sign_ok;
  }
  static bool info(void *p, uint32_t id, char *out, size_t n) {
    auto &self = *static_cast<Peer *>(p);
    snprintf(out, n, "{\"id\":%u,\"method\":\"_otc.info\",\"params\":{}}", id);
    return self.info_ok;
  }
  static bool rpc(void *p, const char *in, char *out, size_t n) {
    auto &self = *static_cast<Peer *>(p);
    assert(strlen(in) > 0 && strstr(in, "method"));
    ++self.calls;
    snprintf(out, n, "{\"id\":123,\"result\":[\"ok\"]}");
    return self.rpc_ok;
  }
  static bool submit(void *p, const char *in) { return static_cast<Peer *>(p)->job.submit(in); }
  static int poll(void *p, char *out, size_t n) {
    auto &self = *static_cast<Peer *>(p);
    if (!self.hold)
      self.job.work();
    return self.job.poll(out, n);
  }
  static void cancel(void *p) { static_cast<Peer *>(p)->job.cancel(); }
  static bool report(void *ctx, uint32_t id, char *out, size_t capacity) {
    auto &p = *static_cast<Peer *>(ctx);
    if (!p.report_dirty)
      return false;
    snprintf(out, capacity, "{\"id\":%u,\"method\":\"properties_changed\",\"params\":[]}", id);
    return true;
  }
  static void report_ack(void *ctx, bool ok) {
    auto &p = *static_cast<Peer *>(ctx);
    ++p.report_acks;
    p.report_success = ok;
    if (ok)
      p.report_dirty = false;
  }
  XiaomiCloudSession::Operations operations() {
    return {this, send, sign, info, submit, poll, cancel, report, report_ack};
  }
};
static bool deliver(XiaomiCloudSession &s, uint16_t id, uint8_t type, const std::string &body,
                    uint64_t now = 100) {
  uint8_t wire[XIAOMI_OTS_RECORD_MAX];
  auto n = xiaomi_ots_encode(id, type, body.data(), body.size(), wire, sizeof(wire));
  assert(n);
  for (size_t i = 0; i < n; ++i)
    if (!s.feed(wire + i, 1, now))
      return false;
  return true;
}
static void login(XiaomiCloudSession &s, Peer &p, bool challenge = true) {
  assert(s.start(0, 1700000000000));
  assert(p.sent.back().type == 0 && p.sent.back().body[0] == 21);
  if (challenge) {
    assert(deliver(s, p.sent.back().id, 1, "{\"code\":1,\"sign_suite\":1,\"cloud_random\":\"abc\"}",
                   1));
    assert(s.state() == XiaomiCloudSession::State::Verify);
    assert(p.sent.back().body.find("\"did\":18446744073709551615") != std::string::npos);
  }
  assert(deliver(s, p.sent.back().id, 1, "{\"code\":0}", 2));
  assert(!s.online() && s.state() == XiaomiCloudSession::State::Metadata);
  const auto metadata = p.sent.back();
  assert(metadata.type == 6 && metadata.body.find("_otc.info") != std::string::npos);
  // feed() may emit clock sync before consuming the metadata acknowledgement.
  assert(deliver(s, metadata.id, 7,
                 "{\"id\":" + std::to_string(metadata.id) + ",\"result\":[\"ok\"]}", 3));
  assert(s.online());
  Message sync{};
  for (const auto &m : p.sent)
    if (m.type == 4)
      sync = m;
  assert(sync.type == 4 && sync.body.size() == 16);
  uint8_t ack[16];
  xiaomi_ots_sync_request(1700000000010, ack);
  memcpy(ack + 8, ack, 8);
  assert(deliver(s, sync.id, 5, std::string((char *)ack, 16), 4));
  assert(s.synchronized_ms(14) == 1700000000020);
}
int main() {
  /* The record, the JSON scratch and the cached reply are allocated when used. */
  static_assert(sizeof(XiaomiCloudSession) < 3 * 1024, "no payload-sized arrays inside");
  Peer p;
  XiaomiCloudSession s(UINT64_MAX, p.operations());
  assert(!s.tick(0) && !s.feed(nullptr, 0, 0));
  assert(!s.set_identity(0));
  assert(s.set_identity(UINT64_MAX));
  login(s, p);
  assert(!s.set_identity(4));
  assert(deliver(s, 700, 6, "{\"id\":123,\"method\":\"get_properties\",\"params\":[]}", 100));
  assert(s.tick(100));
  assert(p.calls == 1 && p.sent.back().id == 700 && p.sent.back().type == 7);
  assert(deliver(s, 701, 6, "{\"id\":123,\"method\":\"get_properties\",\"params\":[]}", 101));
  assert(p.calls == 1 && p.sent.back().body.find("result") != std::string::npos);
  assert(deliver(s, 45, 2, "", 102));
  assert(p.sent.back().id == 45 && p.sent.back().type == 3);
  assert(s.tick(16002));
  auto keep = p.sent.back();
  assert(keep.type == 2);
  assert(deliver(s, keep.id, 3, "", 16003));
  assert(!s.tick(16002)); // monotonic time required
  s.stop();
  assert(s.state() == XiaomiCloudSession::State::Stopped);
  login(s, p, false);
  assert(!deliver(s, 5, 3, "", 100)); // unsolicited acknowledgement
  assert(s.state() == XiaomiCloudSession::State::Failed);
  const std::vector<std::string> invalid = {"{\"id\":0,\"method\":\"x\"}",
                                            "{\"id\":2147483648,\"method\":\"x\"}",
                                            "{\"id\":1.5,\"method\":\"x\"}",
                                            "{\"id\":1,\"id\":2,\"method\":\"x\"}",
                                            "{\"id\":1,\"method\":\"x\",\"result\":[]}",
                                            "{\"id\":1}",
                                            "[]",
                                            "null",
                                            "{\"id\":1,\"method\":\"x\",\"params\":[[[[[[]]]]]]}",
                                            std::string("x\0x", 3)};
  for (const auto &bad : invalid) {
    login(s, p, false);
    assert(!deliver(s, 7, 6, bad));
  }
  login(s, p, false);
  assert(deliver(s, 7, 7, "{\"id\":7,\"result\":[]}")); // Ignore a late unmatched report ACK.
  login(s, p, false);
  assert(!deliver(s, 7, 2, "bad"));
  login(s, p, false);
  assert(!deliver(s, 7, 4, ""));
  login(s, p, false);
  {
    uint32_t before = s.unknown_answers();
    assert(deliver(s, 0, 7, "{\"id\":99,\"result\":[\"ok\"]}")); // unknown answer, record id 0
    assert(s.state() != XiaomiCloudSession::State::Failed);
    assert(s.unknown_answers() == before + 1 && s.unknown_id() == 99);
  }
  login(s, p, false);
  assert(deliver(s, 0, 7, ""));   // An empty answer is passed over, as stock does.
  assert(deliver(s, 0, 6, ""));
  assert(s.state() != XiaomiCloudSession::State::Failed);
  login(s, p, false);
  assert(deliver(s, 7, 7, std::string("{\"id\":7,\"result\":[]}\0", 22))); // trailing NUL
  login(s, p, false);
  assert(!deliver(s, 7, 7, std::string("\0\0", 2))); // NULs alone are no payload
  login(s, p, false);
  assert(s.tick(61002));  // Starts the overdue keepalive and next sync.
  assert(!s.tick(71002)); // Missing sync acknowledgement.
  assert(!strcmp(s.why(), "timeout: time sync not answered"));
  // Separate silent-peer timeout after a keepalive is actually transmitted.
  login(s, p, false);
  assert(s.tick(16002));
  assert(!s.tick(61002));
  assert(!strcmp(s.why(), "timeout: keepalive not acknowledged"));
  assert(s.start(0));
  assert(!s.why()); // a new session starts without a reason
  assert(!s.tick(10000));
  assert(!strcmp(s.why(), "timeout: no login answer"));
  assert(s.start(0));
  assert(!deliver(s, 65535, 1, "{\"code\":0}"));
  assert(s.start(0));
  assert(!deliver(s, p.sent.back().id, 1, "{\"code\":2}"));
  assert(s.start(0));
  assert(
      deliver(s, p.sent.back().id, 1, "{\"code\":1,\"sign_suite\":1,\"cloud_random\":\"abc\"}", 1));
  assert(!deliver(s, p.sent.back().id, 1, "{\"code\":1,\"sign_suite\":1,\"cloud_random\":\"abc\"}",
                  2));
  p.sign_ok = false;
  assert(s.start(0));
  assert(!deliver(s, p.sent.back().id, 1, "{\"code\":1,\"sign_suite\":1,\"cloud_random\":\"abc\"}",
                  1));
  p.sign_ok = true;
  p.info_ok = false;
  assert(s.start(0));
  assert(!deliver(s, p.sent.back().id, 1, "{\"code\":0}", 1));
  p.info_ok = true;
  p.send_ok = false;
  assert(!s.start(0));
  p.send_ok = true;
  p.rpc_ok = false;
  login(s, p);
  assert(deliver(s, 700, 6, "{\"id\":123,\"method\":\"x\"}"));
  assert(!s.tick(100));
  p.rpc_ok = true;
  login(s, p, false);
  unsigned before = p.calls;
  for (unsigned i = 1; i <= 64; ++i) {
    assert(deliver(s, 700, 6, "{\"id\":" + std::to_string(i) + ",\"method\":\"x\"}", 100 + i));
    assert(s.tick(100 + i));
  }
  assert(p.calls - before == 64 && s.state() == XiaomiCloudSession::State::Rotating);
  assert(!s.tick(1164));
  login(s, p, false);
  assert(deliver(s, 700, 6, "{\"id\":1,\"method\":\"x\"}", 100));
  assert(s.tick(100) && p.calls - before == 65); // recovered on new authenticated session
  // UART work remains pending while TLS processes a timely sync ACK.
  login(s, p, false);
  assert(s.tick(60004));
  Message sync{};
  Message keep2{};
  for (const auto &m : p.sent) {
    if (m.type == 4)
      sync = m;
    if (m.type == 2)
      keep2 = m;
  }
  assert(deliver(s, keep2.id, 3, "", 60005));
  p.hold = true;
  before = p.calls;
  assert(deliver(s, 700, 6, "{\"id\":501,\"method\":\"x\"}", 69000));
  uint8_t clock[16];
  xiaomi_ots_sync_request(1700000069000, clock);
  memcpy(clock + 8, clock, 8);
  assert(deliver(s, sync.id, 5, std::string((char *)clock, 16), 69001));
  assert(s.tick(71000) && p.calls == before);
  p.hold = false;
  assert(s.tick(72000) && p.calls == before + 1 && s.online());
  // Stop revokes queued work before it reaches UART.
  p.hold = true;
  assert(deliver(s, 700, 6, "{\"id\":502,\"method\":\"x\"}", 72001));
  s.stop();
  p.hold = false;
  p.job.work();
  assert(p.calls == before + 1);
  login(s, p, false);
  p.report_dirty = true;
  assert(s.tick(1102));
  auto upload = p.sent.back();
  assert(upload.body.find("properties_changed") != std::string::npos);
  unsigned acknowledgements = p.report_acks;
  assert(s.tick(5102));
  assert(p.report_acks == acknowledgements + 1 && !p.report_success);
  // Each upload that was not acknowledged doubles the wait: 2.2 s after the first.
  assert(s.tick(5102 + 2199) && p.sent.back().id == upload.id);
  assert(s.tick(5102 + 2200));
  auto retry = p.sent.back();
  assert(retry.id != upload.id);
  assert(
      deliver(s, upload.id, 7, "{\"id\":" + std::to_string(upload.id) + ",\"result\":[]}", 7303));
  assert(p.report_acks == acknowledgements + 1); // late ACK cannot commit retry batch
  assert(deliver(s, retry.id, 7, "{\"id\":" + std::to_string(retry.id) + ",\"error\":{}}", 7304));
  assert(p.report_acks == acknowledgements + 2 && !p.report_success);
  // 4.4 s after the second, a refusal counted like a silence.
  assert(s.tick(7304 + 4399) && p.sent.back().id == retry.id);
  assert(s.tick(7304 + 4400));
  upload = p.sent.back();
  assert(upload.id != retry.id);
  assert(
      deliver(s, upload.id, 7, "{\"id\":" + std::to_string(upload.id) + ",\"result\":[]}", 11705));
  assert(p.report_success && !p.report_dirty);
  // An acknowledged upload restores 1.1 s.
  p.report_dirty = true;
  assert(s.tick(11705 + 1099) && p.sent.back().id == upload.id);
  assert(s.tick(11705 + 1100) && p.sent.back().id != upload.id);
  // Never acknowledged: 2.2, 4.4, 8.8, 17.6, 35.2 s, then 60 s for good. The session stays.
  uint64_t at = 11705 + 1100;
  for (unsigned wait : {2200u, 4400u, 8800u, 17600u, 35200u, 60000u, 60000u}) {
    upload = p.sent.back();
    acknowledgements = p.report_acks;
    for (uint64_t end = at + 4000 + wait; at < end; at += 100) {
      assert(s.tick(at));
      for (auto message = p.sent.back(); message.type == 2 || message.type == 4;
           message = p.sent.back()) {
        uint8_t reply[16];
        xiaomi_ots_sync_request(1700000000000 + at, reply);
        memcpy(reply + 8, reply, 8);
        p.sent.pop_back();
        assert(deliver(s, message.id, message.type + 1,
                       message.type == 2 ? "" : std::string((char *)reply, 16), at));
      }
      assert(p.sent.back().id == upload.id);
    }
    assert(p.report_acks == acknowledgements + 1 && !p.report_success);
    assert(s.tick(at) && p.sent.back().id != upload.id && s.online());
  }
  // Run a quiet normal session through periodic metadata while acknowledging timers.
  login(s, p, false);
  size_t consumed = p.sent.size();
  unsigned periodic_info = 0;
  for (uint64_t time = 1000; time <= 1802000; time += 1000) {
    assert(s.tick(time));
    while (consumed < p.sent.size()) {
      auto message = p.sent[consumed++];
      if (message.type == 2)
        assert(deliver(s, message.id, 3, "", time));
      if (message.type == 4) {
        uint8_t sync_clock[16];
        xiaomi_ots_sync_request(1700000000000 + time, sync_clock);
        memcpy(sync_clock + 8, sync_clock, 8);
        assert(deliver(s, message.id, 5, std::string((char *)sync_clock, 16), time));
      }
      if (message.type == 6 && message.body.find("_otc.info") != std::string::npos) {
        ++periodic_info;
        assert(deliver(s, message.id, 7,
                       "{\"id\":" + std::to_string(message.id) + ",\"result\":[]}", time));
      }
    }
  }
  assert(periodic_info == 1 && s.online());
  XiaomiCloudSession invalid_identity(0, p.operations());
  assert(!invalid_identity.start(0));
  auto ops = p.operations();
  ops.sign = nullptr;
  XiaomiCloudSession missing(1, ops);
  assert(!missing.start(0));
  {
    // The backend answers a report with a record id of its own (the Dormitor unit,
    // 2026-12-10): the answer is matched by its JSON id alone, as stock does.
    login(s, p, false);
    p.report_dirty = true;
    p.report_success = false;
    assert(s.tick(1102));
    auto sent = p.sent.back();
    assert(sent.body.find("properties_changed") != std::string::npos);
    uint16_t other = sent.id == 999 ? 998 : 999;
    assert(deliver(s, other, 7, "{\"id\":" + std::to_string(sent.id) + ",\"result\":[]}", 1150));
    assert(p.report_success && s.online());
  }
  puts("Cloud session fixtures passed");
}
