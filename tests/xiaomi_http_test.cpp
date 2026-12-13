#include "xiaomi_http.h"
#include <arpa/inet.h>
#include <cassert>
#include <chrono>
#include <csignal>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

// The fixture binds only loopback and sends synthetic bytes; no purifier/cloud is contacted.
static bool fixture(const std::string &reply, bool read_body, unsigned pace_ms = 0,
                    bool slow_header = false, XiaomiHttp::Diagnostic *diag = nullptr,
                    unsigned gap_ms = 0) {
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  assert(listener >= 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(bind(listener, (sockaddr *)&address, sizeof(address)) == 0);
  assert(listen(listener, 1) == 0);
  socklen_t size = sizeof(address);
  assert(getsockname(listener, (sockaddr *)&address, &size) == 0);
  std::thread source([=] {
    int peer = accept(listener, nullptr, nullptr);
    assert(peer >= 0);
    char request[512];
    assert(recv(peer, request, sizeof(request), 0) > 0);
    if (gap_ms) {
      // Split a valid body while the same connection remains open.
      const size_t split = reply.find("\r\n\r\n") + 5;
      assert(send(peer, reply.data(), split, 0) == static_cast<ssize_t>(split));
      std::this_thread::sleep_for(std::chrono::milliseconds(gap_ms));
      send(peer, reply.data() + split, reply.size() - split, 0);
    } else if (!pace_ms) {
      send(peer, reply.data(), reply.size(), 0);
    } else {
      size_t prefix = slow_header ? 0 : reply.find("\r\n\r\n") + 4;
      if (prefix)
        send(peer, reply.data(), prefix, 0);
      for (size_t i = prefix; i < reply.size(); ++i) {
        if (send(peer, reply.data() + i, 1, 0) <= 0)
          break;
        std::this_thread::sleep_for(std::chrono::milliseconds(pace_ms));
      }
    }
    close(peer);
  });
  bool accepted;
  {
    XiaomiHttp client(gap_ms ? 20000 : (pace_ms ? 80 : 2000));
    char url[80];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u/fixture.bin", ntohs(address.sin_port));
    accepted = client.open(url, 32);
    if (accepted && read_body) {
      uint8_t body[32];
      accepted = client.read(body, client.length());
      if (accepted)
        assert(!memcmp(body, "0123456789", client.length()));
    }
    if (diag)
      *diag = client.diagnostic();
    client.close();
  }
  source.join();
  close(listener);
  return accepted;
}
int main() {
  signal(SIGPIPE, SIG_IGN);
  const std::string good = "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n0123456789";
  XiaomiHttp::Diagnostic diag;
  assert(fixture(good, true, 0, false, &diag));
  assert(!diag.reason && !diag.code && diag.offset == 10);
  assert(fixture("HTTP/1.0 200 OK\r\ncontent-length: 10\r\nX-Test: ok\r\n\r\n0123456789", true));
  assert(!fixture("HTTP/1.1 302 Found\r\nContent-Length: 10\r\n\r\n0123456789", false));
  assert(!fixture("HTTP/1.1 200 OK\r\nContent-Length: 10\r\nContent-Length: 10\r\n\r\n0123456789",
                  false));
  assert(!fixture("HTTP/1.1 200 OK\r\nContent-Length: 33\r\n\r\n", false));
  assert(!fixture("HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n", false));
  assert(!fixture("HTTP/1.1 200 OK\r\nContent-Length: 10x\r\n\r\n", false));
  assert(!fixture("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n", false));
  assert(!fixture(
      "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: 10\r\n\r\n0123456789", false));
  assert(!fixture("HTTP/1.1 200 OK\r\n Content-Length: 10\r\n\r\n0123456789", false));
  assert(!fixture("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n012", true, 0, false, &diag));
  assert(diag.reason && !strcmp(diag.reason, "EOF") && !diag.code && diag.offset == 3);
  auto start = std::chrono::steady_clock::now();
  assert(!fixture(good, true, 20, false, &diag));
  assert(diag.reason && !strcmp(diag.reason, "deadline") && diag.offset < 10);
  assert(!fixture(good, true, 20, true, &diag));
  assert(diag.reason && !strcmp(diag.reason, "deadline") && !diag.offset);
  assert(std::chrono::steady_clock::now() - start < std::chrono::seconds(2));
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  assert(fixture(good, true, 0, false, &diag, 5500));
  assert(!diag.reason && !diag.code && diag.offset == 10);
  puts("MJSTG1 OTA: accepted the full body after a 5.5 second gap on one connection");
#endif
  puts("Xiaomi HTTP framing/deadline tests passed (loopback fixture only)");
}
