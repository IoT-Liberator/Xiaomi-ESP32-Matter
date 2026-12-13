#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Internal adapter for already-authenticated transports. Blocking; never call on
 * CHIP/BLE tasks. Serializes UART admission with LAN; does not authenticate input.
 * lan_peer is the authenticated UDP source IPv4; Cloud MUST pass NULL. */
bool xiaomi_rpc_request_id(const char *input, uint32_t *id);
/* True for a valid request whose method only reads (miIO.info, get_properties and the OTA
 * state): answering its datagram again changes nothing. */
bool xiaomi_rpc_request_reads_only(const char *input);
bool xiaomi_rpc_dispatch(uint64_t did, const char *input, char *output, size_t capacity,
                         const char *lan_peer);
#ifdef __cplusplus
}
struct cJSON;
// Adds to miIO.info or _otc.info what the stock firmware reports of the link, the MCU and the
// memory: ap {rssi} while associated, mcu_fw_ver once the MCU announced it, mmfree, ipflag,
// miio_ver. Never the network's ssid, bssid or netif.
bool xiaomi_info_link_fields(cJSON *object);
#endif
