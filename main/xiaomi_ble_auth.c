#include "xiaomi_ble_auth.h"
#include <stdio.h>
#include <string.h>

void xiaomi_ble_rc4(const uint8_t *key, size_t key_length, const uint8_t *in, uint8_t *out,
                    size_t length) {
  uint8_t s[256];
  uint8_t i = 0, j = 0, t;

  for (size_t k = 0; k < 256; k++)
    s[k] = (uint8_t)k;
  for (size_t k = 0; k < 256; k++) {
    j = (uint8_t)(j + s[k] + key[k % key_length]);
    t = s[k];
    s[k] = s[j];
    s[j] = t;
  }
  j = 0;
  for (size_t k = 0; k < length; k++) {
    i = (uint8_t)(i + 1);
    j = (uint8_t)(j + s[i]);
    t = s[i];
    s[i] = s[j];
    s[j] = t;
    out[k] = in[k] ^ s[(uint8_t)(s[i] + s[j])];
  }
}

/* Which byte goes where: 0 to 5 the address, 6 and 7 the product number's low and high byte. */
static void mix(const uint8_t a[6], uint16_t product_id, const uint8_t order[8], uint8_t key[8]) {
  uint8_t bytes[8];
  memcpy(bytes, a, 6);
  bytes[6] = (uint8_t)product_id;
  bytes[7] = (uint8_t)(product_id >> 8);
  for (size_t i = 0; i < 8; i++)
    key[i] = bytes[order[i]];
}

void xiaomi_ble_mix_a(const uint8_t a[6], uint16_t product_id, uint8_t key[8]) {
  static const uint8_t order[8] = {0, 2, 5, 6, 6, 4, 5, 1};
  mix(a, product_id, order, key);
}

void xiaomi_ble_mix_b(const uint8_t a[6], uint16_t product_id, uint8_t key[8]) {
  static const uint8_t order[8] = {0, 2, 5, 7, 4, 0, 5, 6};
  mix(a, product_id, order, key);
}

static uint32_t le32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put_le32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
  p[3] = (uint8_t)(v >> 24);
}

void xiaomi_ble_auth_init(xiaomi_ble_auth_t *auth, const uint8_t *saved) {
  memset(auth, 0, sizeof(*auth));
  if (saved != NULL)
    memcpy(auth->saved, saved, XIAOMI_BLE_TOKEN_SIZE);
  else
    memset(auth->saved, 0xff, XIAOMI_BLE_TOKEN_SIZE);
  memcpy(auth->token, auth->saved, XIAOMI_BLE_TOKEN_SIZE);
}

void xiaomi_ble_auth_begin(xiaomi_ble_auth_t *auth) {
  auth->state = XIAOMI_BLE_AUTH_IDLE;
  memcpy(auth->token, auth->saved, XIAOMI_BLE_TOKEN_SIZE);
  memset(auth->nonce, 0, sizeof(auth->nonce));
}

void xiaomi_ble_auth_abort(xiaomi_ble_auth_t *auth) {
  /* Back to the stored token; an authorised session's token is the stored one already. */
  memcpy(auth->token, auth->saved, XIAOMI_BLE_TOKEN_SIZE);
  auth->state = XIAOMI_BLE_AUTH_IDLE;
  memset(auth->nonce, 0, sizeof(auth->nonce));
}

bool xiaomi_ble_auth_has_token(const xiaomi_ble_auth_t *auth) {
  for (size_t i = 0; i < XIAOMI_BLE_TOKEN_SIZE; i++)
    if (auth->saved[i] != 0xff)
      return true;
  return false;
}

void xiaomi_ble_auth_forget(xiaomi_ble_auth_t *auth) { xiaomi_ble_auth_init(auth, NULL); }

/* The exchange failed: back to state 0 and the stored token. What `out` holds is still sent. */
static void fail(xiaomi_ble_auth_t *auth, xiaomi_ble_auth_out_t *out) {
  xiaomi_ble_auth_abort(auth);
  out->step = XIAOMI_BLE_STEP_FAILED;
}

xiaomi_ble_auth_out_t xiaomi_ble_auth_write(xiaomi_ble_auth_t *auth,
                                            const xiaomi_ble_auth_config_t *config,
                                            xiaomi_ble_auth_channel_t channel, const uint8_t *data,
                                            size_t length, const uint8_t nonce[4]) {
  xiaomi_ble_auth_out_t out;
  uint8_t key[XIAOMI_BLE_TOKEN_SIZE], word[4];

  memset(&out, 0, sizeof(out));
  out.step = XIAOMI_BLE_STEP_REFUSED;
  if (auth == NULL || config == NULL || data == NULL)
    return out;

  switch (auth->state) {
  case XIAOMI_BLE_AUTH_IDLE:
  case XIAOMI_BLE_AUTH_AUTHORISED:
    if (channel == XIAOMI_BLE_AUTH_ON_WIFI && auth->state == XIAOMI_BLE_AUTH_AUTHORISED &&
        length <= XIAOMI_BLE_FRAME_MAX) {
      /* An application frame under the token. */
      xiaomi_ble_rc4(auth->token, XIAOMI_BLE_TOKEN_SIZE, data, out.frame, length);
      out.frame_length = length;
      out.step = length != 0 ? XIAOMI_BLE_STEP_FRAME : XIAOMI_BLE_STEP_REFUSED;
      return out;
    }
    if (channel != XIAOMI_BLE_AUTH_ON_CONTROL || length != 4)
      return out;
    if (le32(data) == XIAOMI_BLE_LOGIN_START) {
      if (!xiaomi_ble_auth_has_token(auth) || nonce == NULL)
        return out;
      /* The nonce goes out under the token; the proof comes back under the token with the
       * nonce mixed into its first four bytes. */
      memcpy(auth->nonce, nonce, sizeof(auth->nonce));
      memcpy(auth->token, auth->saved, XIAOMI_BLE_TOKEN_SIZE);
      xiaomi_ble_rc4(auth->token, XIAOMI_BLE_TOKEN_SIZE, auth->nonce, out.data, 4);
      out.length = 4;
      out.notify = true;
      auth->state = XIAOMI_BLE_AUTH_LOGGING_IN;
      out.step = XIAOMI_BLE_STEP_PENDING;
    } else if (le32(data) == XIAOMI_BLE_REGISTER_START && config->pairing_open) {
      auth->state = XIAOMI_BLE_AUTH_REGISTERING;
      out.step = XIAOMI_BLE_STEP_PENDING;
    }
    return out;

  case XIAOMI_BLE_AUTH_REGISTERING:
    if (channel != XIAOMI_BLE_AUTH_ON_TOKEN || length != XIAOMI_BLE_TOKEN_SIZE ||
        !config->pairing_open)
      return out;
    xiaomi_ble_mix_a(config->address, config->product_id, key);
    xiaomi_ble_rc4(key, 8, data, auth->token, XIAOMI_BLE_TOKEN_SIZE);
    xiaomi_ble_mix_b(config->address, config->product_id, key);
    xiaomi_ble_rc4(key, 8, data, out.data, XIAOMI_BLE_TOKEN_SIZE);
    out.length = XIAOMI_BLE_TOKEN_SIZE;
    out.notify = true;
    auth->state = XIAOMI_BLE_AUTH_CONFIRMING;
    out.step = XIAOMI_BLE_STEP_PENDING;
    return out;

  case XIAOMI_BLE_AUTH_CONFIRMING:
    if (channel == XIAOMI_BLE_AUTH_ON_WIFI && length == XIAOMI_BLE_START_FRAME_SIZE &&
        config->pairing_open) {
      /* The phone application may skip the confirmation and go on to the Wi-Fi set-up under
       * the new token. Its first frame, the start with the account's id, read well under that
       * token stands for the confirmation; anything else ends the exchange. */
      xiaomi_ble_rc4(auth->token, XIAOMI_BLE_TOKEN_SIZE, data, out.frame, length);
      if (out.frame[0] != XIAOMI_BLE_START_FRAME_SIZE - 2 || out.frame[1] != 0) {
        memset(out.frame, 0, sizeof(out.frame));
        fail(auth, &out);
        return out;
      }
      out.frame_length = length;
    } else {
      if (channel != XIAOMI_BLE_AUTH_ON_TOKEN || length != 4)
        return out;
      xiaomi_ble_rc4(auth->token, XIAOMI_BLE_TOKEN_SIZE, data, word, 4);
      if (le32(word) != XIAOMI_BLE_REGISTER_CONFIRM || !config->pairing_open) {
        fail(auth, &out);
        return out;
      }
    }
    auth->state = XIAOMI_BLE_AUTH_AUTHORISED;
    memcpy(auth->saved, auth->token, XIAOMI_BLE_TOKEN_SIZE);
    /* The version, 20 bytes with zeros after the text, under the new token. */
    snprintf((char *)out.version_value, XIAOMI_BLE_VERSION_SIZE, "%s_%04u",
             config->firmware_version != NULL ? config->firmware_version : "",
             (unsigned)(config->version_number % 10000u));
    xiaomi_ble_rc4(auth->token, XIAOMI_BLE_TOKEN_SIZE, out.version_value, out.version_value,
                   XIAOMI_BLE_VERSION_SIZE);
    out.version = true;
    out.step = XIAOMI_BLE_STEP_REGISTERED;
    return out;

  case XIAOMI_BLE_AUTH_LOGGING_IN:
    if (channel != XIAOMI_BLE_AUTH_ON_TOKEN || length != 4)
      return out;
    memcpy(key, auth->token, sizeof(key));
    for (size_t i = 0; i < 4; i++)
      key[i] ^= auth->nonce[i];
    xiaomi_ble_rc4(key, sizeof(key), data, word, 4);
    /* The answer goes out whatever the proof says, as on the stock unit. */
    put_le32(out.data, XIAOMI_BLE_LOGIN_ANSWER);
    xiaomi_ble_rc4(key, sizeof(key), out.data, out.data, 4);
    out.length = 4;
    out.notify = true;
    if (le32(word) != XIAOMI_BLE_LOGIN_CONFIRM) {
      fail(auth, &out);
      return out;
    }
    auth->state = XIAOMI_BLE_AUTH_AUTHORISED;
    out.step = XIAOMI_BLE_STEP_LOGGED_IN;
    return out;

  default:
    return out;
  }
}
