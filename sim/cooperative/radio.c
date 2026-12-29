/* A host build of the unified MIIO path. Only the UART driver and clock
 * are simulated. No source data goes through the ordinary property cache. */
#include "mcu_link.h"
#include "miot_uart_ext.h"

#include <assert.h>
#include <string.h>

static char reply[MIOT_LINE_MAX + 2];

static bool transmit(void *ctx, const char *bytes, size_t count) {
  (void)ctx;
  assert(!reply[0] && count < sizeof reply && bytes[count - 1] == '\r');
  memcpy(reply, bytes, count);
  reply[count] = 0;
  return true;
}

void radio_start(bool pro) {
  purifier_id = pro ? PURIFIER_ID_VB4 : PURIFIER_ID_MB3;
  miot_uart_test_io(transmit, NULL);
  assert(mcu_link_init() && mcu_link_start());
}

const char *radio_receive(const char *line, uint32_t now) {
  reply[0] = 0;
  miot_uart_test_tick(now);
  miot_uart_test_feed(line, now);
  return reply;
}

int radio_local(void) {
  purifier_snapshot_t sample;
  mcu_link_snapshot(&sample);
  for (uint16_t piid = 50; piid <= 59; ++piid)
    assert(!miot_uart_cached(91, piid, &(miot_cache_entry_t){0}));
  return sample.pm25.valid ? (int)sample.pm25.value : -1;
}

void radio_request_services(void) {
  miot_property_t diagnostics = {.siid = 91, .piid = 40};
  assert(miot_uart_ext_request(MIOT_GET, &diagnostics, 1, 1));
  miot_uart_ext_identify(8);
  miot_uart_ext_pairing(NULL, NULL, 10);
}

bool radio_diagnostics_received(void) {
  miot_ext_result_t result;
  return miot_uart_ext_take_result(&result) && result.tag == 1 && result.outcome == MIOT_DONE &&
         result.code == 0;
}
