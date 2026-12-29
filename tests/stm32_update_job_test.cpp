// The real job, image store, link and XMODEM sender. The host clock runs the scripted UART
// between progress samples, including the case where the last two ACKs arrive together.
#include "mcu_link.h"
#include "stm32_update.h"
#include "stm32_update_link.h"
#include "xiaomi_policy.h"
#include <freertos/task.h>
extern "C" {
#include "support/stm32_update/flash_model.h"
}

#include <cassert>
#include <cstdio>
#include <cstring>

namespace {
enum class Scenario { Together, Separate, WrongBoot, Refused, Cancelled, NoEndAck };
Scenario scenario;
uint32_t clock_ms;
stm32_update_link_t *active;
stm32_update_link_phase_t phase;
unsigned blocks, watches, pending_samples;
constexpr uint8_t ack = 0x06, cancel = 0x18;

void load_signed_image(const char *file, const char *point) {
  flash_model_power_on();
  flash_model_fill(0xff);
  FILE *pub = fopen(point, "r");
  assert(pub);
  uint8_t key[STM32_UPDATE_KEY_BYTES];
  for (auto &byte : key)
    assert(fscanf(pub, "%2hhx", &byte) == 1);
  fclose(pub);
  flash_model_trust(key);

  FILE *input = fopen(file, "rb");
  static uint8_t image[STM32_UPDATE_4PRO_IMAGE_MAX];
  assert(input);
  const size_t size = fread(image, 1, sizeof image, input);
  assert(feof(input) && size == 512 + STM32_UPDATE_RAW_BYTES);
  fclose(input);
  uint8_t digest[32];
  flash_model_sha256(image, size, digest);
  stm32_update_writer_t writer;
  assert(stm32_update_store_begin(&writer, STM32_UPDATE_APP, size));
  assert(stm32_update_store_append(&writer, image, size));
  assert(stm32_update_store_commit(&writer, digest));
}

int write_serial(const void *data, size_t size) {
  const auto *bytes = static_cast<const uint8_t *>(data);
  if (bytes[0] == 0x01) {
    assert(size == STM32_UPDATE_TX_MAX);
    ++blocks;
  } else if (bytes[0] == 0x04) {
    assert(size == 1 && blocks == 1776);
  } else if (bytes[0] == cancel) {
    assert(scenario == Scenario::NoEndAck && size == 2);
  } else {
    assert((size == 15 && !memcmp(data, "down update_fw\r", size)) ||
           (size == 3 && !memcmp(data, "ok\r", size)));
  }
  return static_cast<int>(size);
}

void receive(const void *data, size_t size) {
  if (stm32_update_link_turn(active, static_cast<const uint8_t *>(data), size, clock_ms,
                             write_serial))
    phase = STM32_UPDATE_LINK_ENDED;
}

void run(Scenario which, stm32_update_result_t result, stm32_update_boot_t boot) {
  scenario = which;
  watches = 0;
  clock_ms += 120000; // Let a previous failed bootloader session expire.
  assert(stm32_update_start(nullptr, nullptr, STM32_UPDATE_APP, true, false, true));
  assert(stm32_update_last_result() == result && stm32_update_boot() == boot);
  if (result == STM32_UPDATE_DONE) {
    assert(!stm32_update_state() && watches == 2 && stm32_update_progress() == 100);
  } else {
    assert(stm32_update_state() && !strcmp(stm32_update_state(), "failed"));
    assert(!watches && stm32_update_progress() < 100);
  }
}
} // namespace

int64_t esp_timer_get_time() { return static_cast<int64_t>(clock_ms) * 1000; }
BaseType_t xTaskCreate(void (*entry)(void *), const char *, uint32_t, void *arg, UBaseType_t,
                       TaskHandle_t *) {
  entry(arg);
  return pdPASS;
}
void vTaskDelete(TaskHandle_t) {}
void vTaskDelay(TickType_t ticks) {
  clock_ms += ticks;
  if (!active)
    return;
  assert(phase == STM32_UPDATE_LINK_TRANSFER && stm32_update_progress() < 100);
  if (scenario == Scenario::Cancelled) {
    receive(&cancel, 1);
    return;
  }
  const bool ending = active->sender.phase == STM32_UPDATE_ENDING;
  if (ending) {
    ++pending_samples;
    assert(stm32_update_progress() == 99);
  }
  for (unsigned i = 0; i < 8 && active->sender.phase == STM32_UPDATE_BLOCKS; ++i)
    receive(&ack, 1);
  if (active->sender.phase == STM32_UPDATE_ENDING) {
    if (scenario == Scenario::NoEndAck)
      receive(&ack, 0); // Clock only, until the sender exhausts its EOT retries.
    else if (scenario != Scenario::Separate || ending)
      receive(&ack, 1);
  }
}

extern "C" bool mcu_link_begin_maintenance() { return true; }
extern "C" bool mcu_link_quiesce_for_maintenance() { return true; }
extern "C" bool mcu_link_requests_pending() { return false; }
extern "C" bool mcu_link_poll() { return true; }
extern "C" bool mcu_link_readback_healthy() { return true; }
extern "C" bool mcu_link_mcu_version(char *) { return false; }
extern "C" void mcu_link_maintenance_blocked(bool) {}
extern "C" bool xiaomi_lan_ota_url(const char *) { return false; }
extern "C" stm32_update_result_t stm32_update_fetch(const char *, stm32_update_kind_t,
                                                    const uint8_t *, bool, void (*)(unsigned)) {
  assert(false && "install from storage only");
  return STM32_UPDATE_E_DOWNLOAD;
}

extern "C" bool stm32_update_link_peer_ready() { return true; }
extern "C" bool stm32_update_link_start(stm32_update_link_t *link,
                                        const stm32_update_begin_t *begin) {
  assert(stm32_update_progress() == 0);
  active = link;
  blocks = pending_samples = 0;
  if (scenario == Scenario::Refused) {
    phase = STM32_UPDATE_LINK_REFUSED;
    return true;
  }
  link->begin = *begin;
  phase = stm32_update_link_prepare(link, clock_ms);
  constexpr char start[] = "get_down\rresult \"ready\"\rC";
  receive(start, sizeof start - 1);
  assert(phase == STM32_UPDATE_LINK_TRANSFER && blocks == 1);
  return true;
}
extern "C" stm32_update_link_phase_t stm32_update_link_phase() { return phase; }
extern "C" void stm32_update_link_close() {
  assert(active && (phase == STM32_UPDATE_LINK_ENDED || phase == STM32_UPDATE_LINK_REFUSED));
  if (scenario == Scenario::NoEndAck) {
    assert(pending_samples && active->sender.error == STM32_UPDATE_NOT_CONFIRMED);
    assert(stm32_update_sender_percent(&active->sender) == 100 && stm32_update_progress() == 99);
  }
  active = nullptr;
}
extern "C" stm32_update_boot_t stm32_update_link_watch(stm32_update_link_t *link) {
  // Job progress is final before the first boot observation, even if a different image starts.
  assert(pending_samples == (scenario == Scenario::Separate ? 1u : 0u));
  assert(link->sender.phase == STM32_UPDATE_SENT && link->sender.offset == STM32_UPDATE_RAW_SENT);
  assert(stm32_update_progress() == 100 && stm32_update_boot() == STM32_UPDATE_BOOT_WAITING);
  stm32_update_mcu_t mcu{};
  if (++watches > 1) {
    mcu.ext = MIOT_EXT_ARMED;
    strcpy(mcu.version, scenario == Scenario::WrongBoot ? "1.2.2+00000004" : "1.2.3+00000004");
  }
  return stm32_update_link_observe(link, &mcu);
}

int main(int argc, char **argv) {
  assert(argc == 3);
  purifier_id = PURIFIER_ID_VB4;
  load_signed_image(argv[1], argv[2]);
  run(Scenario::Together, STM32_UPDATE_DONE, STM32_UPDATE_BOOT_CONFIRMED);
  run(Scenario::Separate, STM32_UPDATE_DONE, STM32_UPDATE_BOOT_CONFIRMED);
  run(Scenario::WrongBoot, STM32_UPDATE_DONE, STM32_UPDATE_BOOT_MISMATCH);
  run(Scenario::Refused, STM32_UPDATE_E_REFUSED, STM32_UPDATE_BOOT_NOT_RUN);
  run(Scenario::Cancelled, STM32_UPDATE_E_TRANSFER, STM32_UPDATE_BOOT_NOT_RUN);
  run(Scenario::NoEndAck, STM32_UPDATE_E_UNCONFIRMED, STM32_UPDATE_BOOT_NOT_RUN);
  puts("MCU install: both ACK timings, independent boot verdict, refusal, cancellation and lost "
       "EOT ACK passed");
}
