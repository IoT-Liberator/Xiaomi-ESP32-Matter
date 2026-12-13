#include "xiaomi_property_report.h"
#include <cJSON.h>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
struct Source {
  std::string values[32];
  bool broken = false;
  static bool read(void *ctx, size_t index, XiaomiPropertyReport::Value &out) {
    auto &s = *static_cast<Source *>(ctx);
    if (s.values[index].empty())
      return false;
    out.siid = 3;
    out.piid = index + 1;
    if (s.broken)
      memset(out.json, 'a', sizeof(out.json));
    else
      snprintf(out.json, sizeof(out.json), "%s", s.values[index].c_str());
    return true;
  }
};
static unsigned allocations, outstanding, fail_at;
static void *allocate(size_t n) {
  if (++allocations == fail_at)
    return nullptr;
  void *p = malloc(n);
  if (p)
    ++outstanding;
  return p;
}
static void release(void *p) {
  if (p) {
    assert(outstanding);
    --outstanding;
    free(p);
  }
}
int main() {
  Source source;
  XiaomiPropertyReport report(&source, Source::read);
  char output[2040];
  assert(!report.build(1, 1, output, sizeof(output)));
  source.values[0] = "12.5";
  source.values[1] = "true";
  source.values[2] = "\"a\\u0000b\"";
  assert(report.build(UINT64_MAX, 1, output, sizeof(output)));
  assert(strlen(output) < 1368 && strstr(output, "\"a\\u0000b\""));
  cJSON *root = cJSON_Parse(output);
  assert(root);
  auto *params = cJSON_GetObjectItem(root, "params");
  assert(cJSON_GetArraySize(params) == 3);
  auto *first = cJSON_GetArrayItem(params, 0);
  assert(!strcmp(cJSON_GetObjectItem(first, "did")->valuestring, "18446744073709551615"));
  assert(cJSON_GetObjectItem(first, "value")->valuedouble == 12.5);
  assert(!cJSON_GetObjectItem(first, "code"));
  cJSON_Delete(root);
  assert(!report.build(1, 2, output, sizeof(output))); // one in-flight snapshot
  source.values[0] = "13.5";
  report.acknowledge(true);
  assert(report.build(1, 2, output, sizeof(output)) && strstr(output, "13.5"));
  report.acknowledge(false);
  assert(report.build(1, 3, output, sizeof(output)) && strstr(output, "13.5"));
  report.acknowledge(true);
  assert(!report.build(1, 4, output, sizeof(output)));
  report.reset();
  assert(report.build(1, 4, output, sizeof(output)));
  report.acknowledge(true);
  /* The acknowledged values are kept as digests: a value that changes and comes back is
   * reported each time, and one that does not change is not. */
  source.values[0] = "14.5";
  assert(report.build(1, 6, output, sizeof(output)) && strstr(output, "14.5"));
  report.acknowledge(true);
  source.values[0] = "13.5";
  assert(report.build(1, 7, output, sizeof(output)) && strstr(output, "13.5"));
  report.acknowledge(true);
  assert(!report.build(1, 8, output, sizeof(output)));
  static_assert(sizeof(XiaomiPropertyReport) < 1024, "digests, not text");
  for (unsigned i = 0; i < 32; ++i)
    source.values[i] = "\"" + std::string(120, 'x') + "\"";
  report.reset();
  unsigned seen = 0;
  for (unsigned batches = 0; batches < 10; ++batches) {
    if (!report.build(1, 5, output, sizeof(output)))
      break;
    assert(strlen(output) < 1368);
    root = cJSON_Parse(output);
    assert(root);
    params = cJSON_GetObjectItem(root, "params");
    for (auto *p = params->child; p; p = p->next)
      seen |= 1u << (cJSON_GetObjectItem(p, "piid")->valueint - 1);
    cJSON_Delete(root);
    report.acknowledge(true);
  }
  assert(seen == UINT32_MAX);
  report.reset();
  assert(!report.build(0, 1, output, sizeof(output)));
  assert(!report.build(1, 0, output, sizeof(output)));
  assert(!report.build(1, 1, nullptr, sizeof(output)));
  assert(!report.build(1, 1, output, 4));
  source.broken = true;
  assert(!report.build(1, 1, output, sizeof(output)));
  source.broken = false;
  for (auto &v : source.values)
    v.clear();
  source.values[0] = "[]";
  source.values[1] = "{}";
  source.values[2] = "1 garbage";
  source.values[3] = "1e999";
  assert(!report.build(1, 1, output, sizeof(output)));
  source.values[0] = "\"" + std::string(120, 'x') + "\"";
  assert(!report.build(1, 1, output, 128)); // first candidate cannot fit
  for (auto &v : source.values)
    v.clear();
  source.values[0] = "12.5";
  source.values[1] = "true";
  cJSON_Hooks hooks{allocate, release};
  cJSON_InitHooks(&hooks);
  for (unsigned failure = 1; failure <= 70; ++failure) {
    report.reset();
    allocations = outstanding = 0;
    fail_at = failure;
    bool built = report.build(1, 1, output, sizeof(output));
    assert(outstanding == 0); // all builder allocations released even on OOM
    fail_at = 0;
    if (built) {
      root = cJSON_Parse(output);
      assert(root);
      params = cJSON_GetObjectItem(root, "params");
      for (auto *item = params->child; item; item = item->next)
        assert(cJSON_GetObjectItem(item, "value")); // never commit a value-less item
      cJSON_Delete(root);
    }
    report.acknowledge(false);
    assert(report.build(1, 2, output, sizeof(output)));
    assert(strstr(output, "12.5") && strstr(output, "true"));
    report.acknowledge(true);
    assert(outstanding == 0);
  }
  cJSON_InitHooks(nullptr);
  puts("Property report snapshot/retry/fairness fixtures passed");
}
