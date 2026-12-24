#pragma once
/* Service 16 of the MIIO link, the ESP32's side (docs/MIIO_EXTENSIONS.md): the probe and the arming
 * of an MCU that runs this project's firmware, its capabilities and information, the pairing code
 * on its panel, the transport of the Auto curve requests, and the MCU's request for a
 * commissioning window. Only in the image whose MCU runs this project's firmware
 * (CONFIG_MCU_MIIO_EXT); an MCU that answers the probe with an error stays plain MIIO and gets no
 * other id of service 91.
 *
 * Pure: no ESP-IDF, no lock and no clock of its own. miot_uart.c calls every function with its own
 * lock held, from the engine's callbacks and from its pump; the rest of the image goes through the
 * miot_uart_ext_* functions, which take that lock. */
#include "autocurve_sync.h"
#include "miot_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MIOT_EXT_SIID 91u
#define MIOT_EXT_VERSION 1
/* Completion ids of service 91 requests carry this bit; the tickets of miot_uart never do. Bit 30
 * marks this module's own requests, the others are its users' (autocurve_link). */
#define MIOT_EXT_TAG 0x80000000u
#define MIOT_EXT_OWN 0x40000000u
#define MIOT_EXT_USER_MASK 0x3fffffffu

/* 91:2 */
enum {
  MIOT_EXT_CAP_PAIRING = 1,
  MIOT_EXT_CAP_CURVES = 2,
  MIOT_EXT_CAP_PM = 4,
  MIOT_EXT_CAP_SENSOR_FAN = 8,
  MIOT_EXT_CAP_SENSOR_SERIAL = 16,
  /* 91:20 also takes `"<timeout_s>"` alone: an admin's commissioning window, whose code the unit
   * does not know, shown as a timer and a Matter mark over the normal screen (§4). */
  MIOT_EXT_CAP_WINDOW_TIMER = 32,
  /* 91:21, Identify: a short beep and the panel blinking for N s (0-600), 0 stops. */
  MIOT_EXT_CAP_IDENTIFY = 64,
};

/* Result codes of docs/MIIO_EXTENSIONS.md section 3. */
#define MIOT_EXT_UNSUPPORTED (-4003)
#define MIOT_EXT_OUT_OF_RANGE (-4005)
#define MIOT_EXT_BUSY (-4004)
#define MIOT_EXT_STALE (-4006)

typedef enum {
  MIOT_EXT_UNKNOWN = 0, /* not yet asked since the MCU's last start */
  MIOT_EXT_PROBING,
  MIOT_EXT_ARMED,  /* answered 91:1 with a version: this project's firmware */
  MIOT_EXT_ABSENT, /* an error or no answer: plain MIIO */
} miot_ext_state_t;

/* What the MCU told about itself (91:2-91:13). `has_*` false: not reported, or -4004. */
typedef struct {
  bool read; /* the read after arming answered */
  uint32_t caps;
  bool has_faults, has_image, has_pm1, has_pm10;
  uint16_t faults; /* bit n = FaultCode n; this MCU sets 0, 1, 2, 3 and 5 only */
  uint32_t image_len, image_crc32;
  char version[24];   /* "<major>.<minor>.<patch>+<build>", empty until read */
  char uid[25];       /* 24 hex digits, empty until read */
  char sensor[4];     /* "H42", "H43" or "H44", empty until its first frame */
  int32_t sensor_fan; /* 91:12 in the sensor's own units, -1 absent */
  char serial[21];    /* the particle sensor's 20 hex digits, empty while absent */
  int32_t pm1, pm10;
} miot_ext_info_t;

/* One request of a user (autocurve_link): its tag without MIOT_EXT_TAG, how it ended, and the
 * MCU's code for its single property (0 accepted). */
typedef struct {
  uint32_t tag;
  miot_outcome_t outcome;
  int32_t code;
} miot_ext_result_t;

/* Queues one request outside the public schema with `tag` as its completion id. */
typedef bool (*miot_ext_enqueue_t)(void *ctx, miot_operation_t op, const miot_property_t *values,
                                   size_t count, uint32_t tag);

void miot_ext_init(void);
/* The MCU (re)started (its `model` line, the end of an update) or the link was lost: what it held
 * in RAM is gone, it is asked again, and a pairing code that is still wanted is sent again. */
void miot_ext_restart(void);
/* The pump: the probe, the information read after arming, the pairing code. */
void miot_ext_tick(uint32_t now, miot_ext_enqueue_t enqueue, void *ctx);
/* A value of service 91 from a result or `properties_changed`. */
void miot_ext_property(const miot_property_t *property, uint32_t now);
/* A completion. Returns false when the request is not one of service 91. */
bool miot_ext_complete(const miot_request_t *request, miot_outcome_t outcome,
                       const int32_t *status);

miot_ext_state_t miot_ext_state(void);
/* Counts the armings and the losses of one: a change is a new session for the curve. */
uint32_t miot_ext_generation(void);
void miot_ext_info(miot_ext_info_t *out);

/* The pairing code of an open commissioning window, for at most timeout_s (1-900); NULL hides it.
 * Checked as section 4 asks: false for a manual code or payload that the MCU would refuse. */
bool miot_ext_pairing(const char *qr, const char *manual, uint16_t timeout_s, uint32_t now);

/* Identify for `seconds` (clamped to 600) from `now`, 0 stops it: 91:21 to an MCU with bit 64.
 * Sent again with what is left when the MCU restarts or the request is lost. */
void miot_ext_identify(uint16_t seconds, uint32_t now);

/* 91:30 parsed; true once for each new value, *out is the latest. */
bool miot_ext_take_curve(autocurve_report_t *out);
bool miot_ext_take_result(miot_ext_result_t *out);
/* Parses the value of 91:30 (with its quotes). */
bool miot_ext_parse_curve(const char *value, autocurve_report_t *out);

#ifdef __cplusplus
}
#endif
