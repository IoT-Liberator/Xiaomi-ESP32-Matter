/* Registration and login of the vendor's Bluetooth LE service (main/xiaomi_ble_auth.c), against
 * a phone written from the protocol's side: it draws a token, proves it, and checks every answer
 * of the unit the way the phone application does. */
#include "xiaomi_ble_auth.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t address[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
static const uint16_t product = 1182;

static void put_le32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++)
    p[i] = (uint8_t)(v >> (8 * i));
}

static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static xiaomi_ble_auth_config_t config(bool open) {
  xiaomi_ble_auth_config_t c = {{0}, product, 7, "1.4.1", open};
  memcpy(c.address, address, sizeof(address));
  return c;
}

static void rc4_known_answers(void) {
  /* The classic vectors of the cipher. */
  uint8_t out[9];
  xiaomi_ble_rc4((const uint8_t *)"Key", 3, (const uint8_t *)"Plaintext", out, 9);
  const uint8_t expected[9] = {0xbb, 0xf3, 0x16, 0xe8, 0xd9, 0x40, 0xaf, 0x0a, 0xd3};
  assert(memcmp(out, expected, 9) == 0);
  uint8_t wiki[6];
  xiaomi_ble_rc4((const uint8_t *)"Wiki", 4, (const uint8_t *)"pedia", wiki, 5);
  const uint8_t wiki_expected[5] = {0x10, 0x21, 0xbf, 0x04, 0x20};
  assert(memcmp(wiki, wiki_expected, 5) == 0);
  /* The stream is its own inverse. */
  uint8_t back[9];
  xiaomi_ble_rc4((const uint8_t *)"Key", 3, out, back, 9);
  assert(memcmp(back, "Plaintext", 9) == 0);
}

static void mixes(void) {
  uint8_t a[8], b[8];
  xiaomi_ble_mix_a(address, 0x049e, a);
  xiaomi_ble_mix_b(address, 0x049e, b);
  const uint8_t ea[8] = {0x11, 0x33, 0x66, 0x9e, 0x9e, 0x55, 0x66, 0x22};
  const uint8_t eb[8] = {0x11, 0x33, 0x66, 0x04, 0x55, 0x11, 0x66, 0x9e};
  assert(memcmp(a, ea, 8) == 0 && memcmp(b, eb, 8) == 0);
}

/* The phone's registration; returns the token it drew and checks the unit's answers. */
static void phone_register(xiaomi_ble_auth_t *auth, const uint8_t token[12]) {
  xiaomi_ble_auth_config_t c = config(true);
  uint8_t word[4], mix_a[8], mix_b[8], cipher[12], check[12], check2[12];
  xiaomi_ble_auth_out_t out;

  put_le32(word, XIAOMI_BLE_REGISTER_START);
  out = xiaomi_ble_auth_write(auth, &c, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, NULL);
  assert(out.step == XIAOMI_BLE_STEP_PENDING && !out.notify);
  assert(auth->state == XIAOMI_BLE_AUTH_REGISTERING);

  xiaomi_ble_mix_a(address, product, mix_a);
  xiaomi_ble_mix_b(address, product, mix_b);
  xiaomi_ble_rc4(mix_a, 8, token, cipher, 12);
  out = xiaomi_ble_auth_write(auth, &c, XIAOMI_BLE_AUTH_ON_TOKEN, cipher, 12, NULL);
  assert(out.step == XIAOMI_BLE_STEP_PENDING && out.notify && out.length == 12);
  /* The phone's check of the answer. */
  xiaomi_ble_rc4(mix_a, 8, out.data, check, 12);
  xiaomi_ble_rc4(mix_b, 8, check, check2, 12);
  assert(memcmp(check2, token, 12) == 0);

  put_le32(word, XIAOMI_BLE_REGISTER_CONFIRM);
  xiaomi_ble_rc4(token, 12, word, cipher, 4);
  out = xiaomi_ble_auth_write(auth, &c, XIAOMI_BLE_AUTH_ON_TOKEN, cipher, 4, NULL);
  assert(out.step == XIAOMI_BLE_STEP_REGISTERED && out.version);
  uint8_t version[20];
  xiaomi_ble_rc4(token, 12, out.version_value, version, 20);
  assert(strcmp((const char *)version, "1.4.1_0007") == 0);
  for (size_t i = strlen("1.4.1_0007"); i < 20; i++)
    assert(version[i] == 0);
  assert(auth->state == XIAOMI_BLE_AUTH_AUTHORISED && xiaomi_ble_auth_has_token(auth));
  assert(memcmp(auth->saved, token, 12) == 0);
}

static xiaomi_ble_step_t phone_login(xiaomi_ble_auth_t *auth, const uint8_t token[12],
                                     const uint8_t nonce[4], bool honest) {
  xiaomi_ble_auth_config_t c = config(false);
  uint8_t word[4], seen[4], key[12], proof[4], answer[4];
  xiaomi_ble_auth_out_t out;

  put_le32(word, XIAOMI_BLE_LOGIN_START);
  out = xiaomi_ble_auth_write(auth, &c, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, nonce);
  if (out.step != XIAOMI_BLE_STEP_PENDING)
    return out.step;
  assert(out.notify && out.length == 4);
  xiaomi_ble_rc4(token, 12, out.data, seen, 4);
  assert(memcmp(seen, nonce, 4) == 0);
  memcpy(key, token, 12);
  for (int i = 0; i < 4; i++)
    key[i] ^= seen[i];
  put_le32(word, honest ? XIAOMI_BLE_LOGIN_CONFIRM : XIAOMI_BLE_LOGIN_CONFIRM ^ 1u);
  xiaomi_ble_rc4(key, 12, word, proof, 4);
  out = xiaomi_ble_auth_write(auth, &c, XIAOMI_BLE_AUTH_ON_TOKEN, proof, 4, NULL);
  assert(out.notify && out.length == 4);
  xiaomi_ble_rc4(key, 12, out.data, answer, 4);
  assert(le32(answer) == XIAOMI_BLE_LOGIN_ANSWER);
  return out.step;
}

static void registration_and_login(void) {
  xiaomi_ble_auth_t auth;
  const uint8_t token[12] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  const uint8_t nonce[4] = {0xa1, 0xb2, 0xc3, 0xd4};

  xiaomi_ble_auth_init(&auth, NULL);
  assert(!xiaomi_ble_auth_has_token(&auth));
  xiaomi_ble_auth_begin(&auth);
  phone_register(&auth, token);

  /* A frame after authorisation is decrypted with the token. */
  xiaomi_ble_auth_config_t c = config(false);
  uint8_t plain[5] = {3, 1, 'a', 'b', 'c'}, cipher[5];
  xiaomi_ble_rc4(token, 12, plain, cipher, 5);
  xiaomi_ble_auth_out_t out =
      xiaomi_ble_auth_write(&auth, &c, XIAOMI_BLE_AUTH_ON_WIFI, cipher, 5, NULL);
  assert(out.step == XIAOMI_BLE_STEP_FRAME && out.frame_length == 5);
  assert(memcmp(out.frame, plain, 5) == 0);

  /* A later connection logs in with the stored token. */
  uint8_t saved[12];
  memcpy(saved, auth.saved, 12);
  xiaomi_ble_auth_init(&auth, saved);
  xiaomi_ble_auth_begin(&auth);
  assert(phone_login(&auth, token, nonce, true) == XIAOMI_BLE_STEP_LOGGED_IN);
  assert(auth.state == XIAOMI_BLE_AUTH_AUTHORISED);

  /* A wrong proof fails, answered all the same, and nothing is authorised. */
  xiaomi_ble_auth_begin(&auth);
  assert(phone_login(&auth, token, nonce, false) == XIAOMI_BLE_STEP_FAILED);
  assert(auth.state == XIAOMI_BLE_AUTH_IDLE);
  assert(memcmp(auth.saved, token, 12) == 0);

  /* A phone with another token cannot log in. */
  const uint8_t other[12] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
  xiaomi_ble_auth_begin(&auth);
  uint8_t word[4], key[12], proof[4];
  put_le32(word, XIAOMI_BLE_LOGIN_START);
  out = xiaomi_ble_auth_write(&auth, &c, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, nonce);
  assert(out.step == XIAOMI_BLE_STEP_PENDING);
  memcpy(key, other, 12);
  for (int i = 0; i < 4; i++)
    key[i] ^= nonce[i];
  put_le32(word, XIAOMI_BLE_LOGIN_CONFIRM);
  xiaomi_ble_rc4(key, 12, word, proof, 4);
  out = xiaomi_ble_auth_write(&auth, &c, XIAOMI_BLE_AUTH_ON_TOKEN, proof, 4, NULL);
  assert(out.step == XIAOMI_BLE_STEP_FAILED);
}

static void refusals(void) {
  xiaomi_ble_auth_t auth;
  xiaomi_ble_auth_config_t closed = config(false), open = config(true);
  uint8_t word[4], twelve[12] = {0};
  const uint8_t nonce[4] = {1, 2, 3, 4};
  xiaomi_ble_auth_out_t out;

  xiaomi_ble_auth_init(&auth, NULL);
  xiaomi_ble_auth_begin(&auth);
  /* No registration while the pairing window is closed. */
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  out = xiaomi_ble_auth_write(&auth, &closed, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, NULL);
  assert(out.step == XIAOMI_BLE_STEP_REFUSED && auth.state == XIAOMI_BLE_AUTH_IDLE);
  /* No login without a stored token. */
  put_le32(word, XIAOMI_BLE_LOGIN_START);
  out = xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, nonce);
  assert(out.step == XIAOMI_BLE_STEP_REFUSED);
  /* Nothing on the token or Wi-Fi characteristic before a start. */
  out = xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_TOKEN, twelve, 12, NULL);
  assert(out.step == XIAOMI_BLE_STEP_REFUSED);
  out = xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_WIFI, twelve, 12, NULL);
  assert(out.step == XIAOMI_BLE_STEP_REFUSED);
  /* An unknown word and a wrong length change nothing. */
  put_le32(word, 0x12345678u);
  out = xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, NULL);
  assert(out.step == XIAOMI_BLE_STEP_REFUSED && auth.state == XIAOMI_BLE_AUTH_IDLE);
  out = xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_CONTROL, word, 3, NULL);
  assert(out.step == XIAOMI_BLE_STEP_REFUSED);

  /* A registration whose confirmation is wrong keeps the stored token. */
  const uint8_t old[12] = {7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};
  xiaomi_ble_auth_init(&auth, old);
  xiaomi_ble_auth_begin(&auth);
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  assert(xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, NULL).step ==
         XIAOMI_BLE_STEP_PENDING);
  /* A token of the wrong length is ignored. */
  assert(xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_TOKEN, twelve, 11, NULL).step ==
         XIAOMI_BLE_STEP_REFUSED);
  assert(xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_TOKEN, twelve, 12, NULL).step ==
         XIAOMI_BLE_STEP_PENDING);
  assert(xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_TOKEN, word, 4, NULL).step ==
         XIAOMI_BLE_STEP_FAILED);
  assert(memcmp(auth.saved, old, 12) == 0 && memcmp(auth.token, old, 12) == 0);

  /* A registration cut off (timeout, disconnection) also keeps it. */
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  (void)xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, NULL);
  (void)xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_TOKEN, twelve, 12, NULL);
  xiaomi_ble_auth_abort(&auth);
  assert(auth.state == XIAOMI_BLE_AUTH_IDLE && memcmp(auth.token, old, 12) == 0);

  /* The window closing between the token and its confirmation fails the registration. */
  put_le32(word, XIAOMI_BLE_REGISTER_START);
  (void)xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, NULL);
  (void)xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_TOKEN, twelve, 12, NULL);
  uint8_t confirm[4];
  put_le32(word, XIAOMI_BLE_REGISTER_CONFIRM);
  xiaomi_ble_rc4(auth.token, 12, word, confirm, 4);
  assert(xiaomi_ble_auth_write(&auth, &closed, XIAOMI_BLE_AUTH_ON_TOKEN, confirm, 4, NULL).step ==
         XIAOMI_BLE_STEP_FAILED);
  assert(memcmp(auth.saved, old, 12) == 0);

  /* Forgetting the registration leaves no token. */
  xiaomi_ble_auth_forget(&auth);
  assert(!xiaomi_ble_auth_has_token(&auth));

  /* Null arguments are refused. */
  assert(xiaomi_ble_auth_write(NULL, &open, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, NULL).step ==
         XIAOMI_BLE_STEP_REFUSED);
  assert(xiaomi_ble_auth_write(&auth, &open, XIAOMI_BLE_AUTH_ON_CONTROL, NULL, 4, NULL).step ==
         XIAOMI_BLE_STEP_REFUSED);
}

/* A registration completed by the set-up's first frame under the new token, in place of the
 * confirmation; any other frame there ends the exchange, the stored token kept. */
static void registration_by_the_first_frame(void) {
  xiaomi_ble_auth_t auth;
  xiaomi_ble_auth_config_t c = config(true), closed = config(false);
  const uint8_t token[12] = {3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8};
  uint8_t word[4], mix_a[8], cipher[12], frame[10] = {8, 0, 7, 0, 0, 0, 0, 0, 0, 0};
  xiaomi_ble_auth_out_t out;

  for (int round = 0; round < 4; round++) {
    xiaomi_ble_auth_init(&auth, NULL);
    xiaomi_ble_auth_begin(&auth);
    put_le32(word, XIAOMI_BLE_REGISTER_START);
    (void)xiaomi_ble_auth_write(&auth, &c, XIAOMI_BLE_AUTH_ON_CONTROL, word, 4, NULL);
    xiaomi_ble_mix_a(address, product, mix_a);
    xiaomi_ble_rc4(mix_a, 8, token, cipher, 12);
    (void)xiaomi_ble_auth_write(&auth, &c, XIAOMI_BLE_AUTH_ON_TOKEN, cipher, 12, NULL);
    assert(auth.state == XIAOMI_BLE_AUTH_CONFIRMING);
    uint8_t plain[10];
    memcpy(plain, frame, sizeof(plain));
    if (round == 1)
      plain[1] = 1; /* an SSID piece, not the start */
    if (round == 2)
      plain[0] = 7; /* a length that does not match */
    uint8_t sent[10];
    xiaomi_ble_rc4(token, 12, plain, sent, sizeof(sent));
    out = xiaomi_ble_auth_write(&auth, round == 3 ? &closed : &c, XIAOMI_BLE_AUTH_ON_WIFI, sent,
                                sizeof(sent), NULL);
    if (round == 0) {
      assert(out.step == XIAOMI_BLE_STEP_REGISTERED && out.version);
      assert(out.frame_length == 10 && memcmp(out.frame, frame, 10) == 0);
      assert(auth.state == XIAOMI_BLE_AUTH_AUTHORISED && memcmp(auth.saved, token, 12) == 0);
    } else if (round == 3) {
      /* The window closed: not admitted, nothing changed. */
      assert(out.step == XIAOMI_BLE_STEP_REFUSED && auth.state == XIAOMI_BLE_AUTH_CONFIRMING);
    } else {
      assert(out.step == XIAOMI_BLE_STEP_FAILED && out.frame_length == 0);
      assert(!xiaomi_ble_auth_has_token(&auth));
    }
  }
}

int main(void) {
  rc4_known_answers();
  registration_by_the_first_frame();
  mixes();
  registration_and_login();
  refusals();
  puts("xiaomi_ble_auth_test: ok");
  return 0;
}
