/* Connection ownership and the vendor session (main/ble_router.h), with a synthetic
 * authentication provider (the real one is tested in tests/xiaomi_ble_session_test.c). */
#include "ble_router.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The synthetic provider: the first byte of a write is the verdict it asks for; flags make it
 * answer for another connection or generation, as a stale or replayed completion would. */
static struct {
  unsigned writes, closed;
  uint32_t closed_generation;
  uint8_t last_channel;
  size_t last_length;
  bool wrong_conn, wrong_generation;
  ble_router_t *router_to_revoke;
} synthetic;

static xiaomi_ble_auth_result_t synthetic_write(void *context, uint16_t conn, uint32_t generation,
                                                uint8_t channel, const uint8_t *data,
                                                size_t length) {
  xiaomi_ble_auth_result_t result = {(xiaomi_ble_auth_verdict_t)data[0], conn, generation};
  assert(context == &synthetic);
  synthetic.writes++;
  synthetic.last_channel = channel;
  synthetic.last_length = length;
  if (synthetic.wrong_conn)
    result.conn = (uint16_t)(conn + 1u);
  if (synthetic.wrong_generation)
    result.generation = generation - 1u;
  if (synthetic.router_to_revoke != NULL)
    ble_router_revoke_vendor(synthetic.router_to_revoke);
  return result;
}

static void synthetic_closed(void *context, uint32_t generation) {
  assert(context == &synthetic);
  synthetic.closed++;
  synthetic.closed_generation = generation;
}

static const xiaomi_ble_auth_provider_t provider = {synthetic_write, synthetic_closed, &synthetic};

static const uint8_t refuse[] = {XIAOMI_BLE_AUTH_REFUSED};
static const uint8_t pending[] = {XIAOMI_BLE_AUTH_PENDING, 1, 2};
static const uint8_t registered[] = {XIAOMI_BLE_AUTH_REGISTERED};
static const uint8_t logged_in[] = {XIAOMI_BLE_AUTH_LOGGED_IN};
static const uint8_t failed[] = {XIAOMI_BLE_AUTH_FAILED};
static const uint8_t unhandled[] = {XIAOMI_BLE_AUTH_UNHANDLED};

static void ownership(void) {
  ble_router_t r;
  ble_router_init(&r, &provider);
  assert(ble_router_owner(&r, 1) == BLE_OWNER_NONE);
  assert(ble_router_count(&r, BLE_OWNER_MATTER) == 0);
  assert(!ble_router_connected(&r, BLE_ROUTER_NO_CONNECTION, BLE_OWNER_MATTER, 0));
  assert(!ble_router_connected(&r, 1, BLE_OWNER_NONE, 0));
  assert(ble_router_connected(&r, 1, BLE_OWNER_MATTER, 0));
  assert(ble_router_connected(&r, 2, BLE_OWNER_VENDOR, 10));
  assert(ble_router_owner(&r, 1) == BLE_OWNER_MATTER &&
         ble_router_owner(&r, 2) == BLE_OWNER_VENDOR);
  assert(ble_router_count(&r, BLE_OWNER_MATTER) == 1 &&
         ble_router_count(&r, BLE_OWNER_VENDOR) == 1);
  /* One vendor connection only. */
  assert(!ble_router_connected(&r, 3, BLE_OWNER_VENDOR, 20));
  assert(ble_router_owner(&r, 3) == BLE_OWNER_NONE && r.vendor_conn == 2);

  /* An attribute of one stack is never reached over a connection of the other. */
  assert(ble_router_admits(&r, 1, BLE_OWNER_MATTER, 0));
  assert(ble_router_admits(&r, 2, BLE_OWNER_VENDOR, 0));
  assert(r.refused == 0);
  assert(!ble_router_admits(&r, 1, BLE_OWNER_VENDOR, 0));
  assert(!ble_router_admits(&r, 2, BLE_OWNER_MATTER, 0));
  assert(r.refused == 2);
  /* A connection the table does not know is not the vendor's: Matter's attributes stay
   * reachable, as without this module; the vendor's do not. So does a local read. */
  assert(ble_router_admits(&r, 9, BLE_OWNER_MATTER, 0));
  assert(ble_router_admits(&r, BLE_ROUTER_NO_CONNECTION, BLE_OWNER_MATTER, 0));
  assert(!ble_router_admits(&r, 9, BLE_OWNER_VENDOR, 0));
  assert(!ble_router_admits(&r, BLE_ROUTER_NO_CONNECTION, BLE_OWNER_VENDOR, 0));
  assert(!ble_router_admits(&r, 1, BLE_OWNER_NONE, 0));

  assert(ble_router_disconnected(&r, 1) == BLE_OWNER_MATTER);
  assert(ble_router_disconnected(&r, 1) == BLE_OWNER_NONE);
  assert(ble_router_disconnected(&r, BLE_ROUTER_NO_CONNECTION) == BLE_OWNER_NONE);
  assert(ble_router_count(&r, BLE_OWNER_MATTER) == 0 &&
         ble_router_count(&r, BLE_OWNER_VENDOR) == 1);
  /* A handle the host reuses replaces its stale entry, whoever owned it. */
  assert(ble_router_connected(&r, 2, BLE_OWNER_MATTER, 30));
  assert(ble_router_owner(&r, 2) == BLE_OWNER_MATTER && r.vendor_conn == BLE_ROUTER_NO_CONNECTION);
  /* The table has one entry per connection of the host and no more. */
  assert(ble_router_connected(&r, 4, BLE_OWNER_MATTER, 30));
  assert(ble_router_connected(&r, 5, BLE_OWNER_MATTER, 30));
  assert(!ble_router_connected(&r, 6, BLE_OWNER_MATTER, 30));
  assert(!ble_router_connected(&r, 7, BLE_OWNER_VENDOR, 30));
  assert(r.vendor_conn == BLE_ROUTER_NO_CONNECTION && !r.session_open);
  /* The refusal counter stops at its maximum. */
  r.refused = UINT16_MAX;
  assert(!ble_router_admits(&r, 9, BLE_OWNER_VENDOR, 0) && r.refused == UINT16_MAX);
}

static void session(void) {
  ble_router_t r;
  memset(&synthetic, 0, sizeof(synthetic));
  ble_router_init(&r, &provider);

  /* No session: nothing is written, subscribed or notified. */
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_NOT_OWNER);
  assert(ble_router_vendor_write(&r, BLE_ROUTER_NO_CONNECTION, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_NOT_OWNER);
  ble_router_subscribed(&r, BLE_ROUTER_NO_CONNECTION, XIAOMI_BLE_CH_TOKEN, true);
  assert(r.subscribed == 0 && synthetic.writes == 0);

  assert(ble_router_connected(&r, 1, BLE_OWNER_MATTER, 0));
  assert(ble_router_connected(&r, 2, BLE_OWNER_VENDOR, 1234));
  uint32_t first = r.generation;
  assert(r.vendor_connected_ms == 1234 && r.session_open && !r.authorised);

  /* A Matter connection is never handed to the vendor's provider. */
  assert(ble_router_vendor_write(&r, 1, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_NOT_OWNER);
  assert(synthetic.writes == 0 && !r.authorised);
  ble_router_subscribed(&r, 1, XIAOMI_BLE_CH_TOKEN, true);
  assert(r.subscribed == 0);

  /* Bounds, before the provider sees anything. */
  uint8_t big[XIAOMI_BLE_WRITE_MAX + 1] = {XIAOMI_BLE_AUTH_REGISTERED};
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_VERSION, registered, 1) ==
         XIAOMI_BLE_WRITE_BAD_CHANNEL);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_PRODUCT, registered, 1) ==
         XIAOMI_BLE_WRITE_BAD_CHANNEL);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CHANNELS, registered, 1) ==
         XIAOMI_BLE_WRITE_BAD_CHANNEL);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, big, sizeof(big)) ==
         XIAOMI_BLE_WRITE_BAD_LENGTH);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, big, 0) == XIAOMI_BLE_WRITE_BAD_LENGTH);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, NULL, 1) ==
         XIAOMI_BLE_WRITE_BAD_LENGTH);
  assert(synthetic.writes == 0 && r.refused == 9);

  /* Subscriptions per channel, and what may be notified. */
  ble_router_subscribed(&r, 2, XIAOMI_BLE_CH_TOKEN, true);
  ble_router_subscribed(&r, 2, XIAOMI_BLE_CHANNELS, true);
  assert(ble_router_can_notify(&r, 2, first, XIAOMI_BLE_CH_TOKEN));
  assert(!ble_router_can_notify(&r, 2, first, XIAOMI_BLE_CH_CONTROL));
  assert(!ble_router_can_notify(&r, 2, first, XIAOMI_BLE_CHANNELS));
  assert(!ble_router_can_notify(&r, 1, first, XIAOMI_BLE_CH_TOKEN));
  assert(!ble_router_can_notify(&r, 2, first - 1u, XIAOMI_BLE_CH_TOKEN));
  ble_router_subscribed(&r, 2, XIAOMI_BLE_CH_TOKEN, false);
  assert(!ble_router_can_notify(&r, 2, first, XIAOMI_BLE_CH_TOKEN));
  ble_router_subscribed(&r, 2, XIAOMI_BLE_CH_CONTROL, true);

  /* The exchange: refused and pending writes do not authorise. */
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, refuse, 1) == XIAOMI_BLE_WRITE_REFUSED);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_CONTROL, pending, 3) ==
         XIAOMI_BLE_WRITE_ACCEPTED);
  assert(synthetic.writes == 2 && synthetic.last_channel == XIAOMI_BLE_CH_CONTROL);
  assert(synthetic.last_length == 3 && !r.authorised);
  /* A value the provider invents is not a verdict. */
  const uint8_t invented[] = {0x7f};
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, invented, 1) ==
         XIAOMI_BLE_WRITE_REFUSED);
  /* A completion for another connection or generation is a replay: no authorisation. */
  synthetic.wrong_conn = true;
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_REFUSED);
  synthetic.wrong_conn = false;
  synthetic.wrong_generation = true;
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, logged_in, 1) ==
         XIAOMI_BLE_WRITE_REFUSED);
  synthetic.wrong_generation = false;
  assert(!r.authorised);
  /* A completion that arrives after the session was revoked during the exchange. */
  synthetic.router_to_revoke = &r;
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_REFUSED);
  synthetic.router_to_revoke = NULL;
  assert(!r.authorised && !r.session_open && synthetic.closed == 1);
  assert(synthetic.closed_generation == first && r.generation != first);
  /* Revoked: the link is still up and still the vendor's, but nothing is taken or sent. */
  unsigned writes = synthetic.writes;
  assert(r.vendor_conn == 2 && ble_router_count(&r, BLE_OWNER_VENDOR) == 1);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_REFUSED);
  assert(synthetic.writes == writes && !r.authorised);
  ble_router_subscribed(&r, 2, XIAOMI_BLE_CH_TOKEN, true);
  assert(r.subscribed == 0 && !ble_router_can_notify(&r, 2, r.generation, XIAOMI_BLE_CH_TOKEN));
  ble_router_revoke_vendor(&r); /* a second revocation changes nothing */
  assert(synthetic.closed == 1);
  assert(ble_router_disconnected(&r, 2) == BLE_OWNER_VENDOR);
  assert(synthetic.closed == 1 && r.vendor_conn == BLE_ROUTER_NO_CONNECTION);

  /* A new connection is a new session: the verified completion authorises it, and only it. */
  assert(ble_router_connected(&r, 2, BLE_OWNER_VENDOR, 5000));
  uint32_t second = r.generation;
  assert(second != first && !r.authorised && r.subscribed == 0);
  ble_router_subscribed(&r, 2, XIAOMI_BLE_CH_TOKEN, true);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_ACCEPTED);
  assert(r.authorised && ble_router_can_notify(&r, 2, second, XIAOMI_BLE_CH_TOKEN));
  /* Authorised: frames reach the provider, which has no handler for them yet (#17); still
   * authorised. The same verdict without an authorisation is a refusal. */
  writes = synthetic.writes;
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_WIFI, unhandled, 1) ==
         XIAOMI_BLE_WRITE_NO_HANDLER);
  assert(synthetic.writes == writes + 1 && synthetic.last_channel == XIAOMI_BLE_CH_WIFI);
  assert(r.authorised);
  /* A new exchange in an authorised session takes the authorisation away until it completes;
   * a failed one as well. */
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_CONTROL, pending, 3) ==
         XIAOMI_BLE_WRITE_ACCEPTED);
  assert(!r.authorised);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_WIFI, unhandled, 1) ==
         XIAOMI_BLE_WRITE_REFUSED);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, logged_in, 1) ==
         XIAOMI_BLE_WRITE_ACCEPTED);
  assert(r.authorised);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, failed, 1) ==
         XIAOMI_BLE_WRITE_FAILED);
  assert(!r.authorised);
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_ACCEPTED);
  /* The authorised state never outlives its connection. */
  assert(ble_router_disconnected(&r, 2) == BLE_OWNER_VENDOR);
  assert(!r.authorised && !r.session_open && r.subscribed == 0 && r.generation != second);
  assert(synthetic.closed == 2 && synthetic.closed_generation == second);
  assert(!ble_router_can_notify(&r, 2, second, XIAOMI_BLE_CH_TOKEN));
  assert(ble_router_connected(&r, 2, BLE_OWNER_VENDOR, 6000));
  assert(!r.authorised && !ble_router_can_notify(&r, 2, second, XIAOMI_BLE_CH_TOKEN));
  assert(ble_router_vendor_write(&r, 2, XIAOMI_BLE_CH_TOKEN, logged_in, 1) ==
         XIAOMI_BLE_WRITE_ACCEPTED);
  assert(r.authorised);
  /* The same handle taken over by Matter ends the vendor's session as well. */
  assert(ble_router_connected(&r, 2, BLE_OWNER_MATTER, 7000));
  assert(!r.authorised && r.vendor_conn == BLE_ROUTER_NO_CONNECTION && synthetic.closed == 3);
}

/* A connection of unknown owner belongs to the stack whose attribute it touches first. */
static void contested(void) {
  ble_router_t r;
  memset(&synthetic, 0, sizeof(synthetic));
  ble_router_init(&r, &provider);
  assert(ble_router_find(&r, BLE_OWNER_CONTESTED) == BLE_ROUTER_NO_CONNECTION);
  assert(ble_router_connected(&r, 3, BLE_OWNER_CONTESTED, 700));
  assert(r.contested_ms == 700 && ble_router_find(&r, BLE_OWNER_CONTESTED) == 3);
  assert(ble_router_count(&r, BLE_OWNER_CONTESTED) == 1 &&
         ble_router_count(&r, BLE_OWNER_MATTER) == 0);
  /* Nobody's: no session, no write, no subscription. */
  assert(r.vendor_conn == BLE_ROUTER_NO_CONNECTION && !r.session_open);
  assert(ble_router_vendor_write(&r, 3, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_NOT_OWNER);
  ble_router_subscribed(&r, 3, XIAOMI_BLE_CH_TOKEN, true);
  assert(r.subscribed == 0 && synthetic.writes == 0);
  assert(!ble_router_admits(&r, 3, BLE_OWNER_NONE, 800));
  assert(ble_router_owner(&r, 3) == BLE_OWNER_CONTESTED);
  /* Matter's attribute first: Matter's, and closed to the vendor's side for good. */
  assert(ble_router_admits(&r, 3, BLE_OWNER_MATTER, 900));
  assert(ble_router_owner(&r, 3) == BLE_OWNER_MATTER && r.vendor_conn == BLE_ROUTER_NO_CONNECTION);
  assert(!ble_router_admits(&r, 3, BLE_OWNER_VENDOR, 950));
  assert(ble_router_disconnected(&r, 3) == BLE_OWNER_MATTER);
  /* The vendor's attribute first: the vendor's session begins there. */
  assert(ble_router_connected(&r, 3, BLE_OWNER_CONTESTED, 1000));
  uint32_t before = r.generation;
  assert(ble_router_admits(&r, 3, BLE_OWNER_VENDOR, 1500));
  assert(ble_router_owner(&r, 3) == BLE_OWNER_VENDOR && r.vendor_conn == 3 && r.session_open);
  assert(r.vendor_connected_ms == 1500 && r.generation != before && !r.authorised);
  assert(!ble_router_admits(&r, 3, BLE_OWNER_MATTER, 1600));
  assert(ble_router_vendor_write(&r, 3, XIAOMI_BLE_CH_TOKEN, registered, 1) ==
         XIAOMI_BLE_WRITE_ACCEPTED);
  /* A second one cannot become a second vendor connection; it can still be Matter's. */
  assert(ble_router_connected(&r, 4, BLE_OWNER_CONTESTED, 2000));
  assert(!ble_router_admits(&r, 4, BLE_OWNER_VENDOR, 2100));
  assert(ble_router_owner(&r, 4) == BLE_OWNER_CONTESTED && r.vendor_conn == 3 && r.authorised);
  assert(ble_router_admits(&r, 4, BLE_OWNER_MATTER, 2200));
  assert(ble_router_owner(&r, 4) == BLE_OWNER_MATTER);
  /* Gone before it showed whose it was: nobody's session ends. */
  assert(ble_router_connected(&r, 5, BLE_OWNER_CONTESTED, 3000));
  unsigned closed = synthetic.closed;
  assert(ble_router_disconnected(&r, 5) == BLE_OWNER_CONTESTED && synthetic.closed == closed);
  assert(r.vendor_conn == 3 && r.authorised);
}

static void the_firmware_provider_refuses(void) {
  ble_router_t r;
  uint8_t data[XIAOMI_BLE_WRITE_MAX];
  ble_router_init(&r, &xiaomi_ble_auth_refuse);
  assert(ble_router_connected(&r, 4, BLE_OWNER_VENDOR, 0));
  /* Whatever is written, on any channel, at any length: never authorised. */
  for (unsigned value = 0; value < 256; value++)
    for (size_t length = 1; length <= sizeof(data); length++) {
      memset(data, (int)value, sizeof(data));
      assert(ble_router_vendor_write(&r, 4, XIAOMI_BLE_CH_TOKEN, data, length) ==
             XIAOMI_BLE_WRITE_REFUSED);
      assert(ble_router_vendor_write(&r, 4, XIAOMI_BLE_CH_CONTROL, data, length) ==
             XIAOMI_BLE_WRITE_REFUSED);
      assert(ble_router_vendor_write(&r, 4, XIAOMI_BLE_CH_WIFI, data, length) ==
             XIAOMI_BLE_WRITE_REFUSED);
      assert(!r.authorised);
    }
  assert(ble_router_disconnected(&r, 4) == BLE_OWNER_VENDOR);
  /* A router without a provider refuses as well. */
  ble_router_init(&r, NULL);
  assert(ble_router_connected(&r, 4, BLE_OWNER_VENDOR, 0));
  assert(ble_router_vendor_write(&r, 4, XIAOMI_BLE_CH_TOKEN, data, 1) == XIAOMI_BLE_WRITE_REFUSED);
  ble_router_revoke_vendor(&r);
  assert(!r.session_open);
}

int main(void) {
  ownership();
  session();
  contested();
  the_firmware_provider_refuses();
  puts("connection router tests passed");
  return 0;
}
