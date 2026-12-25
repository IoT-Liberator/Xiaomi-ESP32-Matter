#pragma once
#include <cstddef>
#include <cstdint>
// The host fixture exercises the robot diagnostics. Keep the 3H image unchanged.
#if defined(MIOT_HOST_TEST) || (defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1)
#define XIAOMI_HTTP_DIAGNOSTICS 1
#else
#define XIAOMI_HTTP_DIAGNOSTICS 0
#endif
/* The purifiers also fetch from the release server, by its name. */
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
#define XIAOMI_HTTP_NAMES 0
#else
#define XIAOMI_HTTP_NAMES 1
#endif
/* Minimal pull reader for the authenticated LAN updater and signed files. No TLS, redirects,
 * transfer/content decoding or persistent connections. One absolute job deadline. */
class XiaomiHttp {
public:
  explicit XiaomiHttp(uint32_t timeout_ms = 300000);
  ~XiaomiHttp();
  void close();
  bool open(const char *url, uint32_t max_length);
  bool read(uint8_t *destination, size_t length);
  uint32_t length() const { return content_length; }
  bool expired() const;
#if XIAOMI_HTTP_DIAGNOSTICS
  struct Diagnostic {
    const char *reason = nullptr;
    int code = 0;
    uint32_t offset = 0; // Body bytes copied, including an incomplete read.
  };
  const Diagnostic &diagnostic() const { return diag; }
#endif

private:
#if XIAOMI_HTTP_DIAGNOSTICS
  mutable Diagnostic diag;
  bool fail(const char *reason, int code = 0);
#endif
  int fd = -1;
  int64_t deadline;
  uint8_t buffer[2048];
  size_t position = 0, available = 0;
  uint32_t content_length = 0, consumed = 0;
  bool headers = false;
  bool wait(bool writing);
  bool pull(uint8_t *destination, size_t length);
};
