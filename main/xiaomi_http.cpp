#include "xiaomi_http.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#ifdef MIOT_HOST_TEST
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
static int64_t now_us() {
  timespec value;
  clock_gettime(CLOCK_MONOTONIC, &value);
  return (int64_t)value.tv_sec * 1000000 + value.tv_nsec / 1000;
}
#else
#include <esp_timer.h>
#include <fcntl.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
static int64_t now_us() { return esp_timer_get_time(); }
#endif

XiaomiHttp::XiaomiHttp(uint32_t timeout_ms) : deadline(now_us() + (int64_t)timeout_ms * 1000) {}
XiaomiHttp::~XiaomiHttp() { close(); }
void XiaomiHttp::close() {
  if (fd >= 0)
    ::close(fd);
  fd = -1;
}
#if XIAOMI_HTTP_DIAGNOSTICS
const XiaomiHttp::Diagnostic &XiaomiHttp::diagnostic() const { return diag; }
bool XiaomiHttp::fail(const char *reason, int code) {
  diag.reason = reason;
  diag.code = code;
  return false;
}
bool XiaomiHttp::expired() const {
  bool overdue = now_us() >= deadline;
  if (overdue && !diag.reason)
    diag.reason = "deadline";
  return overdue;
}
#else
bool XiaomiHttp::expired() const { return now_us() >= deadline; }
#endif
bool XiaomiHttp::wait(bool writing) {
  int64_t remaining = deadline - now_us();
  if (remaining <= 0 || fd < 0 || fd >= FD_SETSIZE) {
#if XIAOMI_HTTP_DIAGNOSTICS
    return fail(remaining <= 0 ? "deadline" : "invalid fd");
#else
    return false;
#endif
  }
  // Allow a stalled MJSTG1 body to make progress on the existing TCP connection.
  // Connecting and parsing the headers still use the original inactivity limit.
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
  const int64_t idle_us = headers && !writing ? 15000000 : 5000000;
#else
  constexpr int64_t idle_us = 5000000;
#endif
  if (remaining > idle_us)
    remaining = idle_us;
  timeval timeout{};
  timeout.tv_sec = remaining / 1000000;
  timeout.tv_usec = remaining % 1000000;
  fd_set descriptors;
  FD_ZERO(&descriptors);
  FD_SET(fd, &descriptors);
#if XIAOMI_HTTP_DIAGNOSTICS
  int ready = select(fd + 1, writing ? nullptr : &descriptors, writing ? &descriptors : nullptr,
                     nullptr, &timeout);
  if (ready < 0)
    return fail("select error", errno);
  if (expired())
    return false;
  return ready > 0 || fail("select timeout");
#else
  return select(fd + 1, writing ? nullptr : &descriptors, writing ? &descriptors : nullptr, nullptr,
                &timeout) > 0 &&
         !expired();
#endif
}
bool XiaomiHttp::pull(uint8_t *destination, size_t length) {
  while (length) {
    if (expired())
      return false;
    if (position == available) {
      if (!wait(false))
        return false;
      int n = recv(fd, buffer, sizeof(buffer), 0);
      if (n <= 0)
#if XIAOMI_HTTP_DIAGNOSTICS
        return n == 0 ? fail("EOF") : fail("recv error", errno);
#else
        return false;
#endif
      position = 0;
      available = n;
    }
    size_t part = available - position;
    if (part > length)
      part = length;
    memcpy(destination, buffer + position, part);
    destination += part;
    position += part;
#if XIAOMI_HTTP_DIAGNOSTICS
    if (headers)
      diag.offset += part;
#endif
    length -= part;
  }
  return true;
}
bool XiaomiHttp::open(const char *url, uint32_t max_length) {
  // The caller applies xiaomi_lan_ota_url before opening. Keep this parser bounded too.
  if (fd >= 0 || !url || strlen(url) >= 256 || strncmp(url, "http://", 7))
    return false;
  const char *path = strchr(url + 7, '/');
  if (!path || path - (url + 7) >= 22 || path == url + 7)
    return false;
  char authority[22], host[22];
  memcpy(authority, url + 7, path - (url + 7));
  authority[path - (url + 7)] = 0;
  strcpy(host, authority);
  unsigned port = 80;
  if (char *colon = strchr(host, ':')) {
    *colon++ = 0;
    char *end;
    unsigned long parsed = strtoul(colon, &end, 10);
    if (!*colon || *end || !parsed || parsed > 65535)
      return false;
    port = (unsigned)parsed;
  }
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_port = htons(port);
  if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
#if XIAOMI_HTTP_NAMES
    // The release server. A LAN caller's URL has been held to its own address before.
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, nullptr, &hints, &found) || !found)
      return false;
    address.sin_addr = reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_addr;
    freeaddrinfo(found);
#else
    return false;
#endif
  }
  fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0 || fcntl(fd, F_SETFL, O_NONBLOCK) < 0)
    return false;
  int connection = connect(fd, (sockaddr *)&address, sizeof(address));
  if (connection < 0 && errno != EINPROGRESS)
    return false;
  if (!wait(true))
    return false;
  int socket_error = 0;
  socklen_t size = sizeof(socket_error);
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &size) < 0 || socket_error)
    return false;
  char request[384];
  int total = snprintf(request, sizeof(request),
                       "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, authority);
  if (total <= 0 || total >= (int)sizeof(request))
    return false;
  int sent = 0;
  while (sent < total) {
    if (!wait(true))
      return false;
    int n = send(fd, request + sent, total - sent, 0);
    if (n <= 0)
      return false;
    sent += n;
  }
  char header[2048];
  size_t count = 0;
  do {
    if (count >= sizeof(header) - 1 || !pull((uint8_t *)header + count, 1))
      return false;
    ++count;
  } while (count < 4 || memcmp(header + count - 4, "\r\n\r\n", 4));
  header[count] = 0;
  // No embedded NUL/control bytes, folded headers or ambiguous framing.
  for (size_t i = 0; i < count; ++i)
    if (!header[i] || ((unsigned char)header[i] < 32 && header[i] != '\r' && header[i] != '\n' &&
                       header[i] != '\t'))
      return false;
  char *line_end = strstr(header, "\r\n");
  if (!line_end)
    return false;
  *line_end = 0;
  if ((strncmp(header, "HTTP/1.1 200", 12) && strncmp(header, "HTTP/1.0 200", 12)) ||
      (strlen(header) > 12 && header[12] != ' '))
    return false;
  bool got_length = false;
  for (char *line = line_end + 2; *line;) {
    line_end = strstr(line, "\r\n");
    if (!line_end || *line == ' ' || *line == '\t')
      return false;
    *line_end = 0;
    char *colon = strchr(line, ':');
    if (!colon)
      return false;
    *colon++ = 0;
    while (*colon == ' ' || *colon == '\t')
      ++colon;
    if (!strcasecmp(line, "Transfer-Encoding") || !strcasecmp(line, "Content-Encoding"))
      return false;
    if (!strcasecmp(line, "Content-Length")) {
      if (got_length || *colon < '0' || *colon > '9')
        return false;
      uint64_t value = 0;
      while (*colon >= '0' && *colon <= '9') {
        value = value * 10 + (unsigned)(*colon++ - '0');
        if (value > max_length)
          return false;
      }
      while (*colon == ' ' || *colon == '\t')
        ++colon;
      if (*colon || !value)
        return false;
      content_length = (uint32_t)value;
      got_length = true;
    }
    line = line_end + 2;
    if (line[0] == '\r' && line[1] == '\n')
      break;
  }
  headers = got_length;
  return headers && !expired();
}
bool XiaomiHttp::read(uint8_t *destination, size_t length) {
  if (!headers || !destination || length > content_length - consumed || !pull(destination, length))
    return false;
  consumed += length;
  return true;
}
