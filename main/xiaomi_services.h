#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* The services are started and stopped by main/service_manager.c only
 * (docs/SERVICE_LIFECYCLE.md), after Matter has initialized the sole Wi-Fi owner. */
/* All of these run on the xiaomi task only (main/app_main.c), which polls the running services
 * every 20 ms: a start or a stop takes effect at once. */
/* MIIO on the LAN. The poll answers up to four waiting datagrams; true if it answered one. */
bool xiaomi_lan_start(void);
void xiaomi_lan_stop(void);
bool xiaomi_lan_poll(void);
/* The MIIO LAN service runs with the unit's identity and token. */
bool xiaomi_lan_serving(void);
/* Since the start it answered a request authenticated with the unit's token. */
bool xiaomi_lan_answered(void);
/* The Cloud session: the poll runs one step of its transport, then a request of the session if
 * one waits; true while it connects or is connected. A stop closes the session. */
bool xiaomi_cloud_start(void);
/* The Cloud could start: an enrollment with an account, the switch on and a token, and the
 * factory DID stored for it. Allocates nothing. */
bool xiaomi_cloud_identity_ready(void);
void xiaomi_cloud_stop(void);
bool xiaomi_cloud_poll(void);
bool xiaomi_cloud_running(void);
bool xiaomi_cloud_online(void);
/* `same_version`: accept the running version again, never an older one. */
bool xiaomi_ota_start(const char *url, const char *md5, bool same_version);
bool xiaomi_xdumper_start(const char *url, const char *md5);
const char *xiaomi_ota_state(void);
unsigned xiaomi_ota_progress(void);
#ifdef __cplusplus
}
#endif
