#include "air_session.h"
#include "air_sources.h"

typedef enum {
  WAIT_CAPS,
  LOCAL_ONLY,
  PROBE,
  DISCOVER,
  OPENING,
  CONFIRM,
  READY,
  LOST,
  EXHAUSTED
} phase_t;
static struct {
  phase_t phase;
  uint32_t session, transaction;
  uint8_t pending;
  bool enabled, requested, sent_policy, policy_queued;
  bool display;
  uint8_t action, slot;
  uint16_t selected;
} link;

bool air_reprobe_needed(void) { return link.phase == LOST; }

void air_cancel_commands(void) {
  link.display = false;
  // An accepted opt-out is final, even across a lost enable ACK or a link
  // restart before the MCU polls. Only an unsent opt-in needs authority.
  if (link.policy_queued && link.requested) {
    link.requested = link.pending == AIR_POLICY ? link.sent_policy : link.enabled;
    link.policy_queued = false;
  }
}

void air_restart(void) {
  air_cancel_commands();
  link.phase = WAIT_CAPS;
  link.pending = 0;
  link.display = link.enabled = false;
  air_sources_reopen();
}

void air_negotiate(uint32_t caps) {
  if (!(caps & 256)) {
    air_restart();
    link.phase = LOCAL_ONLY;
    link.requested = false;
  } else if (link.phase == WAIT_CAPS || link.phase == LOCAL_ONLY) {
    link.phase = PROBE;
  }
}

air_mode_t air_mode(void) {
  if (link.phase == LOCAL_ONLY)
    return AIR_LOCAL_ONLY;
  return link.phase == READY ? AIR_COOPERATIVE : AIR_PENDING;
}
bool air_enabled(void) { return link.phase == READY && link.enabled; }

bool air_participate(bool enabled) {
  if (enabled && link.phase != READY)
    return false;
  link.requested = enabled;
  link.policy_queued = enabled;
  return true;
}

bool air_present(uint8_t action, uint8_t slot) {
  if (link.phase != READY || action > 3 || (link.display && action) ||
      (action == 3 && !air_registered(slot, &link.selected)))
    return false;
  link.display = true;
  link.action = action;
  link.slot = slot;
  return true;
}

static void replace_session(uint32_t previous) {
  if (previous > link.session)
    link.session = previous;
  link.display = link.enabled = false;
  air_sources_reopen();
  if (link.session == UINT32_MAX) {
    link.phase = EXHAUSTED;
    return;
  }
  ++link.session;
  link.transaction = 0;
  link.phase = OPENING;
}

static bool next_write(air_packet_t *p, uint32_t now) {
  if (!link.requested && link.enabled) {
    air_command(p, AIR_POLICY, 0, 0);
    return true;
  }
  if (air_remove_next(p))
    return true;
  if (link.display) {
    uint16_t id = 0;
    link.display = false;
    if (link.action != 3 || (air_registered(link.slot, &id) && id == link.selected)) {
      air_command(p, AIR_DISPLAY, link.action, id);
      return true;
    }
  }
  if (air_register_next(p))
    return true;
  if (link.requested && !link.enabled && !air_initial_pending()) {
    air_command(p, AIR_POLICY, 1, 0);
    return true;
  }
  return air_observe_next(p, now);
}

bool air_next(uint32_t now, char *line, size_t capacity) {
  if (link.pending || capacity < AIR_LINE)
    return false;
  air_sources_expire(now);
  if (link.phase == READY && (link.transaction == UINT32_MAX || air_sources_exhausted()))
    replace_session(link.session);
  air_packet_t packet = {0};
  switch (link.phase) {
  case PROBE:
    packet.property = AIR_PROBE;
    break;
  case DISCOVER:
  case CONFIRM:
    packet.property = AIR_STATUS;
    break;
  case OPENING:
    air_command(&packet, AIR_CONTROL, AIR_OPEN, 0);
    break;
  case READY:
    if (!next_write(&packet, now))
      return false;
    break;
  default:
    return false;
  }
  if (packet.size)
    ++link.transaction;
  if (packet.property == AIR_POLICY) {
    link.sent_policy = packet.bytes[8];
    link.policy_queued = false;
  }
  link.pending = packet.property;
  return air_encode(&packet, link.session, link.transaction, line, capacity);
}

// No blind retransmit. A lost ACK can mean that the MCU has already applied the
// operation. A missing commit starts a clean session and never repeats a presentation.
void air_timeout(void) {
  if (!link.pending)
    return;
  if (link.pending == AIR_PROBE || link.phase == DISCOVER)
    air_negotiate(0);
  else if (link.pending == AIR_STATUS)
    link.phase = LOST;
  else
    link.phase = CONFIRM;
  link.pending = 0;
}

bool air_result(const char *line) {
  air_page_t page;
  int status;
  uint8_t property = link.pending;
  if (!property || !air_decode(line, property, &status, &page))
    return false;
  if (property == AIR_PROBE) {
    if (status)
      air_negotiate(0);
    else
      link.phase = DISCOVER;
  } else if (status) {
    if (link.phase == DISCOVER)
      air_negotiate(0);
    else if (property == AIR_STATUS || status == -4004)
      link.phase = LOST;
    else
      link.phase = CONFIRM;
  } else if (property == AIR_STATUS) {
    if (link.phase == DISCOVER || !page.open || page.session != link.session ||
        page.transaction != link.transaction) {
      if (link.phase == CONFIRM && page.session < link.session && page.session)
        return false;
      replace_session(page.session);
    } else {
      link.phase = READY;
      link.enabled = page.enabled;
    }
  } else if (link.phase == OPENING) {
    link.phase = CONFIRM;
  } else if (property == AIR_POLICY) {
    link.enabled = link.sent_policy;
  }
  link.pending = 0;
  return true;
}
