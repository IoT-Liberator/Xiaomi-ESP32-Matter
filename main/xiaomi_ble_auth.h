#pragma once
/* Registration and login of the vendor's Bluetooth LE service, as the stock firmware of the
 * purifier does them (docs/XIAOMI_BLE.md, "Registration and login"; issue #16).
 *
 * The scheme is the vendor's legacy one: RC4 under keys mixed from the unit's Bluetooth address
 * and product number, and a 12-byte token that a registration draws and a login proves. It is
 * weak (a recorded registration and the address give the token away); it is kept for parity
 * with the stock firmware and is only offered while the pairing window is open.
 *
 * A pure state machine: no heap, no clock, no NimBLE, no storage. The caller gives it each write
 * with the characteristic it came on, and acts on what it returns: a notification to send, the
 * value of the version characteristic, the token to store or to restore. Tested on the host. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XIAOMI_BLE_TOKEN_SIZE 12u
#define XIAOMI_BLE_VERSION_SIZE 20u
#define XIAOMI_BLE_FRAME_MAX 20u
/* The set-up's first frame: length 8, type 0 (start), the account's id in 8 bytes. */
#define XIAOMI_BLE_START_FRAME_SIZE 10u

/* The characteristics of the vendor's service that take part (docs/XIAOMI_BLE.md). The values
 * are the router's channels of the same characteristics (ble_router.h). */
typedef enum {
  XIAOMI_BLE_AUTH_ON_TOKEN = 0,  /* 0001: write and notify, 12 bytes */
  XIAOMI_BLE_AUTH_ON_WIFI = 3,   /* 0005: write and notify, 20 bytes */
  XIAOMI_BLE_AUTH_ON_CONTROL = 4 /* 0010: write, 4 bytes */
} xiaomi_ble_auth_channel_t;

/* Control words, little-endian on the air. */
#define XIAOMI_BLE_REGISTER_START 0xde85ca90u
#define XIAOMI_BLE_REGISTER_CONFIRM 0xfa54ab92u
#define XIAOMI_BLE_LOGIN_START 0xcd43bc00u
#define XIAOMI_BLE_LOGIN_CONFIRM 0x93bfac09u
#define XIAOMI_BLE_LOGIN_ANSWER 0x369a58c9u

typedef enum {
  XIAOMI_BLE_AUTH_IDLE = 0,
  XIAOMI_BLE_AUTH_REGISTERING = 1, /* the start word came; the token is awaited */
  XIAOMI_BLE_AUTH_CONFIRMING = 2,  /* the token came; its confirmation is awaited */
  XIAOMI_BLE_AUTH_LOGGING_IN = 3,  /* the nonce went out; the proof is awaited */
  XIAOMI_BLE_AUTH_AUTHORISED = 4
} xiaomi_ble_auth_state_t;

typedef struct {
  uint8_t address[6];  /* the unit's public Bluetooth address, least significant byte first */
  uint16_t product_id; /* from the MCU's `ble_config set` */
  uint16_t version_number;
  const char *firmware_version; /* "x.y.z" */
  bool pairing_open;            /* a registration is admitted only while this is true */
} xiaomi_ble_auth_config_t;

typedef struct {
  uint8_t state;
  uint8_t token[XIAOMI_BLE_TOKEN_SIZE]; /* the token in force in this session */
  uint8_t saved[XIAOMI_BLE_TOKEN_SIZE]; /* the stored one, 0xff when there is none */
  uint8_t nonce[4];
} xiaomi_ble_auth_t;

typedef enum {
  XIAOMI_BLE_STEP_REFUSED,    /* not admitted in this state; nothing changed */
  XIAOMI_BLE_STEP_PENDING,    /* the exchange goes on */
  XIAOMI_BLE_STEP_FAILED,     /* the exchange failed: state 0, the stored token restored */
  XIAOMI_BLE_STEP_REGISTERED, /* a registration completed: store `token`; `frame`, if any,
                               * is the set-up's first frame that completed it */
  XIAOMI_BLE_STEP_LOGGED_IN,  /* a login completed */
  XIAOMI_BLE_STEP_FRAME       /* an application frame, decrypted into `frame` */
} xiaomi_ble_step_t;

typedef struct {
  xiaomi_ble_step_t step;
  bool notify; /* send `data` as a notification of the token characteristic */
  uint8_t data[XIAOMI_BLE_TOKEN_SIZE];
  size_t length;
  bool version; /* the version characteristic now reads `version_value` */
  uint8_t version_value[XIAOMI_BLE_VERSION_SIZE];
  uint8_t frame[XIAOMI_BLE_FRAME_MAX];
  size_t frame_length;
} xiaomi_ble_auth_out_t;

/* RC4 with a fresh key schedule for every call, as the stock firmware uses it. */
void xiaomi_ble_rc4(const uint8_t *key, size_t key_length, const uint8_t *in, uint8_t *out,
                    size_t length);
/* The two 8-byte keys the registration uses. */
void xiaomi_ble_mix_a(const uint8_t address[6], uint16_t product_id, uint8_t key[8]);
void xiaomi_ble_mix_b(const uint8_t address[6], uint16_t product_id, uint8_t key[8]);

/* The stored token (NULL: none). Called once before the first session. */
void xiaomi_ble_auth_init(xiaomi_ble_auth_t *auth, const uint8_t *saved);
/* A connection began: state 0, the stored token in force. */
void xiaomi_ble_auth_begin(xiaomi_ble_auth_t *auth);
/* The session timed out or ended before completion: back to the stored token. */
void xiaomi_ble_auth_abort(xiaomi_ble_auth_t *auth);
/* Is a token stored? A login is refused without one. */
bool xiaomi_ble_auth_has_token(const xiaomi_ble_auth_t *auth);
/* The unit forgets its registration (a reset of the vendor side). */
void xiaomi_ble_auth_forget(xiaomi_ble_auth_t *auth);

/* One write. `nonce` is 4 random bytes, used when a login starts. */
xiaomi_ble_auth_out_t xiaomi_ble_auth_write(xiaomi_ble_auth_t *auth,
                                            const xiaomi_ble_auth_config_t *config,
                                            xiaomi_ble_auth_channel_t channel, const uint8_t *data,
                                            size_t length, const uint8_t nonce[4]);

#ifdef __cplusplus
}
#endif
