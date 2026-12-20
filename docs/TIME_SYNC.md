# Time synchronization (SNTP)

## When it runs

The [service plan](SERVICE_LIFECYCLE.md#time) starts the clock service when a
consumer needs it and the station has an address. The first window lasts up
to 30 seconds. A successful sync ends the demand early. If time is still
missing, the next 30-second window starts 300 seconds after the station
obtained its address. The LAN service can run between and during retries.

Purifiers can use UTC supplied by the Matter controller for schedules and
Cloud. Time zone and daylight saving settings are separate from UTC.
MJSTG1 requires a successful SNTP sync in the current boot before starting
Xiaomi Cloud. Losing the link keeps a synchronized clock valid. The Matter
OTA requestor can operate without a valid clock.

## How the component selects servers

1. After TCP/IP initialization and before Wi-Fi starts, `time_sync_init()`
   enables reception of DHCP-provided server addresses when configured.
   The SNTP client remains idle until requested.
2. lwIP processes DHCPv4 option 42 in the ACK before `IP_EVENT_STA_GOT_IP`.
   Put numeric servers from the lease first and fill the remaining slots
   with configured fallback names. Without option 42, slot zero gets the
   first fallback immediately. lwIP can delay the first packet by up to
   5 seconds and wait 15 seconds for a reply. If a DHCP server stays
   silent, lwIP can try a fallback within the same 30-second window.
3. On IPv6-only links with DHCPv6 NTP support, stateless DHCPv6 can deliver
   servers after the address event. Allow `APP_SNTP_DHCP_TIMEOUT_MS` for
   that reply. A new IPv4 address ends this wait and triggers the IPv4
   decision. Without DHCPv6 NTP support, use fallback names immediately.
4. Losing IPv4 leaves an active IPv6 link available. When the station
   disconnects, stop SNTP and clear both names and addresses. A new lease
   can omit option 42. A previous station's server or the cached DNS
   address of a fallback name must never count as a DHCP offer.

## Configuration

Under **Time synchronization (SNTP)**, the `APP_SNTP_DHCP4_ENABLE` and
`APP_SNTP_DHCP6_ENABLE` switches select eligible address families.
`APP_SNTP_SMOOTH_SYNC` requests gradual adjustment. A disabled Kconfig
boolean is absent from `sdkconfig.h` and is treated as off.

The ESP-IDF 6.0.3 builds use `CONFIG_LWIP_DHCP_GET_NTP_SRV=y` and
`CONFIG_LWIP_SNTP_MAX_SERVERS=3`. The defaults for
`APP_SNTP_FALLBACK_SERVER_1`, `_2` and `_3` are `pool.ntp.org`,
`time.google.com` and `time.cloudflare.com`. The default DHCPv6 discovery
timeout is 15000 ms. DHCPv6 NTP provisioning requires both
`LWIP_IPV6_DHCP6` and `LWIP_DHCP6_GET_NTP_SRV` in lwIP.

## API

The [public header](../components/time_sntp/time_sntp.h) exposes the
following operations.

- `time_sync_init()` registers network event handlers and arms DHCP reception.
- `time_sync_demand(bool)` requests or releases the client.
  `time_sync_demanded()` reports the request, independent of packet activity.
- `time_sync_sntp_valid()` records a successful SNTP callback in this boot.
- `time_sync_is_valid()` accepts either an SNTP sync or a valid Matter clock.
  `time_sync_wait_valid(timeout_ms)` waits for either source.
- `time_sync_resync()` requests a fresh SNTP sync on a connected link.

## Checking server selection on a test network

On an isolated network with a DHCP server and a reachable NTP service,
configure DHCP option 42 to advertise the IPv4 address of that service.
For DHCPv6 use a server and client build with DHCPv6 NTP support. Use a
fresh lease when changing options so the previous offer cannot affect
the observation.

With informational logging enabled, check for `Starting SNTP with DHCP`.
Repeat without option 42 and check for `Applying fallback SNTP servers`
during the first service tick after IPv4 acquisition. Confirm
`SNTP time sync complete` separately from server selection.
