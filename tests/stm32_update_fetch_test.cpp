// The download of an MCU image into the store (main/stm32_update_fetch.cpp): the firmware's HTTP
// reader against a server on the loopback address, the store on the model of NOR flash. Nothing
// leaves the host.
#include "stm32_update.h"
extern "C" {
#include "support/stm32_update/flash_model.h"
}
#include <arpa/inet.h>
#include <cassert>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
unsigned last_percent, progress_calls;
const char *server_name = "127.0.0.1";
void progress(unsigned percent) {
  assert(percent >= last_percent && percent <= 100);
  last_percent = percent;
  ++progress_calls;
}

// Serves `body` once, announcing `announced` bytes.
stm32_update_result_t fetch(const std::vector<uint8_t> &body, size_t announced,
                            stm32_update_kind_t kind, const uint8_t digest[32],
                            bool replace = false, const char *status = "200 OK") {
  int listener = socket(AF_INET, SOCK_STREAM, 0);
  assert(listener >= 0);
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  assert(bind(listener, (sockaddr *)&address, sizeof(address)) == 0 && listen(listener, 1) == 0);
  socklen_t size = sizeof(address);
  assert(getsockname(listener, (sockaddr *)&address, &size) == 0);
  bool stop = false;
  std::thread server([&] {
    int peer = accept(listener, nullptr, nullptr);
    if (peer < 0 || stop)
      return;
    char request[512];
    if (recv(peer, request, sizeof(request), 0) > 0) {
      std::string head = std::string("HTTP/1.1 ") + status +
                         "\r\nContent-Length: " + std::to_string(announced) + "\r\n\r\n";
      send(peer, head.data(), head.size(), 0);
      for (size_t sent = 0; sent < body.size();) {
        ssize_t n = send(peer, body.data() + sent, body.size() - sent, 0);
        if (n <= 0)
          break;
        sent += (size_t)n;
      }
    }
    close(peer);
  });
  char url[80];
  snprintf(url, sizeof(url), "http://%s:%u/mcu.bin", server_name, ntohs(address.sin_port));
  last_percent = progress_calls = 0;
  stm32_update_result_t result = stm32_update_fetch(url, kind, digest, replace, progress);
  // A fetch that never connected leaves the server waiting: wake it.
  stop = true;
  int wake = socket(AF_INET, SOCK_STREAM, 0);
  connect(wake, (sockaddr *)&address, sizeof(address));
  close(wake);
  server.join();
  close(listener);
  return result;
}

std::vector<uint8_t> image(uint32_t length, uint8_t marker) {
  std::vector<uint8_t> bytes(length);
  flash_model_image(bytes.data(), length, marker);
  return bytes;
}
bool holds(stm32_update_kind_t kind, const std::vector<uint8_t> &content) {
  uint32_t length = 0;
  uint8_t digest[32], expected[32];
  flash_model_sha256(content.data(), content.size(), expected);
  return stm32_update_store_verify(kind, &length, digest) && length == content.size() &&
         !memcmp(digest, expected, 32);
}
bool absent(stm32_update_kind_t kind) { return !stm32_update_store_verify(kind, nullptr, nullptr); }
} // namespace

int main() {
  signal(SIGPIPE, SIG_IGN);
  uint8_t digest[32], other[32];
  flash_model_power_on();
  flash_model_random(11);

  // An image arrives whole, with the digest the request named.
  auto app = image(0x9A04, 0x21);
  flash_model_sha256(app.data(), app.size(), digest);
  assert(fetch(app, app.size(), STM32_UPDATE_APP, digest) == STM32_UPDATE_DONE);
  assert(holds(STM32_UPDATE_APP, app) && last_percent == 100 && progress_calls == 39);
  // The same content again: nothing is written, and no connection is made.
  flash_model_state.writes = flash_model_state.erased_sectors = 0;
  assert(fetch({}, 1, STM32_UPDATE_APP, digest, false, "404 Not Found") == STM32_UPDATE_DONE);
  assert(!flash_model_state.writes && !flash_model_state.erased_sectors && !progress_calls);

  // What must leave the stored image as it is: nothing of it is an image of the length
  // announced, and that shows before the store is touched.
  auto next = image(0x2404, 0x22);
  flash_model_sha256(next.data(), next.size(), other);
  std::vector<uint8_t> page(0x2404, '<');
  auto longer = next;
  longer.resize(0x2804, 0x55);
  auto unchecked = next;
  memset(unchecked.data(), 0, 4);
  // This project's firmware without our signature: as the packer leaves it, and signed with
  // another key. Both are slot images the stock bootloader would take.
  auto unsigned_app = next, foreign = next;
  memset(unsigned_app.data() + 8, 0xFF, 0x1F8);
  uint32_t crc = flash_model_crc(unsigned_app.data() + 8, unsigned_app.size() - 8);
  memcpy(unsigned_app.data(), &crc, 4);
  flash_model_sign(foreign.data(), foreign.size(), FLASH_MODEL_OTHER_KEY);
  std::vector<uint8_t> tiny(0x800, 0x11), huge(STM32_UPDATE_IMAGE_MAX + 4, 0x11);
  const struct {
    const std::vector<uint8_t> *body;
    size_t announced;
    const char *status;
    stm32_update_result_t expected;
  } untouched[] = {
      {&page, page.size(), "200 OK", STM32_UPDATE_E_FORMAT},           // not an image
      {&longer, longer.size(), "200 OK", STM32_UPDATE_E_FORMAT},       // bytes after the image
      {&next, next.size() - 4, "200 OK", STM32_UPDATE_E_FORMAT},       // announced short
      {&unchecked, unchecked.size(), "200 OK", STM32_UPDATE_E_FORMAT}, // CRC field zero
      {&unsigned_app, unsigned_app.size(), "200 OK", STM32_UPDATE_E_SIGNATURE}, // not signed
      {&foreign, foreign.size(), "200 OK", STM32_UPDATE_E_SIGNATURE},           // another key
      {&tiny, tiny.size(), "200 OK", STM32_UPDATE_E_FORMAT},   // below the smallest image
      {&huge, huge.size(), "200 OK", STM32_UPDATE_E_DOWNLOAD}, // above the largest
      {&next, next.size(), "404 Not Found", STM32_UPDATE_E_DOWNLOAD},
      {&next, next.size(), "302 Found", STM32_UPDATE_E_DOWNLOAD},
  };
  for (const auto &attempt : untouched) {
    flash_model_state.writes = flash_model_state.erased_sectors = 0;
    assert(fetch(*attempt.body, attempt.announced, STM32_UPDATE_APP, other, false,
                 attempt.status) == attempt.expected);
    assert(!flash_model_state.writes && !flash_model_state.erased_sectors);
    assert(holds(STM32_UPDATE_APP, app));
  }
  // No server at all.
  assert(stm32_update_fetch("http://127.0.0.1:9/mcu.bin", STM32_UPDATE_APP, other, false,
                            nullptr) == STM32_UPDATE_E_DOWNLOAD);
  assert(holds(STM32_UPDATE_APP, app));

  // What starts like the right image and is not it: the slot ends absent, never with content
  // that verifies. A wrong digest; a body that stops early; a changed byte in the body, with the
  // digest of the changed bytes (the image's own CRC does not agree) and with the digest of the
  // original (the digest does not agree).
  auto damaged = next;
  damaged[0x1234] ^= 0x40;
  uint8_t damaged_digest[32];
  flash_model_sha256(damaged.data(), damaged.size(), damaged_digest);
  auto cut = next;
  cut.resize(0x1800);
  uint8_t wrong[32];
  memcpy(wrong, other, 32);
  wrong[0] ^= 0x80;
  assert(fetch(next, next.size(), STM32_UPDATE_APP, wrong) == STM32_UPDATE_E_VERIFY);
  assert(absent(STM32_UPDATE_APP));
  assert(fetch(cut, next.size(), STM32_UPDATE_APP, other) == STM32_UPDATE_E_DOWNLOAD);
  assert(absent(STM32_UPDATE_APP));
  assert(fetch(damaged, damaged.size(), STM32_UPDATE_APP, damaged_digest) == STM32_UPDATE_E_VERIFY);
  assert(absent(STM32_UPDATE_APP));
  assert(fetch(damaged, damaged.size(), STM32_UPDATE_APP, other) == STM32_UPDATE_E_VERIFY);
  assert(absent(STM32_UPDATE_APP));
  // From the release server: any content that is signed, of the version wanted. The images here are
  // signed as 1.2.3.
  static const uint8_t any[32]{};
  server_name = "localhost"; // by its name
  assert(fetch(damaged, damaged.size(), STM32_UPDATE_APP, any) == STM32_UPDATE_E_VERIFY);
  assert(absent(STM32_UPDATE_APP));
  assert(fetch(foreign, foreign.size(), STM32_UPDATE_APP, any) == STM32_UPDATE_E_SIGNATURE);
  assert(fetch(next, next.size(), STM32_UPDATE_APP, any) == STM32_UPDATE_DONE);
  assert(holds(STM32_UPDATE_APP, next));
  auto older = image((uint32_t)next.size(), 0x33);
  flash_model_sign_version(older.data(), (uint32_t)older.size(), FLASH_MODEL_TRUSTED_KEY, 2);
  flash_model_state.writes = flash_model_state.erased_sectors = 0;
  assert(fetch(older, older.size(), STM32_UPDATE_APP, any) == STM32_UPDATE_E_FORMAT);
  assert(!flash_model_state.writes && !flash_model_state.erased_sectors);
  assert(holds(STM32_UPDATE_APP, next));
  server_name = "127.0.0.1";
  // A backup always needs its digest.
  assert(fetch(next, next.size(), STM32_UPDATE_STOCK, any, true) != STM32_UPDATE_DONE);
  // Repeating the download is the recovery.
  assert(fetch(next, next.size(), STM32_UPDATE_APP, other) == STM32_UPDATE_DONE);
  assert(holds(STM32_UPDATE_APP, next));

  // The backup of the stock firmware: stored once, kept against another one unless the request
  // says to replace it, and never lost to a download that fails.
  auto stock = image(0x32204, 0x23);
  flash_model_sha256(stock.data(), stock.size(), digest);
  assert(fetch(stock, stock.size(), STM32_UPDATE_STOCK, digest) == STM32_UPDATE_DONE);
  assert(holds(STM32_UPDATE_STOCK, stock) && holds(STM32_UPDATE_APP, next));
  assert(fetch(next, next.size(), STM32_UPDATE_STOCK, other) == STM32_UPDATE_E_KEPT);
  assert(fetch(page, page.size(), STM32_UPDATE_STOCK, other, true) == STM32_UPDATE_E_FORMAT);
  assert(holds(STM32_UPDATE_STOCK, stock));
  assert(fetch(next, next.size(), STM32_UPDATE_STOCK, other, true) == STM32_UPDATE_DONE);
  assert(holds(STM32_UPDATE_STOCK, next));
  // The stock backup carries no signature of ours: its digest is what vouches for it.
  flash_model_sha256(unsigned_app.data(), unsigned_app.size(), digest);
  assert(fetch(unsigned_app, unsigned_app.size(), STM32_UPDATE_STOCK, digest, true) ==
         STM32_UPDATE_DONE);
  assert(holds(STM32_UPDATE_STOCK, unsigned_app));
  assert(fetch(next, next.size(), STM32_UPDATE_STOCK, other, true) == STM32_UPDATE_DONE);

  // The EEPROM: exactly its size, any content.
  std::vector<uint8_t> eeprom(STM32_UPDATE_EEPROM_BYTES, 0xC3), half(0x1000, 0xC3);
  flash_model_sha256(eeprom.data(), eeprom.size(), digest);
  assert(fetch(half, half.size(), STM32_UPDATE_EEPROM, digest) == STM32_UPDATE_E_FORMAT);
  assert(fetch(eeprom, eeprom.size() + 1, STM32_UPDATE_EEPROM, digest) == STM32_UPDATE_E_DOWNLOAD);
  assert(absent(STM32_UPDATE_EEPROM));
  assert(fetch(eeprom, eeprom.size(), STM32_UPDATE_EEPROM, digest) == STM32_UPDATE_DONE);
  assert(holds(STM32_UPDATE_EEPROM, eeprom) && holds(STM32_UPDATE_STOCK, next));
  eeprom[5] = 0;
  flash_model_sha256(eeprom.data(), eeprom.size(), other);
  assert(fetch(eeprom, eeprom.size(), STM32_UPDATE_EEPROM, other) == STM32_UPDATE_E_KEPT);

  // The flash fails in the middle of a download: reported, and nothing verifies in the slot.
  auto last = image(0x3004, 0x24);
  flash_model_sha256(last.data(), last.size(), digest);
  flash_model_state.operations = 0;
  flash_model_state.fail_at = 9;
  assert(fetch(last, last.size(), STM32_UPDATE_APP, digest) == STM32_UPDATE_E_STORE);
  flash_model_power_on();
  assert(absent(STM32_UPDATE_APP) && holds(STM32_UPDATE_STOCK, next));
  assert(fetch(last, last.size(), STM32_UPDATE_APP, digest) == STM32_UPDATE_DONE);
  assert(holds(STM32_UPDATE_APP, last));
  printf("stm32 update fetch: ok\n");
  return 0;
}
