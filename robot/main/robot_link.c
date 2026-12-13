#include "robot_link.h"
#include "rvc_spec.h"

#include "miot_uart.h"
#include "rvc_console.h"
#if RVC_XIAOMI_CLOUD
#include "xiaomi_cloud_rvc.h"
#include "xiaomi_services.h"
#endif

#include <stdio.h>
#include <string.h>

/* Owned by the caller under the CHIP stack lock. A ticket without a next step
 * tracks the start ACTION itself so Stop can still withdraw it before get_down. */
static uint32_t ticket;
static rvc_req_t next_step;
/* Keep Stop effective after consuming a successful Start result, until the
 * MCU reports its state again or the operator supersedes this request. */
static bool start_acknowledged;
static uint32_t status_at_ack_ms;

/* Every property rvc_model reads, in the order of rvc_miot_t. */
static const rvc_prop_id_t owned[] = {{2, 1}, {2, 2}, {2, 4}, {2, 5},
                                      {2, 6}, {3, 1}, {3, 2}, {16, 1}};

/* The RVC projection uses eight fields. The UART accepts the additional
 * reports defined by the robot profile without publishing raw event text. */
static bool validate(void *context, const miot_property_t *p) {
  (void)context;
  return rvc_spec_report(p);
}

static bool request(void *context, miot_operation_t op, const miot_property_t *p) {
  (void)context;
  return rvc_spec_request(op, p);
}

static bool event(void *context, uint16_t siid, uint16_t eiid, const miot_property_t *arguments,
                  size_t count) {
  (void)context;
  if (!rvc_spec_event(siid, eiid, arguments, count))
    return false;
#if RVC_XIAOMI_CLOUD
  // Only the argument-free redraw notification. Maps, history and logs stay local.
  if (!count)
    xiaomi_cloud_rvc_event(siid, eiid);
#endif
  return true;
}

static void complete(void *context, const miot_request_t *request, miot_outcome_t outcome,
                     const int32_t *status) {
  (void)context;
  const unsigned service = request->properties[0].siid;
  const unsigned item = request->properties[0].piid;
  switch (outcome) {
  case MIOT_DONE:
    if (request->operation != MIOT_GET)
      RVC_LOG(I, "MCU request %u.%u operation %d completed", service, item, request->operation);
    break;
  case MIOT_CANCELLED:
    RVC_LOG(D, "MCU request %u.%u operation %d cancelled", service, item, request->operation);
    break;
  case MIOT_EXPIRED:
    RVC_LOG(W, "MCU request %u.%u operation %d expired", service, item, request->operation);
    break;
  case MIOT_REJECTED:
    RVC_LOG(W, "MCU request %u.%u operation %d rejected, status %ld", service, item,
            request->operation, status ? (long)status[0] : 0L);
    break;
  case MIOT_IO_ERROR:
    RVC_LOG(E, "MCU request %u.%u operation %d I/O error", service, item, request->operation);
    break;
  }
}

/* After a lost line the engine waits for a fresh read: the status (2.1) answered is enough. */
static bool recovery_ready(void *context, const miot_request_t *request, const int32_t *status) {
  (void)context;
  if (!status || request->operation != MIOT_GET)
    return false;
  for (size_t i = 0; i < request->count; ++i)
    if (request->properties[i].siid == 2 && request->properties[i].piid == 1 && status[i] == 0)
      return true;
  return false;
}

bool robot_link_init(void) {
  start_acknowledged = false;
  ticket = 0;
  next_step = (rvc_req_t){0};
  const miot_callbacks_t callbacks = {.validate = validate,
                                      .validate_request = request,
                                      .event = event,
                                      .complete = complete,
                                      .recovery_ready = recovery_ready};
  return miot_uart_init(&callbacks);
}

bool robot_link_start(void) {
  /* The 3H AQI heartbeat writes 13.9, which is not an MJSTG1 property. */
  return miot_uart_start();
}

void robot_link_snapshot(rvc_miot_t *out) {
  enum { N = sizeof owned / sizeof owned[0] };
  miot_cache_entry_t values[N];
  memset(values, 0, sizeof values);
  for (size_t i = 0; i < N; ++i) {
    values[i].property.siid = owned[i].siid;
    values[i].property.piid = owned[i].piid;
  }
  uint32_t reference_ms;
  bool link_ok;
  miot_uart_snapshot(values, N, &reference_ms, &link_ok);
  memset(out, 0, sizeof *out);
  out->status_updated_ms = values[0].updated_ms;
  for (size_t i = 0; i < N; ++i)
    if (values[i].property.value[0])
      (void)rvc_miot_apply(out, owned[i].siid, owned[i].piid, values[i].property.value);
}

bool robot_link_poll(unsigned pass) {
  const rvc_prop_id_t *ids;
  size_t count = rvc_poll_batch(pass, &ids);
  miot_property_t reads[MIOT_BATCH_MAX];
  if (count > MIOT_BATCH_MAX)
    count = MIOT_BATCH_MAX;
  memset(reads, 0, sizeof reads);
  for (size_t i = 0; i < count; ++i) {
    reads[i].siid = ids[i].siid;
    reads[i].piid = ids[i].piid;
  }
  return miot_uart_request(MIOT_GET, reads, count);
}

static bool submit(const rvc_req_t *r, bool track) {
  miot_property_t p = {.siid = r->siid, .piid = r->id};
  miot_operation_t op = r->kind == RVC_REQ_SET ? MIOT_SET : MIOT_ACTION;
  if (op == MIOT_SET)
    snprintf(p.value, sizeof p.value, "%u", r->value);
  if (!track)
    return miot_uart_request(op, &p, 1);
  ticket = miot_uart_request_tracked(op, &p, 1);
  return ticket != 0;
}

void robot_link_advance(const rvc_miot_t *snapshot) {
  miot_tracked_result_t result;
  if (ticket && miot_uart_take_result(ticket, &result)) {
    ticket = 0;
    rvc_req_t next = next_step;
    next_step = (rvc_req_t){0};
    if (result.outcome == MIOT_DONE && result.status[0] == 0) {
      if (next.kind == RVC_REQ_NONE) {
        start_acknowledged = true;
        status_at_ack_ms = snapshot->status_updated_ms;
      } else if (!submit(&next, true))
        RVC_LOG(W, "MCU request %u.%u not queued", next.siid, next.id);
    }
  }
  /* Idle or charging may still describe the state before Start. In all other
   * observed states, the normal planner already knows how to handle Stop. */
  if ((snapshot->have & RVC_HAVE_STATUS) && (snapshot->status_updated_ms != status_at_ack_ms ||
                                             (snapshot->status != 1 && snapshot->status != 5)))
    start_acknowledged = false;
}

uint8_t robot_link_run_mode(const rvc_view_t *view, uint8_t selected) {
  /* ModeBase acknowledges a change to the current mode without invoking our
   * delegate. Restoring stale Idle here would silently drop a user's Stop. */
  if ((ticket || start_acknowledged) &&
      (view->op_state == RVC_OP_STOPPED || view->op_state == RVC_OP_CHARGING ||
       view->op_state == RVC_OP_DOCKED))
    return selected;
  return view->run_mode;
}

bool robot_link_send(const rvc_plan_t *plan) {
  const rvc_req_t *first = &plan->req[0];
  bool movement = plan->count && first->kind == RVC_REQ_ACTION &&
                  (first->siid == RVC_SIID_CLEANER || first->siid == RVC_SIID_CHARGE);
  if (plan->stop_pending || plan->count == 2 || movement) {
    if (ticket) {
      bool dispatched = miot_uart_cancel_tracked(ticket);
      start_acknowledged = next_step.kind == RVC_REQ_NONE && dispatched;
      ticket = 0;
      next_step = (rvc_req_t){0};
    }
    if (plan->stop_pending && start_acknowledged) {
      const rvc_req_t stop = {RVC_REQ_ACTION, RVC_SIID_CLEANER, 2, 0};
      if (!submit(&stop, false))
        return false;
    }
    start_acknowledged = false;
  }
  if (!plan->count)
    return true;
  if (plan->count == 1)
    return submit(first, false);
  if (!submit(first, true))
    return false;
  next_step = plan->req[1];
  return true;
}

const char *robot_link_network_state(bool connected, bool provisioned) {
#if RVC_XIAOMI_CLOUD
  if (connected && xiaomi_cloud_online())
    return "cloud";
#endif
  return connected ? "local" : provisioned ? "offline" : "unprov";
}

bool robot_link_set_network(const char *state) { return miot_uart_set_network(state); }
bool robot_link_desynchronized(void) { return miot_uart_desynchronized(); }
miot_lifecycle_action_t robot_link_take_lifecycle(void) { return miot_uart_take_lifecycle(); }
void robot_link_lifecycle_finished(void) { miot_uart_lifecycle_finished(); }
