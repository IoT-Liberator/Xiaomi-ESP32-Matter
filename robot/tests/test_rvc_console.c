// Exercise the real completion callback with a deterministic clock and captured J1.
#include "robot_link.c"
#include <assert.h>
#include <stdarg.h>

static unsigned writes;
static char line[256];
int esp_rom_printf(const char *format, ...) {
  va_list args;
  va_start(args, format);
  int n = vsnprintf(line, sizeof(line), format, args);
  va_end(args);
  assert(n >= 0 && (size_t)n < sizeof(line));
  ++writes;
  return n;
}

static void check(miot_operation_t op, miot_outcome_t outcome, const int32_t *status,
                  const char *prefix, const char *message) {
  miot_request_t req = {.operation = op,
                        .count = 1,
                        .properties = {{.siid = 2, .piid = 4, .value = "private-value"}}};
  writes = 0;
  complete(NULL, &req, outcome, status);
  if (!prefix) {
    assert(!writes);
    return;
  }
  assert(writes == 1);
  char expected[sizeof(line)];
  snprintf(expected, sizeof(expected), "%s (1234) rvc: MCU request 2.4 operation %d %s\033[0m\n",
           prefix, op, message);
  assert(!strcmp(line, expected));
}

int main(void) {
  const int32_t ok = 0, rejected = -4003;
  check(MIOT_GET, MIOT_DONE, &ok, NULL, NULL);
  check(MIOT_SET, MIOT_DONE, &ok, "\033[0;32mI", "completed");
  check(MIOT_ACTION, MIOT_DONE, &ok, "\033[0;32mI", "completed");
  for (int op = MIOT_GET; op <= MIOT_ACTION; ++op) {
    check(op, MIOT_CANCELLED, NULL, "D", "cancelled");
    check(op, MIOT_REJECTED, &rejected, "\033[0;33mW", "rejected, status -4003");
    check(op, MIOT_EXPIRED, NULL, "\033[0;33mW", "expired");
    check(op, MIOT_IO_ERROR, NULL, "\033[0;31mE", "I/O error");
  }
  puts("PASS J1 console: 15 MIoT completion cases, ESP-IDF levels, colors and line endings");
}
