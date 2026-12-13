/* The vendor's session (main/xiaomi_ble_session.c) behind the connection router, against a phone
 * that registers, logs in and sends frames the way the phone application does. */
#include "ble_router.h"
#include "xiaomi_ble_session.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t address[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
static const uint16_t product = 1182;
static unsigned draws;

static void fake_random(void *buffer, size_t size) {
  uint8_t *bytes = buffer;
  for (size_t i = 0; i < size; i++)
    bytes[i] = (uint8_t)(0x40 + draws + i);
  draws++;
}

static void put_le32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++)
    p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static xiaomi_ble_session_t session;
static xiaomi_ble_auth_provider_t provider;
static ble_router_t router;

static void setup(bool open) {
  xiaomi_ble_session_init(&session, fake_random);
  memcpy(session.config.address, address, sizeof(address));
  session.config.product_id = product;
  session.config.version_number = 7;
  session.config.firmware_version = "1.4.1";
  session.config.pairing_open = open;
  provider = xiaomi_ble_session_provider(&session);
  ble_router_init(&router, &provider);
}

static xiaomi_ble_write_t phone_writes(uint8_t channel, const uint8_t *data, size_t length) {
  return ble_router_vendor_write(&router, 2, channel, data, length);
}

static size_t notified(uint8_t *data) {
  uint16_t conn;
  uint32_t generation;
  size_t length = 0;
  if (!xiaomi_ble_session_take_notification(&session, &conn, &generation, data, &length))
    return 0;
  assert(conn == 2 && generation == router.generation);
  assert(ble_router_can_notify(&router, conn, generation, XIAOMI_BLE_CH_TOKEN));
  return length;
}

static void phone_register(const uint8_t token[12]) {
  uint8_t word[4], mix_a[8], cipher[12], answer[12];
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  assert(phone_writes(XIAOMI_BLE_CH_CONTROL, word, 4) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(notified(answer) == 0);
  xiaomi_ble_mix_a(address, product, mix_a);
  xiaomi_ble_rc4(mix_a, 8, token, cipher, 12);
  assert(phone_writes(XIAOMI_BLE_CH_TOKEN, cipher, 12) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(notified(answer) == 12);
  put_le32(word, XIAOMI_BLE_REGISTER_CONFIRM);
  xiaomi_ble_rc4(token, 12, word, cipher, 4);
  assert(phone_writes(XIAOMI_BLE_CH_TOKEN, cipher, 4) == XIAOMI_BLE_WRITE_ACCEPTED);
}

static xiaomi_ble_write_t phone_logs_in(const uint8_t token[12], bool right, bool same_token) {
  uint8_t word[4], nonce[4], key[12], cipher[4], answer[12];
  put_le32(word, XIAOMI_BLE_LOGIN_START);
  assert(phone_writes(XIAOMI_BLE_CH_CONTROL, word, 4) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(notified(answer) == 4);
  xiaomi_ble_rc4(token, 12, answer, nonce, 4);
  memcpy(key, token, 12);
  for (int i = 0; i < 4; i++)
    key[i] ^= nonce[i];
  put_le32(word, right ? XIAOMI_BLE_LOGIN_CONFIRM : 0x12345678u);
  xiaomi_ble_rc4(key, 12, word, cipher, 4);
  xiaomi_ble_write_t result = phone_writes(XIAOMI_BLE_CH_TOKEN, cipher, 4);
  /* The unit answers either way; under the phone's key if the phone has the unit's token. */
  assert(notified(answer) == 4);
  xiaomi_ble_rc4(key, 12, answer, word, 4);
  assert(same_token == (le32(word) == XIAOMI_BLE_LOGIN_ANSWER));
  return result;
}

static void registration_and_login(void) {
  const uint8_t token[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  uint8_t version[XIAOMI_BLE_VERSION_SIZE], plain[XIAOMI_BLE_VERSION_SIZE];

  setup(true);
  assert(xiaomi_ble_session_version(&session, version) == 0);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  phone_register(token);
  assert(router.authorised);
  assert(xiaomi_ble_session_version(&session, version) == XIAOMI_BLE_VERSION_SIZE);
  xiaomi_ble_rc4(token, 12, version, plain, sizeof(plain));
  assert(strcmp((const char *)plain, "1.4.1_0007") == 0);
  /* Frames of the authorised session are decrypted and collected: a start and an apply give
   * the candidate, once. */
  xiaomi_ble_net_candidate_t candidate;
  static const uint8_t start[10] = {8, XIAOMI_BLE_NET_START, 1, 0, 0, 0, 0, 0, 0, 0};
  static const uint8_t apply[2] = {0, XIAOMI_BLE_NET_APPLY};
  xiaomi_ble_rc4(token, 12, start, plain, sizeof(start));
  assert(phone_writes(XIAOMI_BLE_CH_WIFI, plain, sizeof(start)) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(xiaomi_ble_session_take_action(&session, &candidate) == XIAOMI_BLE_NET_NOTHING);
  xiaomi_ble_rc4(token, 12, apply, plain, sizeof(apply));
  assert(phone_writes(XIAOMI_BLE_CH_WIFI, plain, sizeof(apply)) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(xiaomi_ble_session_take_action(&session, &candidate) == XIAOMI_BLE_NET_APPLIED);
  assert(candidate.account == 1);
  assert(xiaomi_ble_session_take_action(&session, &candidate) == XIAOMI_BLE_NET_NOTHING);
  assert(phone_writes(XIAOMI_BLE_CH_PRODUCT, token, 2) == XIAOMI_BLE_WRITE_BAD_CHANNEL);
  /* The registration lasts beyond the connection (until the enrollment says otherwise); the
   * frames do not. */
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
  assert(!session.active && !session.net.active);
  session.config.pairing_open = false;
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 100));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  assert(phone_logs_in(token, true, true) == XIAOMI_BLE_WRITE_ACCEPTED && router.authorised);
  /* A new login in the authorised session: unauthorised until it completes; a wrong proof
   * fails it. */
  assert(phone_logs_in(token, false, true) == XIAOMI_BLE_WRITE_FAILED && !router.authorised);
  assert(phone_writes(XIAOMI_BLE_CH_WIFI, (const uint8_t *)"\x01", 1) == XIAOMI_BLE_WRITE_REFUSED);
  /* Registration is refused with the window closed. */
  uint8_t word[4];
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  assert(phone_writes(XIAOMI_BLE_CH_CONTROL, word, 4) == XIAOMI_BLE_WRITE_REFUSED);
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
  /* A closing of a session that is not the live one changes nothing. */
  provider.closed(provider.context, router.generation + 7u);
}

static void stored_token(void) {
  const uint8_t token[12] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
  const uint8_t other[12] = {7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};

  setup(false);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  /* No token: no login. */
  uint8_t word[4], answer[12];
  put_le32(word, XIAOMI_BLE_LOGIN_START);
  assert(phone_writes(XIAOMI_BLE_CH_CONTROL, word, 4) == XIAOMI_BLE_WRITE_REFUSED);
  assert(notified(answer) == 0);
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
  /* The enrollment's token. */
  xiaomi_ble_session_set_token(&session, token);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  assert(phone_logs_in(token, true, true) == XIAOMI_BLE_WRITE_ACCEPTED);
  /* Changed during a session: the session keeps the one it uses, the next takes the new one. */
  xiaomi_ble_session_set_token(&session, other);
  assert(phone_writes(XIAOMI_BLE_CH_WIFI, (const uint8_t *)"\x01", 1) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  assert(phone_logs_in(token, true, false) == XIAOMI_BLE_WRITE_FAILED);
  assert(phone_logs_in(other, true, true) == XIAOMI_BLE_WRITE_ACCEPTED);
  /* Forgotten: no login any more. */
  xiaomi_ble_session_set_token(&session, NULL);
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  assert(phone_writes(XIAOMI_BLE_CH_CONTROL, word, 4) == XIAOMI_BLE_WRITE_REFUSED);
  /* Without a source of randomness the nonce is zeros, and the login still works. */
  xiaomi_ble_session_set_token(&session, token);
  session.random = NULL;
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  assert(phone_logs_in(token, true, true) == XIAOMI_BLE_WRITE_ACCEPTED);
}

/* A registration completed in a session is newer than what the enrollment said during it. */
static void registration_wins_over_an_older_change(void) {
  const uint8_t token[12] = {3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8};
  const uint8_t older[12] = {2, 7, 1, 8, 2, 8, 1, 8, 2, 8, 4, 5};
  setup(true);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  uint8_t word[4];
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  assert(phone_writes(XIAOMI_BLE_CH_CONTROL, word, 4) == XIAOMI_BLE_WRITE_ACCEPTED);
  xiaomi_ble_session_set_token(&session, older);
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  assert(phone_logs_in(older, true, true) == XIAOMI_BLE_WRITE_ACCEPTED);
  xiaomi_ble_session_set_token(&session, NULL);
  phone_register(token);
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  assert(phone_logs_in(token, true, true) == XIAOMI_BLE_WRITE_ACCEPTED);
}

/* The phone application of 2026 sends no confirmation: after the unit's answer it goes on to
 * the set-up under the new token, and that first frame completes the registration. */
static void registration_completed_by_the_set_up(void) {
  const uint8_t token[12] = {12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};
  uint8_t word[4], mix_a[8], cipher[12], answer[12];
  xiaomi_ble_net_candidate_t candidate;
  static const uint8_t start[10] = {8, XIAOMI_BLE_NET_START, 0x2a, 0, 0, 0, 0, 0, 0, 0};
  static const uint8_t apply[2] = {0, XIAOMI_BLE_NET_APPLY};

  setup(true);
  assert(ble_router_connected(&router, 2, BLE_OWNER_VENDOR, 0));
  ble_router_subscribed(&router, 2, XIAOMI_BLE_CH_TOKEN, true);
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  assert(phone_writes(XIAOMI_BLE_CH_CONTROL, word, 4) == XIAOMI_BLE_WRITE_ACCEPTED);
  xiaomi_ble_mix_a(address, product, mix_a);
  xiaomi_ble_rc4(mix_a, 8, token, cipher, 12);
  assert(phone_writes(XIAOMI_BLE_CH_TOKEN, cipher, 12) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(notified(answer) == 12 && !router.authorised);
  xiaomi_ble_rc4(token, 12, start, cipher, sizeof(start));
  assert(phone_writes(XIAOMI_BLE_CH_WIFI, cipher, sizeof(start)) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(router.authorised && memcmp(session.auth.saved, token, 12) == 0);
  /* The start counted: an apply gives the account it named. */
  xiaomi_ble_rc4(token, 12, apply, cipher, sizeof(apply));
  assert(phone_writes(XIAOMI_BLE_CH_WIFI, cipher, sizeof(apply)) == XIAOMI_BLE_WRITE_ACCEPTED);
  assert(xiaomi_ble_session_take_action(&session, &candidate) == XIAOMI_BLE_NET_APPLIED);
  assert(candidate.account == 0x2a);
  assert(ble_router_disconnected(&router, 2) == BLE_OWNER_VENDOR);
}

int main(void) {
  registration_and_login();
  registration_completed_by_the_set_up();
  registration_wins_over_an_older_change();
  stored_token();
  puts("vendor session tests passed");
  return 0;
}
