#include "xiaomi_ots.h"
#include "decimal64.h"
#include <cJSON.h>
#include <stdio.h>
#include <string.h>

static uint16_t be16(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] << 8 | p[1]); }
static bool header(const uint8_t *p) {
  return p[0] == 1 && p[3] == 0 && p[4] == 0 && p[5] <= 7 && be16(p + 6) <= XIAOMI_OTS_PAYLOAD_MAX;
}
void xiaomi_ots_stream_reset(xiaomi_ots_stream_t *s) {
  if (s)
    memset(s, 0, sizeof(*s));
}
bool xiaomi_ots_stream_feed(xiaomi_ots_stream_t *s, const uint8_t *data, size_t size,
                            xiaomi_ots_receive_t receive, void *context) {
  if (!s || s->failed || (!data && size) || !receive)
    return false;
  while (size) {
    size_t target = s->used < 8 ? 8 : 8u + be16(s->bytes + 6);
    size_t take = target - s->used;
    if (take > size)
      take = size;
    memcpy(s->bytes + s->used, data, take);
    s->used += take;
    data += take;
    size -= take;
    if (s->used < 8)
      continue;
    if (!header(s->bytes)) {
      s->failed = true;
      return false;
    }
    target = 8u + be16(s->bytes + 6);
    if (s->used == target) {
      s->bytes[target] = 0;
      xiaomi_ots_record_t record = {be16(s->bytes + 1), s->bytes[5], s->bytes + 8, target - 8};
      if (!receive(context, &record)) {
        s->failed = true;
        return false;
      }
      /* Do not retain credential-bearing payloads after consumption. */
      memset(s->bytes, 0, s->used);
      s->used = 0;
    }
  }
  return true;
}
size_t xiaomi_ots_encode(uint16_t id, uint8_t type, const void *payload, size_t size,
                         uint8_t *output, size_t capacity) {
  if (type > 7 || size > XIAOMI_OTS_PAYLOAD_MAX || (!payload && size) || !output ||
      capacity < size + 8)
    return 0;
  if (size)
    memmove(output + 8, payload, size);
  output[0] = 1;
  output[1] = (uint8_t)(id >> 8);
  output[2] = (uint8_t)id;
  output[3] = output[4] = 0;
  output[5] = type;
  output[6] = (uint8_t)(size >> 8);
  output[7] = (uint8_t)size;
  return size + 8;
}
size_t xiaomi_ots_login(const char *model, uint8_t output[24]) {
  if (!model || !output)
    return 0;
  size_t n = strlen(model);
  if (!n || n > 23)
    return 0;
  for (size_t i = 0; i < n; ++i)
    if ((unsigned char)model[i] < 33 || (unsigned char)model[i] > 126)
      return 0;
  output[0] = (uint8_t)n;
  memcpy(output + 1, model, n);
  return n + 1;
}
static bool challenge_valid(const char *p) {
  if (!p)
    return false;
  size_t n = strlen(p);
  if (!n || n > 32)
    return false;
  for (size_t i = 0; i < n; ++i)
    if ((unsigned char)p[i] < 32 || (unsigned char)p[i] > 126)
      return false;
  return true;
}
static void erase(void *data, size_t size) {
  volatile uint8_t *p = data;
  while (size--)
    *p++ = 0;
}
bool xiaomi_ots_verify_json(uint64_t did, const char *challenge, xiaomi_ots_sign_t sign,
                            void *context, char *output, size_t capacity) {
  if (!did || !challenge_valid(challenge) || !sign || !output || !capacity)
    return false;
  output[0] = 0;
  uint8_t transcript[64] = {0}, digest[32] = {0};
  memcpy(transcript + 32, challenge, strlen(challenge));
  bool ok = sign(context, transcript, digest);
  if (ok) {
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char base64[45];
    size_t written = 0;
    for (size_t i = 0; i < 32; i += 3) {
      uint32_t v = (uint32_t)digest[i] << 16;
      if (i + 1 < 32)
        v |= (uint32_t)digest[i + 1] << 8;
      if (i + 2 < 32)
        v |= digest[i + 2];
      base64[written++] = alphabet[(v >> 18) & 63];
      base64[written++] = alphabet[(v >> 12) & 63];
      base64[written++] = i + 1 < 32 ? alphabet[(v >> 6) & 63] : '=';
      base64[written++] = i + 2 < 32 ? alphabet[v & 63] : '=';
    }
    base64[written] = 0;
    char did_text[DECIMAL64_SIZE];
    decimal_u64(did_text, sizeof(did_text), did);
    int n = snprintf(output, capacity, "{\"did\":%s,\"sign\":\"%s\"}", did_text, base64);
    ok = n > 0 && (size_t)n < capacity;
    erase(base64, sizeof(base64));
  }
  erase(transcript, sizeof(transcript));
  erase(digest, sizeof(digest));
  if (!ok)
    output[0] = 0;
  return ok;
}
xiaomi_ots_ack_t xiaomi_ots_login_ack(const uint8_t *data, size_t size, char challenge[33]) {
  if (!data || !challenge || !size || size > 256)
    return XIAOMI_OTS_REJECTED;
  challenge[0] = 0;
  if (size == 1 && data[0] == 0)
    return XIAOMI_OTS_ACCEPTED;
  char json[257];
  memcpy(json, data, size);
  json[size] = 0;
  /* Login acknowledgements are flat objects. Bound recursion before cJSON parses. */
  bool quoted = false, escaped = false;
  unsigned depth = 0;
  for (size_t i = 0; i < size; ++i) {
    char c = json[i];
    if (!c || (unsigned char)c < 32 || (unsigned char)c > 126)
      return XIAOMI_OTS_REJECTED;
    if (escaped) {
      /* A challenge is printable ASCII; reject escaped NUL and ambiguous encodings. */
      if (c == 'u')
        return XIAOMI_OTS_REJECTED;
      escaped = false;
    } else if (quoted && c == '\\')
      escaped = true;
    else if (c == '"')
      quoted = !quoted;
    else if (!quoted && (c == '{' || c == '[')) {
      if (++depth > 1 || c == '[')
        return XIAOMI_OTS_REJECTED;
    } else if (!quoted && (c == '}' || c == ']')) {
      if (!depth)
        return XIAOMI_OTS_REJECTED;
      --depth;
    }
  }
  if (quoted || depth)
    return XIAOMI_OTS_REJECTED;
  const char *end;
  cJSON *root = cJSON_ParseWithOpts(json, &end, true);
  xiaomi_ots_ack_t result = XIAOMI_OTS_REJECTED;
  if (!cJSON_IsObject(root))
    goto done;
  unsigned fields = 0;
  for (cJSON *p = root->child; p; p = p->next) {
    if (++fields > 8)
      goto done;
    for (cJSON *q = root->child; q != p; q = q->next)
      if (!strcmp(p->string, q->string))
        goto done;
  }
  cJSON *code = cJSON_GetObjectItemCaseSensitive(root, "code");
  if (!cJSON_IsNumber(code))
    goto done;
  if (code->valuedouble == 0)
    result = XIAOMI_OTS_ACCEPTED;
  else if (code->valuedouble == 1) {
    cJSON *suite = cJSON_GetObjectItemCaseSensitive(root, "sign_suite");
    cJSON *random = cJSON_GetObjectItemCaseSensitive(root, "cloud_random");
    if (cJSON_IsNumber(suite) && suite->valuedouble == 1 && cJSON_IsString(random) &&
        challenge_valid(random->valuestring)) {
      strcpy(challenge, random->valuestring);
      result = XIAOMI_OTS_CHALLENGE;
    }
  }
done:
  cJSON_Delete(root);
  return result;
}
void xiaomi_ots_sync_request(uint64_t milliseconds, uint8_t output[16]) {
  memset(output, 0, 16);
  for (unsigned i = 0; i < 8; ++i)
    output[7 - i] = (uint8_t)(milliseconds >> (i * 8));
}
bool xiaomi_ots_sync_ack(const uint8_t *data, size_t size, uint64_t *milliseconds) {
  if (!data || size != 16 || !milliseconds)
    return false;
  uint64_t value = 0;
  for (unsigned i = 8; i < 16; ++i)
    value = (value << 8) | data[i];
  *milliseconds = value;
  return true;
}
bool xiaomi_ots_ack_matches(const xiaomi_ots_record_t *r, uint16_t id, uint8_t type) {
  return r && r->id == id && r->type == type;
}
