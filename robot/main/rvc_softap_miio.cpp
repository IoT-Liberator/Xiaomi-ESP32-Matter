#include "rvc_softap_miio.h"
#include "../../components/xiaomi/onboarding_rpc.h"
#include "miio_wire.h"
#ifdef RVC_SOFTAP_OWNER
#include "miot_product.h"
#include <esp_app_desc.h>
#endif
#include <cstdio>
#include <memory>
#include <new>

namespace rvc_softap::miio {
namespace {
using xiaomi_rpc::field;

// Remove the parsed copies as well as the datagram's plaintext. In particular,
// no transient binding fields enter the journal or the response.
void ClearValues(cJSON *item) {
  for (; item; item = item->next) {
    if (item->valuestring)
      wifi_broker::Wipe(item->valuestring, strlen(item->valuestring));
    if (item->child)
      ClearValues(item->child);
  }
}

struct Scratch {
  char json[MIIO_JSON_MAX + 1];
  Offer offer{};
  ~Scratch() { wifi_broker::Wipe(this, sizeof(*this)); }
};

template <size_t N> bool Text(const cJSON *item, std::array<uint8_t, N> &out, uint8_t &size) {
  if (!cJSON_IsString(item))
    return false;
  size_t n = strlen(item->valuestring);
  if (n > N)
    return false;
  memcpy(out.data(), item->valuestring, n);
  size = static_cast<uint8_t>(n);
  return true;
}

bool Config(const cJSON *request, deployment_region::Code region, Offer &offer) {
  const auto *params = field(request, "params");
  if (strcmp(field(request, "method")->valuestring, "miIO.config_router") ||
      !cJSON_IsObject(params))
    return false;

  // cJSON represents numbers as doubles. Never round an account identifier.
  const auto *uid = field(params, "uid");
  if (!cJSON_IsNumber(uid) || uid->valuedouble < 1 || uid->valuedouble > 9007199254740991.0 ||
      floor(uid->valuedouble) != uid->valuedouble)
    return false;
  offer.account = static_cast<uint64_t>(uid->valuedouble);
  auto &wifi = offer.wifi;
  if (!Text(field(params, "ssid"), wifi.ssid, wifi.ssid_size) ||
      !Text(field(params, "passwd"), wifi.password, wifi.password_size))
    return false;

  // As with FE95, use the device's retained region when omitted. The
  // separate wifi_config.cc field must not override its radio policy.
  if (const auto *country = field(params, "country_domain")) {
    if (!cJSON_IsString(country) || strlen(country->valuestring) != region.size())
      return false;
    memcpy(region.data(), country->valuestring, region.size());
  }
  offer.region = region;
  if (const auto *gmt = field(params, "gmt_offset")) {
    if (!cJSON_IsNumber(gmt) || gmt->valuedouble != gmt->valueint)
      return false;
    offer.gmt_offset_seconds = gmt->valueint;
  }
  wifi_broker::State check{};
  bool valid = Apply(offer, check);
  wifi_broker::Wipe(&check, sizeof(check));
  return valid;
}

// cJSON returns C strings. A JSON-encoded NUL would silently shorten one.
bool EmbeddedNul(const char *json) {
  for (const char *p = json; *p; ++p) {
    if (*p == '\\' && p[1]) {
      if (!strncmp(++p, "u0000", 5))
        return true;
    }
  }
  return false;
}
} // namespace

bool Session::Begin(uint64_t did, const std::array<uint8_t, 16> &setup_key,
                    deployment_region::Code region) {
  End();
  if (!did || setup_key == decltype(key_){} || !deployment_region::Find(region))
    return false;
  did_ = did;
  key_ = setup_key;
  region_ = region;
  return true;
}

void Session::End() {
  wifi_broker::Wipe(key_.data(), key_.size());
  did_ = 0;
  region_ = {};
}

provider::Result Session::Exchange(uint32_t now, uint8_t *packet, size_t received, size_t capacity,
                                   size_t &reply, Offer &verified) {
  using provider::Result;
  reply = 0;
  if (!did_ || !packet || capacity < MIIO_PACKET_MAX || received > MIIO_PACKET_MAX)
    return Result::Ignore;
  std::unique_ptr<Scratch> scratch(new (std::nothrow) Scratch);
  uint32_t stamp;
  if (!scratch || !miio_decode(key_.data(), did_, packet, received, &stamp, scratch->json) ||
      !miio_timestamp_valid(now, stamp) || EmbeddedNul(scratch->json))
    return Result::Ignore;
  uint32_t id;
  cJSON *request = xiaomi_rpc::parse_request(scratch->json, id);
  if (!request)
    return Result::Ignore;
#ifdef RVC_SOFTAP_OWNER
  // Only public product information is available before Wi-Fi setup.
  // Never dispatch an AP request to LAN, Cloud, Matter, OTA or the MCU.
  if (!strcmp(field(request, "method")->valuestring, "miIO.info")) {
    ClearValues(request);
    cJSON_Delete(request);
    const char *version = esp_app_get_description()->version;
    uint32_t number;
    if (!xiaomi_version_number(version, &number))
      return Result::Ignore;
    const int n =
        snprintf(scratch->json, sizeof(scratch->json),
                 R"({"id":%u,"result":{"model":"%s","fw_ver":"%s","hw_ver":"esp32","life":%u}})",
                 unsigned(id), MIOT_PRODUCT_MODEL, version, unsigned(now));
    if (n <= 0 || size_t(n) >= sizeof(scratch->json))
      return Result::Ignore;
    reply = miio_encode(key_.data(), did_, now, scratch->json, packet);
    return reply ? Result::Reply : Result::Ignore;
  }
#endif
  const bool valid = Config(request, region_, scratch->offer);
  ClearValues(request);
  cJSON_Delete(request);
  if (!valid)
    return Result::Ignore;

  // Acknowledge receipt only. The broker owns staging, rollback and commit.
  char ack[64];
  int length = snprintf(ack, sizeof(ack), R"({"id":%u,"result":["ok"]})", unsigned(id));
  if (length <= 0 || size_t(length) >= sizeof(ack))
    return Result::Ignore;
  reply = miio_encode(key_.data(), did_, now, ack, packet);
  if (!reply)
    return Result::Ignore;
  verified = scratch->offer;
  End();
  return Result::Authorized;
}
} // namespace rvc_softap::miio
