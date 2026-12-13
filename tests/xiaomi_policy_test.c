#include "xiaomi_policy.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void) {
  {
    /* The stock unit's DHCP host name, as a router lists it. */
    const uint8_t mac[6] = {0x50, 0xec, 0x50, 0x88, 0x31, 0x4d};
    char name[32];
    assert(xiaomi_hostname("zhimi.airpurifier.mb3", mac, name, sizeof(name)));
    assert(strcmp(name, "zhimi-airpurifier-mb3_mibt314D") == 0);
    assert(xiaomi_hostname("zhimi.airpurifier.mb3", mac, name, 31) && strlen(name) == 30);
    assert(!xiaomi_hostname("zhimi.airpurifier.mb3", mac, name, 30) && name[0] == 0);
    assert(!xiaomi_hostname("", mac, name, sizeof(name)) && name[0] == 0);
    assert(!xiaomi_hostname(NULL, mac, name, sizeof(name)));
    assert(!xiaomi_hostname("a.b", NULL, name, sizeof(name)));
    assert(!xiaomi_hostname("a.b", mac, NULL, 8));
  }
  assert(!xiaomi_lan_ota_target("http://192.168.1.10/update", NULL));
  assert(!xiaomi_lan_ota_target("http://192.168.1.10/update", "192.168.1.1"));
  assert(!xiaomi_lan_ota_target("http://127.0.0.1/update", "127.0.0.1"));
  assert(xiaomi_lan_ota_target("http://192.168.1.10:8000/update", "192.168.1.10"));

  uint32_t number;
  assert(xiaomi_version_number("0.5.0", &number) && number == 5000);
  assert(xiaomi_version_number("999.999.999", &number) && number == 999999999);
  const char *bad[] = {"",        "0.0.0",      "0.05.0",   "1.0.01", "1.0",
                       "1.2.3.4", "1.2.3-beta", "1.1000.0", "a.b.c"};
  for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
    assert(!xiaomi_version_number(bad[i], &number));
  assert(!xiaomi_version_number(NULL, &number));
  assert(!xiaomi_version_number("0.5.0", NULL));
  assert(xiaomi_lan_ota_url("http://192.168.1.2:8000/app.bin"));
  assert(xiaomi_lan_ota_url("http://10.0.0.1/app.bin"));
  assert(xiaomi_lan_ota_url("http://172.31.2.3/app.bin?version=2"));
  const char *urls[] = {
      "http://8.8.8.8/app",     "https://10.0.0.1/app",    "http://127.0.0.1/app",
      "http://169.254.1.1/app", "http://172.32.0.1/app",   "http://192.168.1.2",
      "http://user@10.0.0.1/a", "http://10.0.0.1/a#b",     "http://10.0.0.1/a\nb",
      "http://10.0.0.1/a\\b",   "http://010.0.0.1/a",      "http://10.0.0.256/a",
      "http://10.0.0.1:0/a",    "http://10.0.0.1:65536/a", "http://10.0.0.1:x/a",
      "http://10.0.0.1:/a",     "http://10.1/a",           "http://device.local/a",
      "http://10.0.0.1x/a"};
  for (unsigned i = 0; i < sizeof(urls) / sizeof(urls[0]); ++i)
    assert(!xiaomi_lan_ota_url(urls[i]));
  assert(!xiaomi_lan_ota_url(NULL));
  char huge[260];
  memset(huge, 'a', sizeof(huge));
  huge[259] = 0;
  assert(!xiaomi_lan_ota_url(huge));
  assert(miio_json_bounded("{\"params\":[{\"value\":true}]}"));
  assert(miio_json_bounded("{\"text\":\"{\\\"}\\\\\"}"));
  assert(!miio_json_bounded("[[[[[[]]]]]]"));
  assert(!miio_json_bounded("{}]"));
  assert(!miio_json_bounded("{\"x\":1"));
  assert(!miio_json_bounded("\"unterminated"));
  assert(!miio_json_bounded(NULL));
  assert(miio_timestamp_valid(100, 70));
  assert(miio_timestamp_valid(100, 130));
  assert(!miio_timestamp_valid(100, 69));
  assert(!miio_timestamp_valid(100, 131));
  assert(miio_timestamp_valid(10, UINT32_MAX - 5));
  assert(!miio_timestamp_valid(10, UINT32_MAX - 40));
  miio_replay_entry_t entries[MIIO_REPLAY_SLOTS] = {0};
  uint8_t mic[16] = {1};
  assert(miio_replay_admit(entries, 1, 1, UINT32_MAX - 10, mic) == MIIO_REQUEST_NEW);
  // The same datagram, from any peer, is a repetition; across the clock's wrap too.
  assert(miio_replay_admit(entries, 1, 1, 0, mic) == MIIO_REQUEST_DUPLICATE);
  assert(miio_replay_admit(entries, 2, 2, 0, mic) == MIIO_REQUEST_DUPLICATE);
  // The same id in a new datagram is a new request: a client that started again counts from 1.
  mic[1] = 3;
  assert(miio_replay_admit(entries, 1, 1, 0, mic) == MIIO_REQUEST_NEW);
  mic[1] = 0;
  for (unsigned i = 2; i < MIIO_REPLAY_SLOTS; ++i) {
    mic[0] = (uint8_t)(i + 1);
    assert(miio_replay_admit(entries, 1, i + 1, 0, mic) == MIIO_REQUEST_NEW);
  }
  mic[0] = 100;
  assert(miio_replay_admit(entries, 1, 100, 1, mic) == MIIO_REQUEST_FULL);
  assert(miio_replay_admit(entries, 1, 100, 121, mic) == MIIO_REQUEST_NEW);
  puts("Xiaomi policy tests passed");
}
