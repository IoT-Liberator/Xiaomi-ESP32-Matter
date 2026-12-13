#include "xiaomi_policy.h"
#include <stddef.h>
#include <string.h>

bool xiaomi_version_number(const char *s, uint32_t *value) {
  if (!s || !value)
    return false;
  *value = 0;
  for (int component = 0; component < 3; ++component) {
    if (*s < '0' || *s > '9' || (*s == '0' && s[1] >= '0' && s[1] <= '9'))
      return false;
    unsigned part = 0;
    while (*s >= '0' && *s <= '9') {
      part = part * 10 + (unsigned)(*s++ - '0');
      if (part > 999)
        return false;
    }
    *value = *value * 1000 + part;
    if (component < 2 && *s++ != '.')
      return false;
  }
  return *s == 0 && *value != 0;
}
bool xiaomi_lan_ota_url(const char *url) {
  if (!url || strlen(url) >= 256 || strncmp(url, "http://", 7))
    return false;
  for (const char *p = url; *p; ++p)
    if ((unsigned char)*p <= 32 || (unsigned char)*p >= 127 || *p == '@' || *p == '#' || *p == '\\')
      return false;
  const char *p = url + 7;
  unsigned octets[4];
  for (unsigned i = 0; i < 4; ++i) {
    if (*p < '0' || *p > '9' || (*p == '0' && p[1] >= '0' && p[1] <= '9'))
      return false;
    unsigned value = 0;
    while (*p >= '0' && *p <= '9') {
      value = value * 10 + (unsigned)(*p++ - '0');
      if (value > 255)
        return false;
    }
    octets[i] = value;
    if (i < 3 && *p++ != '.')
      return false;
  }
  if (*p == ':') {
    ++p;
    if (*p < '0' || *p > '9')
      return false;
    unsigned port = 0;
    while (*p >= '0' && *p <= '9') {
      port = port * 10 + (unsigned)(*p++ - '0');
      if (port > 65535)
        return false;
    }
    if (!port)
      return false;
  }
  if (*p != '/')
    return false;
  return octets[0] == 10 || (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) ||
         (octets[0] == 192 && octets[1] == 168);
}
bool xiaomi_lan_ota_target(const char *url, const char *lan_peer) {
  if (!lan_peer || !xiaomi_lan_ota_url(url))
    return false;
  const char *host = url + 7;
  size_t length = strcspn(host, ":/");
  return strlen(lan_peer) == length && !memcmp(host, lan_peer, length);
}
bool miio_json_bounded(const char *json) {
  if (!json)
    return false;
  unsigned depth = 0;
  bool quoted = false, escaped = false;
  for (const char *p = json; *p; ++p) {
    if (escaped) {
      escaped = false;
      continue;
    }
    if (quoted && *p == '\\') {
      escaped = true;
      continue;
    }
    if (*p == '"') {
      quoted = !quoted;
      continue;
    }
    if (!quoted && (*p == '{' || *p == '[') && ++depth > 5)
      return false;
    if (!quoted && (*p == '}' || *p == ']')) {
      if (!depth)
        return false;
      --depth;
    }
  }
  return !depth && !quoted;
}
bool miio_timestamp_valid(uint32_t now, uint32_t timestamp) {
  uint32_t elapsed = now - timestamp;
  return elapsed <= 30 || elapsed >= UINT32_MAX - 29;
}
miio_replay_result_t miio_replay_admit(miio_replay_entry_t entries[MIIO_REPLAY_SLOTS],
                                       uint32_t peer, uint32_t id, uint32_t now,
                                       const uint8_t mic[16]) {
  miio_replay_entry_t *slot = NULL;
  for (size_t i = 0; i < MIIO_REPLAY_SLOTS; ++i) {
    miio_replay_entry_t *entry = &entries[i];
    if (entry->used && now - entry->seen <= 120 && !memcmp(entry->mic, mic, 16))
      return MIIO_REQUEST_DUPLICATE;
    if (!entry->used || now - entry->seen > 120)
      slot = entry;
  }
  if (!slot)
    return MIIO_REQUEST_FULL;
  *slot = (miio_replay_entry_t){.peer = peer, .id = id, .seen = now, .used = true};
  memcpy(slot->mic, mic, 16);
  return MIIO_REQUEST_NEW;
}

bool xiaomi_hostname(const char *model, const uint8_t mac[6], char *name, size_t size) {
  static const char hex[] = "0123456789ABCDEF";
  size_t n = 0;
  if (!name || !size)
    return false;
  name[0] = 0;
  if (!model || !mac || !*model)
    return false;
  for (const char *c = model; *c; ++c) {
    if (n + 1 >= size)
      return (name[0] = 0, false);
    name[n++] = *c == '.' ? '-' : *c;
  }
  const char tail[] = {'_',
                       'm',
                       'i',
                       'b',
                       't',
                       hex[mac[4] >> 4],
                       hex[mac[4] & 15],
                       hex[mac[5] >> 4],
                       hex[mac[5] & 15]};
  if (n + sizeof(tail) >= size)
    return (name[0] = 0, false);
  for (size_t i = 0; i < sizeof(tail); ++i)
    name[n++] = tail[i];
  name[n] = 0;
  return true;
}
