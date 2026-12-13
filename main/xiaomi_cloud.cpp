#include "ble_policy.h"
#include "decimal64.h"
#include "deployment_region.h"
#if RVC_XIAOMI_CLOUD
#include "../products/mijia.vacuum.v2/cloud_report.h"
#include "sdkconfig.h"
#include "xiaomi_cloud_rvc.h"
#if CONFIG_ENABLE_OTA_REQUESTOR
#include "rvc_ota.h"
#endif
#else
#include "diag_journal.h"
#endif
#include "miot_product.h"
#include "storage_map.h"
#include "xiaomi_cloud_job.h"
#include "xiaomi_cloud_session.h"
#include "xiaomi_enrollment.h"
#include "xiaomi_event_report.h"
#include "xiaomi_identity.h"
#include "xiaomi_property_report.h"
#include "xiaomi_root.h"
#include "xiaomi_rpc.h"
#include "xiaomi_services.h"
#include <atomic>
#include <cJSON.h>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <esp_app_desc.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <esp_tls.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <new>
#include <nvs.h>
#include <sys/time.h>
extern "C" {
#if !RVC_XIAOMI_CLOUD
#include "mcu_link.h"
#include "service_report.h"
#endif
#include "time_sntp.h"
}
namespace {
/* The stock offer, in its order, when the factory PSK is present (stock 2.0.8, OTS connect):
 * TLS-PSK-WITH-AES-128-CBC-SHA and -256-CBC-SHA, then the four ECDHE-ECDSA suites. With a PSK
 * suite the factory key and the identity "DID=<decimal DID>" authenticate both ends; with an
 * ECDHE-ECDSA suite the Mijia Root authenticates the server and the login challenge the device.
 * The backend closed every session of the certificate-only offer right after the login
 * (Dormitor unit, 2026-12-10). */
constexpr int Ciphers[] = {0x008c, 0x008d, 0xc023, 0xc024, 0xc02b, 0xc02c, 0};

/* ESP-TLS configures either a CA or a PSK, never both, and its only hook into the client
 * configuration is the certificate bundle's. Both go on here: the Mijia Root as the only trust
 * anchor (verification stays required, as ESP-TLS sets it for a bundle) and the factory PSK. */
mbedtls_x509_crt mijia_root;
bool mijia_root_parsed;
esp_err_t attach_trust_and_psk(void *conf) {
  auto *config = static_cast<mbedtls_ssl_config *>(conf);
  if (!mijia_root_parsed) {
    mbedtls_x509_crt_init(&mijia_root);
    if (mbedtls_x509_crt_parse(&mijia_root, reinterpret_cast<const unsigned char *>(XiaomiRoot),
                               sizeof(XiaomiRoot)) != 0) {
      mbedtls_x509_crt_free(&mijia_root);
      ESP_LOGE("xiaomi_cloud", "Mijia Root parse failed");
      return ESP_FAIL;
    }
    mijia_root_parsed = true;
  }
  mbedtls_ssl_conf_authmode(config, MBEDTLS_SSL_VERIFY_REQUIRED);
  mbedtls_ssl_conf_ca_chain(config, &mijia_root, nullptr);
  if (!xiaomi_identity_conf_psk(config)) {
    ESP_LOGE("xiaomi_cloud", "Factory PSK not set");
    return ESP_FAIL;
  }
  return ESP_OK;
}
std::atomic<bool> online{false};
std::atomic<bool> started{false};
uint64_t now_ms() { return static_cast<uint64_t>(esp_timer_get_time() / 1000); }
void delay(unsigned ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }
bool network_ready() {
  auto *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t ip{};
  return netif && esp_netif_is_netif_up(netif) && esp_netif_get_ip_info(netif, &ip) == ESP_OK &&
         ip.ip.addr && time_sync_wait_valid(0);
}
struct Cloud {
  uint64_t did = 0, uid = 0;
  uint64_t enrollment_epoch = 0;
  uint8_t token[16]{};
  esp_tls_t *tls = nullptr;
  /* Held from the connection to its close, like the session's JSON scratch: an idle Cloud holds
   * only its state (Dormitor bench, 2026-12-09: 19.5 KB in one block never fit beside BLE). */
  static constexpr size_t RxSize = 1024;
  uint8_t *rx = nullptr;
  XiaomiPropertyReport reporter;
  XiaomiEventReport events;
  XiaomiUploads uploads;
  unsigned events_dropped = 0;
  XiaomiCloudJob job;
  XiaomiCloudSession session;
  Cloud()
      : reporter(this, sample), uploads(events, reporter), job(this, rpc),
        session(0, {this, write, xiaomi_identity_sign, info, submit, poll, cancel, report,
                    report_ack}) {}
  static bool submit(void *context, const char *request) {
    auto &self = *static_cast<Cloud *>(context);
    XiaomiEnrollmentLease lease(self.enrollment_epoch);
    return lease && self.job.submit(request);
  }
  static int poll(void *context, char *out, size_t capacity) {
    return static_cast<Cloud *>(context)->job.poll(out, capacity);
  }
  static void cancel(void *context) {
    auto &self = *static_cast<Cloud *>(context);
    self.job.cancel();
    self.reporter.reset();
  }
  static bool sample(void *, size_t index, XiaomiPropertyReport::Value &out) {
#if RVC_XIAOMI_CLOUD
    return rvc_rpc::sample(nullptr, index, out);
#else
    miot_mb3_value_t value;
    if (mcu_link_desynchronized() || !mcu_link_property_at(index, &out.siid, &out.piid, &value) ||
        value.reference_ms - value.updated_ms >= 180000)
      return false;
    static_assert(sizeof(out.json) >= sizeof(value.lexical));
    strcpy(out.json, value.lexical);
    return true;
#endif
  }
  static bool report(void *context, uint32_t id, char *out, size_t capacity) {
    auto &self = *static_cast<Cloud *>(context);
    timeval utc{};
    gettimeofday(&utc, nullptr); // The session runs only on a synchronized clock.
    return self.uploads.build(self.did, id, now_ms(), out, capacity,
                              static_cast<uint32_t>(utc.tv_sec));
  }
  static void report_ack(void *context, bool ok) {
    static_cast<Cloud *>(context)->uploads.acknowledge(ok);
  }
#if !RVC_XIAOMI_CLOUD
  /* UART engine callback: copy and return. Runs whether or not a session exists. */
  static void event(void *context, uint16_t siid, uint16_t eiid, const miot_property_t *arguments,
                    size_t count) {
    XiaomiEventReport::Argument list[XiaomiEventReport::MaxArguments];
    for (size_t i = 0; i < count && i < XiaomiEventReport::MaxArguments; ++i)
      list[i] = {arguments[i].piid, arguments[i].value};
    static_cast<Cloud *>(context)->events.push(siid, eiid, list, count, now_ms());
  }
#endif
  /* Transport task, between any two steps of it. */
  void expire_events() {
    events.expire(now_ms());
    unsigned dropped = events.dropped();
    if (dropped != events_dropped)
      ESP_LOGW("xiaomi_cloud", "%u MCU events not uploaded", dropped);
    events_dropped = dropped;
  }
  static bool write(void *context, const uint8_t *data, size_t size) {
    auto &self = *static_cast<Cloud *>(context);
    XiaomiEnrollmentLease lease(self.enrollment_epoch);
    if (!lease) {
      ESP_LOGW("xiaomi_cloud", "OTS write refused: the enrollment is held or changed");
      return false;
    }
    uint64_t deadline = now_ms() + 5000;
    while (size && now_ms() < deadline && xiaomi_enrollment().Current(self.enrollment_epoch)) {
      int n = esp_tls_conn_write(self.tls, data, size);
      if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE) {
        delay(20);
        continue;
      }
      if (n <= 0 || static_cast<size_t>(n) > size) {
        ESP_LOGW("xiaomi_cloud", "OTS write failed: %d (-0x%x)", n, n < 0 ? -n : n);
        return false;
      }
      data += n;
      size -= n;
    }
    if (size)
      ESP_LOGW("xiaomi_cloud", "OTS write: %u bytes left after 5 s or an enrollment change",
               (unsigned)size);
    return size == 0;
  }
  static bool info(void *context, uint32_t id, char *output, size_t capacity) {
    auto &self = *static_cast<Cloud *>(context);
    char token_hex[33], uid[DECIMAL64_SIZE];
    for (unsigned i = 0; i < 16; ++i)
      snprintf(token_hex + 2 * i, 3, "%02x", self.token[i]);
    decimal_u64(uid, sizeof(uid), self.uid);
    cJSON *root = cJSON_CreateObject();
    cJSON *params = root ? cJSON_AddObjectToObject(root, "params") : nullptr;
    bool ok = params && cJSON_AddNumberToObject(root, "id", id) &&
              cJSON_AddStringToObject(root, "method", "_otc.info") &&
              cJSON_AddRawToObject(params, "uid", uid) &&
              cJSON_AddNumberToObject(params, "life", now_ms() / 1000) &&
              cJSON_AddStringToObject(params, "model", MIOT_PRODUCT_MODEL) &&
              cJSON_AddStringToObject(params, "token", token_hex) &&
              cJSON_AddStringToObject(params, "fw_ver", esp_app_get_description()->version) &&
              cJSON_AddStringToObject(params, "hw_ver", "esp32") &&
              xiaomi_info_link_fields(params) &&
              cJSON_PrintPreallocated(root, output, capacity, false);
    /* The library copied the token. Wipe that copy before deleting its node. */
    cJSON *token = cJSON_GetObjectItemCaseSensitive(params, "token");
    if (cJSON_IsString(token))
      mbedtls_platform_zeroize(token->valuestring, strlen(token->valuestring));
    cJSON_Delete(root);
    mbedtls_platform_zeroize(token_hex, sizeof(token_hex));
    return ok;
  }
  static bool rpc(void *context, const char *request, char *output, size_t capacity) {
    auto &self = *static_cast<Cloud *>(context);
    XiaomiEnrollmentLease lease(self.enrollment_epoch);
    return lease && xiaomi_rpc_dispatch(self.did, request, output, capacity, nullptr);
  }
};
/* What an idle Cloud holds (Dormitor bench, 2026-12-09: free heap ~15.8 KB beside BLE). */
static_assert(sizeof(Cloud) <= 6 * 1024, "the Cloud's idle state must stay small");
/* The transport as steps of the xiaomi task (docs/SERVICE_LIFECYCLE.md, step 4): it waits for an
 * address, a valid clock and an enrollment, connects within 15 s, runs the session, and after a
 * loss waits 3 s doubling to 5 min. The session's requests run in the same task, between two
 * steps of the transport. */
enum class Phase : uint8_t { Waiting, Connecting, Online, Backoff };
constexpr size_t TlsBlock = 12 * 1024, TlsFree = 16 * 1024;
struct Transport {
  Phase phase = Phase::Waiting;
  unsigned retry = 3000;
  uint64_t next_check = 0, deadline = 0, until = 0, online_at = 0;
  bool was_online = false;
  char host[deployment_region::HostSize]{};
  esp_tls_cfg_t config{};
} transport;
/* One for the whole start: the MCU's event sink keeps pointing at it across stops. */
Cloud *instance;

/* Why the last session ended, said once per close (fl4 on the Dormitor bench closed every
 * session 3-4 s after the handshake and said nothing more). An error, so that the release
 * image, which logs nothing else, says it too, and the diagnostic journal keeps it. */
void say_why(Cloud &self, const char *why, int code) {
  const char *session = self.session.why();
  if (session)
    ESP_LOGE("xiaomi_cloud", "OTS session ended: %s (%s; rec %u/%u, st %u, %u ms)", why, session,
             (unsigned)self.session.why_type(), (unsigned)self.session.why_id(),
             (unsigned)self.session.why_state(), (unsigned)(now_ms() - transport.online_at));
  else if (code)
    ESP_LOGE("xiaomi_cloud", "OTS session ended: %s (-0x%x, %u ms)", why, -code,
             (unsigned)(now_ms() - transport.online_at));
  else
    ESP_LOGE("xiaomi_cloud", "OTS session ended: %s (%u ms)", why,
             (unsigned)(now_ms() - transport.online_at));
}
void close_session(Cloud &self, bool backoff) {
#if !RVC_XIAOMI_CLOUD
  if (transport.phase == Phase::Online)
    diag_event(DIAG_OTS_CLOSED, 0);
#endif
  online.store(false);
  self.session.stop();
  if (self.tls)
    esp_tls_conn_destroy(self.tls);
  self.tls = nullptr;
  delete[] self.rx; // wiped after every read
  self.rx = nullptr;
  mbedtls_platform_zeroize(self.token, sizeof(self.token));
  if (transport.phase == Phase::Connecting || transport.phase == Phase::Online)
    ESP_LOGI("xiaomi_cloud", "OTS offline; reconnect scheduled");
  transport.phase = backoff ? Phase::Backoff : Phase::Waiting;
  transport.until = now_ms() + transport.retry + esp_random() % 1000;
}

inline bool update_running() {
#if RVC_XIAOMI_CLOUD
#if CONFIG_ENABLE_OTA_REQUESTOR
  return rvc_ota_busy();
#else
  return false;
#endif
#else
  return mcu_link_update_running();
#endif
}

void step(Cloud &self) {
  uint64_t now = now_ms();
  self.expire_events();
  switch (transport.phase) {
  case Phase::Waiting: {
    if (now < transport.next_check)
      return;
    transport.next_check = now + 1000;
    /* Memory peaks do not overlap (docs/SERVICE_LIFECYCLE.md, step 5): no handshake while an
     * update runs. */
    if (update_running() || ble_policy_commissioning())
      return;
    /* Admission (Dormitor bench, fl3, 2026-12-09): a handshake started beside LAN and Bluetooth
     * LE took the largest free block down to 64 bytes and failed for memory (PSA -0x8D, and
     * -0x7F80). A handshake needs about 10 KB (esp_tls_init, the record buffers, the handshake
     * state) and its certificate parsing more: it starts only with a block of TlsBlock and
     * TlsFree in all, and waits otherwise. */
    {
      size_t block = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
             free_now = heap_caps_get_free_size(MALLOC_CAP_8BIT);
      static bool waited;
      if (block < TlsBlock || free_now < TlsFree) {
        if (!waited)
          ESP_LOGW("xiaomi_cloud", "TLS waits for memory: largest block %u of %u, free %u of %u",
                   (unsigned)block, (unsigned)TlsBlock, (unsigned)free_now, (unsigned)TlsFree);
        waited = true;
        return;
      }
      waited = false;
    }
    XiaomiEnrollment::Snapshot snapshot;
    if (!network_ready() || !xiaomi_enrollment().Read(snapshot) || !snapshot.data.cloud_enabled ||
        !snapshot.data.lan_token_present) {
      wifi_broker::Wipe(&snapshot, sizeof(snapshot));
      return;
    }
    /* The host of the region this enrollment names, for this connection only. No other host
     * and no address is tried in its place. */
    bool routed = deployment_region::Host(snapshot.data.cloud_region, transport.host);
    self.uid = snapshot.data.account_uid;
    self.enrollment_epoch = snapshot.epoch;
    memcpy(self.token, snapshot.data.lan_token.data(), sizeof(self.token));
    wifi_broker::Wipe(&snapshot, sizeof(snapshot));
    self.rx = routed ? new (std::nothrow) uint8_t[Cloud::RxSize] : nullptr;
    self.tls = self.rx ? esp_tls_init() : nullptr;
    transport.config = esp_tls_cfg_t{};
    transport.config.crt_bundle_attach = attach_trust_and_psk;
    transport.config.common_name = "Mijia Cloud";
    transport.config.ciphersuites_list = Ciphers;
    transport.config.tls_version = ESP_TLS_VER_TLS_1_2;
    transport.config.non_block = true;
    transport.config.timeout_ms = 1000;
    transport.deadline = now + 15000;
    transport.was_online = false;
    transport.phase = Phase::Connecting;
    if (!self.tls)
      close_session(self, true);
    return;
  }
  case Phase::Connecting: {
    /* An update or a commissioner that starts during the handshake has it give way at once. */
    if (now >= transport.deadline || !network_ready() || update_running() ||
        ble_policy_commissioning() || !xiaomi_enrollment().Current(self.enrollment_epoch)) {
#if !RVC_XIAOMI_CLOUD
      service_tls_report(-2);
#endif
      close_session(self, true);
      return;
    }
#if !RVC_XIAOMI_CLOUD
    service_tls_sample();
#endif
    int connected = esp_tls_conn_new_async(transport.host, sizeof(transport.host) - 1, 443,
                                           &transport.config, self.tls);
#if !RVC_XIAOMI_CLOUD
    service_tls_sample();
#endif
    if (connected == 0)
      return;
#if !RVC_XIAOMI_CLOUD
    service_tls_report(connected);
#endif
    if (connected == 1) {
      const auto *ssl = static_cast<const mbedtls_ssl_context *>(esp_tls_get_ssl_context(self.tls));
      const char *suite = ssl ? mbedtls_ssl_get_ciphersuite(ssl) : nullptr;
      ESP_LOGI("xiaomi_cloud", "OTS TLS up with %s", suite ? suite : "an unknown suite");
    }
    timeval utc{};
    gettimeofday(&utc, nullptr);
    transport.online_at = now;
    if (connected == 1 &&
        self.session.start(now, static_cast<uint64_t>(utc.tv_sec) * 1000 + utc.tv_usec / 1000))
      transport.phase = Phase::Online;
    else {
      say_why(self, connected == 1 ? "login could not start" : "TLS handshake failed", 0);
      close_session(self, true);
    }
    return;
  }
  case Phase::Online: {
    bool network = network_ready(), current = xiaomi_enrollment().Current(self.enrollment_epoch);
    bool alive = network && current;
    if (!alive)
      say_why(self, network ? "enrollment changed" : "network not ready", 0);
    if (alive) {
      int n = esp_tls_conn_read(self.tls, self.rx, Cloud::RxSize);
      if (n > 0) {
        uint32_t unknown = self.session.unknown_answers();
        alive = self.session.feed(self.rx, n, now);
        if (self.session.unknown_answers() != unknown)
          ESP_LOGW("xiaomi_cloud",
                   "OTS answer with id %" PRIu32
                   " (record %u) passed over: report awaited %" PRIu32,
                   self.session.unknown_id(), (unsigned)self.session.unknown_record(),
                   (uint32_t)self.session.report_id());
        if (!alive)
          say_why(self, "a received record was refused", 0);
      } else if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE) {
        alive = self.session.tick(now);
        if (!alive)
          say_why(self, "a timer or a send failed", 0);
      } else {
        alive = false;
        say_why(self, n == 0 ? "the server closed the connection" : "TLS read error", n);
      }
      mbedtls_platform_zeroize(self.rx, Cloud::RxSize);
    }
    if (!alive) {
      close_session(self, true);
      return;
    }
    bool ready = self.session.online();
    online.store(ready);
    if (ready && !transport.was_online) {
      transport.was_online = true;
      transport.retry = 3000;
      ESP_LOGI("xiaomi_cloud", "OTS login and metadata acknowledged by %s", transport.host);
#if !RVC_XIAOMI_CLOUD
      diag_event(DIAG_OTS_ONLINE, 0);
#endif
    }
    return;
  }
  case Phase::Backoff:
    if (now < transport.until && xiaomi_enrollment().Current(self.enrollment_epoch))
      return;
    if (transport.retry < 300000)
      transport.retry = transport.retry > 150000 ? 300000 : transport.retry * 2;
    transport.phase = Phase::Waiting;
    transport.next_check = 0;
    return;
  }
}
} // namespace
/* The xiaomi task's turn: one step of the transport, then the session's request if one waits. */
extern "C" bool xiaomi_cloud_poll() {
  if (!started.load() || !instance)
    return false;
  step(*instance);
  instance->job.work();
  return transport.phase == Phase::Connecting || transport.phase == Phase::Online;
}
extern "C" bool xiaomi_cloud_online() { return online.load(); }
extern "C" bool xiaomi_cloud_running() { return started.load(); }
/* On the xiaomi task, like the steps: nothing else runs the session meanwhile. */
extern "C" void xiaomi_cloud_stop() {
  if (!started.load() || !instance)
    return;
  instance->job.cancel();
  if (transport.phase == Phase::Online || transport.phase == Phase::Connecting)
    ESP_LOGI("xiaomi_cloud", "OTS stopped by the service plan");
  close_session(*instance, false);
  transport = Transport{};
  started.store(false);
}
/* What keeps the Cloud from starting, or nullptr: the enrollment (account, switch, token) and
 * the identity it logs in with (the DID stored for the LAN service must be the factory's). No
 * allocation. The service plan's xiaomi_account fact is this (main/device_state_port.cpp), so a
 * plan that requires the Cloud names one that can start. */
static const char *problem(uint64_t *did, uint64_t *uid, uint8_t *token) {
  XiaomiEnrollment::Snapshot snapshot;
  const char *why = nullptr;
  if (!xiaomi_enrollment().Read(snapshot))
    why = "no Xiaomi enrollment record";
  else if (!snapshot.data.account_uid)
    why = "the enrollment names no account";
  else if (!snapshot.data.cloud_enabled)
    why = "the Cloud is switched off in the enrollment";
  else if (!snapshot.data.lan_token_present)
    why = "the enrollment holds no token";
  else {
    unsigned nonzero = 0, not_ff = 0;
    for (uint8_t byte : snapshot.data.lan_token) {
      nonzero |= byte;
      not_ff |= byte ^ 0xff;
    }
    if (!nonzero || !not_ff)
      why = "the enrollment's token is blank";
  }
  if (!why) {
    if (uid)
      *uid = snapshot.data.account_uid;
    if (token)
      memcpy(token, snapshot.data.lan_token.data(), snapshot.data.lan_token.size());
  }
  wifi_broker::Wipe(&snapshot, sizeof(snapshot));
  if (why)
    return why;
  uint64_t factory_did = 0, stored = 0;
  nvs_handle_t handle;
  if (!xiaomi_identity_did(&factory_did))
    return "no valid factory identity (eFuse MAC, DID and key with their CRC)";
  if (nvs_open_from_partition(storage_map_nvs_label(STORAGE_XIAOMI), "xiaomi", NVS_READONLY,
                              &handle) != ESP_OK)
    return "the \"xiaomi\" NVS namespace cannot be opened";
  esp_err_t got = nvs_get_u64(handle, "did", &stored);
  nvs_close(handle);
  if (got != ESP_OK)
    return "no DID stored in the \"xiaomi\" namespace";
  if (stored != factory_did)
    return "the stored DID is not the factory DID";
  if (did)
    *did = stored;
  return nullptr;
}

extern "C" bool xiaomi_cloud_identity_ready() { return !problem(nullptr, nullptr, nullptr); }

extern "C" bool xiaomi_cloud_start() {
  if (started.exchange(true))
    return true;
  uint64_t did = 0, uid = 0;
  uint8_t token[sizeof(Cloud::token)] = {};
  const char *why = problem(&did, &uid, token);
  bool created = !instance;
  if (!why && created) {
    instance = new (std::nothrow) Cloud;
    if (!instance)
      why = "no memory for the Cloud's state";
  }
  auto *cloud = instance;
  if (!why) {
    cloud->did = did;
    cloud->uid = uid;
    memcpy(cloud->token, token, sizeof(cloud->token));
    if (!cloud->session.set_identity(cloud->did))
      why = "the session refused the identity";
  }
  mbedtls_platform_zeroize(token, sizeof(token));
  if (!why) {
    transport = Transport{};
#if !RVC_XIAOMI_CLOUD
    if (created)
      miot_map_set_event_sink(Cloud::event, cloud);
#endif
    return true;
  }
  if (cloud)
    mbedtls_platform_zeroize(cloud->token, sizeof(cloud->token));
  if (created && cloud) {
    delete cloud;
    instance = nullptr;
  }
  started.store(false);
  static const char *said;
  if (why != said) // once per reason, not at every retry
    ESP_LOGW("xiaomi_cloud", "Cloud not started: %s", why);
  said = why;
  return false;
}

#if RVC_XIAOMI_CLOUD
extern "C" void xiaomi_cloud_rvc_event(uint16_t siid, uint16_t eiid) {
  // Published before online becomes true. The same allocation lives through restarts
  // of the service, just as on the purifier. No waiting or allocation on the UART task.
  if (online.load() && siid == 7 && eiid == 2)
    instance->events.push(siid, eiid, nullptr, 0, now_ms());
}
#endif
