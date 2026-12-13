#pragma once
/* What the unit knows about itself, gathered in one place for service_plan()
 * (docs/SERVICE_LIFECYCLE.md). The port reads the sources the firmware already has: the Wi-Fi
 * broker's committed state, the Xiaomi enrollment, Matter's fabric table, the boot health record,
 * the station and the clock. device_state_collect() only puts their answers together, so that a
 * source that cannot answer is counted as "no" the same way everywhere. */
#include "service_plan.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  uint64_t account_uid;
  bool cloud_enabled;
  bool lan_token_present;
} device_enrollment_t;

typedef struct {
  bool (*wifi_configured)(void);
  /* False when the enrollment cannot be read (not published yet): no account, no token. */
  bool (*enrollment)(device_enrollment_t *out);
  bool (*fabric)(void);
  bool (*trial)(void);
  bool (*addressed)(void);
  bool (*time_valid)(void);
  bool (*matter_window)(void);
  bool (*sntp_synced)(void);
  bool (*rules_active)(void);
  bool (*timezone_known)(void);
  uint32_t (*addressed_s)(void); /* 0 without an address */
  bool (*fail_safe)(void);       /* a commissioning fail-safe is armed */
} device_state_port_t;

void device_state_collect(const device_state_port_t *port, device_facts_t *facts,
                          device_events_t *events);

/* The firmware's port (main/device_state_port.cpp); not in host builds. */
const device_state_port_t *device_state_port(void);

#ifdef __cplusplus
}
#endif
