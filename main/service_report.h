#pragma once
#ifdef __cplusplus
extern "C" {
#endif
#include "service_plan.h"
/* Logs the service plan of docs/SERVICE_LIFECYCLE.md and what runs, when either changes. */
void service_plan_report(const device_facts_t *facts, const device_events_t *events,
                         const service_plan_t *plan, uint32_t running);
/* Every 30 s in a diagnostic build: the stack high-water mark of the firmware's tasks. */
void service_stacks_report(void);
/* In a diagnostic build: around each step of the Cloud's TLS handshake, the free heap and the
 * largest free block; at its end one line with the least of each (docs/SERVICE_LIFECYCLE.md,
 * "Measuring TLS"). Nothing in a release image. */
void service_tls_sample(void);
void service_tls_report(int outcome);
/* In a diagnostic build: at each commissioning event (0 a PASE or CASE session established,
 * 1 commissioning complete, 2 fail-safe expired), the least free heap and largest free block
 * since the last one, sampled every 10 ms; between them a line at each new low of the largest
 * block. The CASE line covers Sigma1 to Sigma3, Sigma2 included. Nothing in a release image. */
void service_commissioning_report(int phase);
/* Starts the 10 ms sampler (diagnostic build; once). */
void service_heap_watch_start(void);
#ifdef __cplusplus
}
#endif
