#include "device_state.h"

#include <string.h>

static bool ask(bool (*source)(void)) { return source && source(); }

void device_state_collect(const device_state_port_t *port, device_facts_t *facts,
                          device_events_t *events) {
  device_enrollment_t enrollment;
  memset(facts, 0, sizeof *facts);
  memset(events, 0, sizeof *events);
  memset(&enrollment, 0, sizeof enrollment);
  if (!port)
    return;
  facts->wifi_configured = ask(port->wifi_configured);
  if (port->enrollment && port->enrollment(&enrollment)) {
    /* An account is bound when the Cloud has a user for it and is switched on. */
    facts->xiaomi_account = enrollment.account_uid != 0 && enrollment.cloud_enabled;
    facts->lan_token = enrollment.lan_token_present;
  }
  facts->fabric = ask(port->fabric);
  facts->trial = ask(port->trial);
  events->addressed = ask(port->addressed);
  events->time_valid = ask(port->time_valid);
  events->matter_window = ask(port->matter_window);
  events->sntp_synced = ask(port->sntp_synced);
  events->rules_active = ask(port->rules_active);
  events->timezone_known = ask(port->timezone_known);
  /* Asked on every pass, also without an address: the port resets the age only when
   * it sees the station unaddressed, so skipping the call would let an outage count. */
  uint32_t addressed_s = port->addressed_s ? port->addressed_s() : 0;
  events->addressed_s = events->addressed ? addressed_s : 0;
  events->fail_safe = ask(port->fail_safe);
}
