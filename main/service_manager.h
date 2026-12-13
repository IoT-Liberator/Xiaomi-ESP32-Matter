#pragma once
/* The only caller of the services' start and stop (docs/SERVICE_LIFECYCLE.md, step 3). It runs
 * what service_plan() requires and stops what it no longer does; the MCU link, Matter and
 * Bluetooth LE are decided at the start and are not managed here. */
#include "service_plan.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  bool (*start)(void);   /* false: not started; tried again after SERVICE_RETRY_S */
  void (*stop)(void);    /* asks; the service may take a moment to stop */
  bool (*running)(void); /* until a stop has finished */
} service_ops_t;

#define SERVICE_RETRY_S 5u

typedef struct {
  service_ops_t ops[SERVICE_COUNT]; /* a service without start is not managed */
  uint32_t retry_at[SERVICE_COUNT];
  uint32_t failed; /* SERVICE_BIT()s whose last start failed */
} service_manager_t;

/* One turn: stops first, so that a start finds the memory the stop gave back, then starts.
 * Returns the managed services running after the turn. */
uint32_t service_manager_apply(service_manager_t *manager, uint32_t required, uint32_t now_s);

/* The firmware's turn (main/service_manager_port.c): the state, the plan, the services. Main
 * loop, once a second, once Matter has started. */
void service_manager_tick(void);

#ifdef __cplusplus
}
#endif
