#include "xiaomi_property_report.h"
#include "decimal64.h"
#include <cJSON.h>
#include <cmath>
#include <cstdio>
#include <cstring>
uint64_t XiaomiPropertyReport::digest(const char *json) {
  uint64_t hash = UINT64_C(14695981039346656037);
  for (; *json; ++json)
    hash = (hash ^ static_cast<uint8_t>(*json)) * UINT64_C(1099511628211);
  return hash ? hash : 1;
}
void XiaomiPropertyReport::reset() {
  memset(mAcknowledged, 0, sizeof(mAcknowledged));
  memset(mSent, 0, sizeof(mSent));
  mCount = mCursor = 0;
}
void XiaomiPropertyReport::acknowledge(bool success) {
  if (success)
    for (size_t i = 0; i < mCount; ++i)
      mAcknowledged[mSent[i].index] = mSent[i].json;
  memset(mSent, 0, sizeof(mSent));
  mCount = 0;
}
bool XiaomiPropertyReport::build(uint64_t did, uint32_t id, char *output, size_t capacity) {
  if (!did || !id || !output || !mRead || mCount || capacity < 128)
    return false;
  output[0] = 0;
  if (capacity > JsonSize)
    capacity = JsonSize;
  char did_text[DECIMAL64_SIZE];
  decimal_u64(did_text, sizeof(did_text), did);
  cJSON *root = cJSON_CreateObject();
  cJSON *params = root ? cJSON_AddArrayToObject(root, "params") : nullptr;
  if (!params || !cJSON_AddNumberToObject(root, "id", id) ||
      !cJSON_AddStringToObject(root, "method", "properties_changed")) {
    cJSON_Delete(root);
    return false;
  }
  for (size_t offset = 0; offset < MaxProperties && mCount < MaxBatch; ++offset) {
    size_t index = (mCursor + offset) % MaxProperties;
    Value value{};
    if (!mRead(mContext, index, value) || !value.siid || !value.piid ||
        !memchr(value.json, 0, sizeof(value.json)) || digest(value.json) == mAcknowledged[index])
      continue;
    /* Source contract is scalar; reject containers before invoking a recursive parser. */
    if (value.json[0] != '"' && value.json[0] != '-' &&
        (value.json[0] < '0' || value.json[0] > '9') && strcmp(value.json, "true") &&
        strcmp(value.json, "false"))
      continue;
    const char *end;
    cJSON *scalar = cJSON_ParseWithOpts(value.json, &end, true);
    if ((!cJSON_IsString(scalar) && !cJSON_IsNumber(scalar) && !cJSON_IsBool(scalar)) ||
        (cJSON_IsNumber(scalar) && !std::isfinite(scalar->valuedouble))) {
      cJSON_Delete(scalar);
      continue;
    }
    cJSON_Delete(scalar);
    scalar = cJSON_CreateRaw(value.json); // Preserve validated scalar escapes exactly.
    cJSON *item = cJSON_CreateObject();
    if (!scalar || !item || !cJSON_AddStringToObject(item, "did", did_text) ||
        !cJSON_AddNumberToObject(item, "siid", value.siid) ||
        !cJSON_AddNumberToObject(item, "piid", value.piid)) {
      cJSON_Delete(item);
      cJSON_Delete(scalar);
      break;
    }
    if (!cJSON_AddItemToObject(item, "value", scalar)) {
      cJSON_Delete(scalar);
      cJSON_Delete(item);
      break;
    }
    if (!cJSON_AddItemToArray(params, item)) {
      cJSON_Delete(item);
      break;
    }
    if (!cJSON_PrintPreallocated(root, output, capacity, false)) {
      cJSON_Delete(cJSON_DetachItemViaPointer(params, item));
      break;
    }
    mSent[mCount].index = index;
    mSent[mCount++].json = digest(value.json);
  }
  bool ok = mCount && cJSON_PrintPreallocated(root, output, capacity, false);
  cJSON_Delete(root);
  if (ok)
    mCursor = (mSent[mCount - 1].index + 1) % MaxProperties;
  else {
    acknowledge(false);
    output[0] = 0;
  }
  return ok;
}
