#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
bool xiaomi_version_number(const char *version, uint32_t *number);
bool xiaomi_lan_ota_url(const char *url);
/* Only the authenticated LAN caller may host its update. NULL denotes Cloud. */
bool xiaomi_lan_ota_target(const char *url, const char *lan_peer);
/* The DHCP host name the stock firmware gives: the model with dots as dashes, `_mibt`, and the
 * last two bytes of the station address in upper-case hex (zhimi-airpurifier-mb3_mibt314D).
 * False, and an empty name, if it does not fit. */
bool xiaomi_hostname(const char *model, const uint8_t mac[6], char *name, size_t size);
bool miio_json_bounded(const char *json);
bool miio_timestamp_valid(uint32_t now, uint32_t timestamp);
#define MIIO_REPLAY_SLOTS 64
typedef struct {
  uint32_t peer, id, seen;
  bool used;
  uint8_t mic[16];
} miio_replay_entry_t;
typedef enum { MIIO_REQUEST_NEW, MIIO_REQUEST_DUPLICATE, MIIO_REQUEST_FULL } miio_replay_result_t;
/* Called only after MIC, timestamp and JSON validation; entries expire after 120s. A repetition
 * is the same datagram (its MIC). A request id used again in a new datagram is a new request:
 * clients such as python-miio count their ids from 1 in every process. */
miio_replay_result_t miio_replay_admit(miio_replay_entry_t entries[MIIO_REPLAY_SLOTS],
                                       uint32_t peer, uint32_t id, uint32_t now,
                                       const uint8_t mic[16]);
#ifdef __cplusplus
}
#endif
