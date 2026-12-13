#pragma once

// Shared request envelope for Xiaomi RPC. Only the authenticated LAN transport supplies
// a peer. An absent peer or unreadable factory record never exposes the onboarding payload.
#include "../../main/matter_factory.h"
#include "../../main/xiaomi_policy.h"
#include <cJSON.h>
#include <cmath>
#include <cstring>

namespace xiaomi_rpc {
// Reject ambiguous/duplicate JSON keys, excessive nesting and trailing input.
inline bool json_shape(const cJSON *node, unsigned depth = 0) {
  if (!node || depth > 4)
    return false;
  if (cJSON_IsNumber(node) && !std::isfinite(node->valuedouble))
    return false;
  unsigned count = 0;
  for (const cJSON *child = node->child; child; child = child->next) {
    if (++count > 32 || !json_shape(child, depth + 1))
      return false;
    if (cJSON_IsObject(node)) {
      if (!child->string)
        return false;
      for (const cJSON *other = node->child; other != child; other = other->next)
        if (!strcmp(child->string, other->string))
          return false;
    }
  }
  return true;
}
inline const cJSON *field(const cJSON *object, const char *key) {
  return cJSON_GetObjectItemCaseSensitive(object, key);
}
inline bool integer(const cJSON *v, uint32_t max, uint32_t &out) {
  if (!cJSON_IsNumber(v) || v->valuedouble < 0 || v->valuedouble > max ||
      floor(v->valuedouble) != v->valuedouble)
    return false;
  out = (uint32_t)v->valuedouble;
  return true;
}
inline cJSON *error(int code, const char *message) {
  cJSON *r = cJSON_CreateObject(), *e = cJSON_CreateObject();
  if (!r || !e) {
    cJSON_Delete(r);
    cJSON_Delete(e);
    return nullptr;
  }
  cJSON_AddNumberToObject(e, "code", code);
  cJSON_AddStringToObject(e, "message", message);
  cJSON_AddItemToObject(r, "error", e);
  return r;
}
inline cJSON *result(cJSON *value) {
  cJSON *r = cJSON_CreateObject();
  if (!r || !value) {
    cJSON_Delete(r);
    cJSON_Delete(value);
    return nullptr;
  }
  cJSON_AddItemToObject(r, "result", value);
  return r;
}
inline cJSON *one_string(const char *s) {
  cJSON *a = cJSON_CreateArray();
  if (a)
    cJSON_AddItemToArray(a, cJSON_CreateString(s));
  return result(a);
}

// Xiaomi's backend owns binding. Authenticated LAN and Cloud callers receive
// an acknowledgment for these notices regardless of the supplied parameters.
inline bool is_binding_notice(const char *method) {
  return !strcmp(method, "miIO.bind_stat") || !strcmp(method, "user.bind_key");
}

using Renew = cJSON *(*)(const matter_onboarding_t &, const cJSON *);

// Only products that implement renewal pass a callback for their reset method.
inline cJSON *onboarding(const char *method, const cJSON *params, const char *lan_peer,
                         Renew renew = nullptr) {
  if (!lan_peer || (!renew && strcmp(method, "matter.get_onboarding")))
    return error(-32601, "Method not implemented");

  matter_onboarding_t record{};
  cJSON *reply = nullptr;
  if (!matter_factory_onboarding(&record)) {
    reply = error(-32601, "Method not implemented");
  } else if (renew) {
    reply = renew(record, params);
  } else if (auto *payload = cJSON_CreateObject()) {
    cJSON_AddStringToObject(payload, "qr", record.qr);
    cJSON_AddStringToObject(payload, "manual", record.manual);
    cJSON_AddNumberToObject(payload, "discriminator", record.discriminator);
    cJSON_AddBoolToObject(payload, "commissioned", record.fabrics != 0);
    cJSON_AddNumberToObject(payload, "fabrics", record.fabrics);
    reply = result(payload);
  }
  volatile char *secret = (volatile char *)&record;
  for (size_t i = 0; i < sizeof(record); ++i)
    secret[i] = 0;
  return reply;
}

inline cJSON *parse_request(const char *input, uint32_t &id) {
  if (!miio_json_bounded(input))
    return nullptr;
  const char *end;
  cJSON *request = cJSON_ParseWithOpts(input, &end, true);
  if (!cJSON_IsObject(request) || !json_shape(request) ||
      !cJSON_IsString(field(request, "method")) || !integer(field(request, "id"), INT32_MAX, id) ||
      !id) {
    cJSON_Delete(request);
    return nullptr;
  }
  return request;
}

inline bool request_id(const char *input, uint32_t *id) {
  if (!id)
    return false;
  auto *request = parse_request(input, *id);
  bool valid = request != nullptr;
  cJSON_Delete(request);
  return valid;
}

template <typename Dispatch>
inline bool handle(uint64_t did, const char *input, char *output, size_t capacity,
                   const char *lan_peer, Dispatch dispatch) {
  uint32_t id;
  cJSON *request = parse_request(input, id);
  if (!request)
    return false;
  const cJSON *method = field(request, "method");
  cJSON *reply = dispatch(did, method->valuestring, field(request, "params"), lan_peer);
  bool ok = false;
  if (reply) {
    cJSON_AddNumberToObject(reply, "id", id);
    ok = cJSON_PrintPreallocated(reply, output, capacity, false);
  }
  cJSON_Delete(reply);
  cJSON_Delete(request);
  return ok;
}
} // namespace xiaomi_rpc
