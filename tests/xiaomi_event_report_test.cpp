#include "xiaomi_event_report.h"
#include <cJSON.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
using Argument = XiaomiEventReport::Argument;
struct Source {
  std::string value;
  static bool read(void *ctx, size_t index, XiaomiPropertyReport::Value &out) {
    auto &s = *static_cast<Source *>(ctx);
    if (index || s.value.empty())
      return false;
    out.siid = 2;
    out.piid = 2;
    snprintf(out.json, sizeof(out.json), "%s", s.value.c_str());
    return true;
  }
};
static char output[2040];
/* The message as a consumer of JSON reads it; the identifiers of the occurrence returned. */
static unsigned parsed(const char *did, unsigned id, int arguments) {
  cJSON *root = cJSON_Parse(output);
  assert(root && cJSON_GetObjectItem(root, "id")->valuedouble == id);
  assert(!strcmp(cJSON_GetObjectItem(root, "method")->valuestring, "event_occured"));
  cJSON *params = cJSON_GetObjectItem(root, "params");
  assert(cJSON_IsObject(params));
  assert(!strcmp(cJSON_GetObjectItem(params, "did")->valuestring, did));
  cJSON *list = cJSON_GetObjectItem(params, "arguments");
  assert(cJSON_IsArray(list) && cJSON_GetArraySize(list) == arguments);
  for (cJSON *item = list->child; item; item = item->next)
    assert(cJSON_IsNumber(cJSON_GetObjectItem(item, "piid")) && cJSON_GetObjectItem(item, "value"));
  unsigned key = cJSON_GetObjectItem(params, "siid")->valueint * 100 +
                 cJSON_GetObjectItem(params, "eiid")->valueint;
  cJSON_Delete(root);
  return key;
}
static void queue() {
  XiaomiEventReport events;
  assert(!events.build(1, 1, 0, output, sizeof(output))); // nothing waits
  events.acknowledge(true);                               // nothing in flight
  // The four published occurrences of the model, in the order they came.
  Argument status{1, "3"};
  assert(events.push(8, 1, nullptr, 0, 1000) && events.push(9, 1, nullptr, 0, 1001));
  assert(events.push(9, 2, nullptr, 0, 1002) && events.push(15, 1, &status, 1, 1003));
  assert(!events.push(8, 1, nullptr, 0, 1004) && events.dropped() == 1); // a fifth is not kept
  assert(!events.build(0, 1, 2000, output, sizeof(output)));
  assert(!events.build(1, 0, 2000, output, sizeof(output)));
  assert(!events.build(1, 1, 2000, nullptr, sizeof(output)));
  assert(!events.build(1, 1, 2000, output, XiaomiEventReport::MinOutput - 1));
  assert(events.build(UINT64_MAX, 7, 2000, output, sizeof(output)));
  assert(parsed("18446744073709551615", 7, 0) == 801);
  assert(!events.build(1, 8, 2000, output, sizeof(output))); // one in flight
  events.expire(1000000);                                    // never under an upload in flight
  events.acknowledge(true);
  events.acknowledge(true);                    // a second answer changes nothing
  assert(events.push(8, 2, nullptr, 0, 2001)); // the place is free again
  // Not acknowledged: the same occurrence again, `retry` counting the earlier sends, until it is.
  for (unsigned attempt = 0; attempt < 5; ++attempt) {
    assert(events.build(5, 10 + attempt, 3000, output, sizeof(output), 1700000000));
    assert(parsed("5", 10 + attempt, 0) == 901);
    cJSON *root = cJSON_Parse(output);
    assert(cJSON_GetObjectItem(root, "retry")->valuedouble == attempt);
    assert(cJSON_GetObjectItem(root, "timestamp")->valuedouble == 1700000000);
    assert(cJSON_GetObjectItem(root, "tick")->valuedouble == 30);
    cJSON_Delete(root);
    events.acknowledge(attempt == 4);
  }
  assert(events.dropped() == 1);
  assert(events.build(5, 20, 3000, output, sizeof(output)) && parsed("5", 20, 0) == 902);
  assert(strstr(output, "\"retry\":0,\"timestamp\":0,\"tick\":30}"));
  events.acknowledge(false); // one failure, then
  assert(events.build(5, 21, 3000, output, sizeof(output)) && parsed("5", 21, 0) == 902);
  assert(strstr(output, "\"retry\":1,"));
  events.acknowledge(true);
  assert(events.build(5, 22, 3000, output, sizeof(output)) && parsed("5", 22, 1) == 1501);
  assert(strstr(output, "\"arguments\":[{\"piid\":1,\"value\":3}]"));
  events.acknowledge(true);
  // Age: 30 min after it came an occurrence is still sent, after that it is not.
  constexpr uint64_t Age = XiaomiEventReport::MaxAgeMs;
  assert(events.build(5, 23, 2001 + Age, output, sizeof(output)) && parsed("5", 23, 0) == 802);
  events.acknowledge(false);
  assert(!events.build(5, 24, 2001 + Age + 1, output, sizeof(output)) && events.dropped() == 2);
  // Without a session the old ones leave their places to the new ones.
  constexpr uint64_t Base = 4000000;
  for (unsigned i = 0; i < 4; ++i)
    assert(events.push(9, 2, nullptr, 0, Base + i));
  events.expire(Base + Age + 2);
  assert(events.dropped() == 4 && events.push(8, 1, nullptr, 0, Base + Age + 70000));
  events.expire(Base - 1); // a clock behind the occurrence drops nothing
  assert(events.dropped() == 4);
  for (unsigned id = 30; id < 33; ++id) {
    assert(events.build(5, id, Base + Age + 2, output, sizeof(output)));
    assert(parsed("5", id, 0) == (id == 32 ? 801u : 902u));
    events.acknowledge(true);
  }
  assert(!events.build(5, 33, Base + Age + 2, output, sizeof(output)));
}
static void arguments() {
  XiaomiEventReport events;
  unsigned dropped = 0;
  // Every scalar spelling the UART engine lets through arrives as the same JSON value.
  Argument scalars[] = {{1, "true"}, {2, "-12.5e3"}, {65535, "\"a\\\"b,c:{d} \\u00e9\\\\\""}};
  assert(events.push(15, 1, scalars, 3, 0));
  assert(events.build(1, 1, 0, output, sizeof(output)) && parsed("1", 1, 3) == 1501);
  cJSON *root = cJSON_Parse(output);
  cJSON *list = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "params"), "arguments");
  assert(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetArrayItem(list, 0), "value")));
  assert(cJSON_GetObjectItem(cJSON_GetArrayItem(list, 1), "value")->valuedouble == -12500);
  cJSON *text = cJSON_GetArrayItem(list, 2);
  assert(cJSON_GetObjectItem(text, "piid")->valueint == 65535);
  assert(!strcmp(cJSON_GetObjectItem(text, "value")->valuestring, "a\"b,c:{d} \xc3\xa9\\"));
  cJSON_Delete(root);
  events.acknowledge(true);
  // What could change the message around the value is not kept.
  const char *refused[] = {"",        "1,\"x\":2", "1}",    "[1]",  "{}",     "1 2",
                           "\"open",  "\"a\"b\"",  "\"a\\", "a\"b", "\"a\"}", "1:2",
                           "\"a\\\"", "\"\"\"",    "true]", "\"",   "nu\"ll", nullptr};
  for (const char *value : refused) {
    Argument bad[] = {{1, "1"}, {2, value}};
    assert(!events.push(15, 1, bad, 2, 0) && events.dropped() == ++dropped);
  }
  Argument one{1, "1"};
  assert(!events.push(0, 1, nullptr, 0, 0) && !events.push(1, 0, nullptr, 0, 0));
  assert(!events.push(15, 1, nullptr, 1, 0));
  Argument five[] = {one, one, one, one, one};
  assert(!events.push(15, 1, five, 5, 0)); // more arguments than are kept
  dropped += 4;
  assert(events.dropped() == dropped && !events.build(1, 2, 0, output, sizeof(output)));
  // The longest value that fits beside its key, and the first that does not.
  std::string fits = "\"" + std::string(XiaomiEventReport::ArgumentsSize - 22, 'x') + "\"";
  Argument longest{9, fits.c_str()};
  assert(events.push(65535, 65535, &longest, 1, 0));
  assert(events.build(UINT64_MAX, UINT32_MAX, 0, output, sizeof(output)));
  assert(strlen(output) < XiaomiEventReport::MinOutput &&
         parsed("18446744073709551615", UINT32_MAX, 1) == 6553500 + 65535);
  events.acknowledge(true);
  fits.insert(1, "x");
  longest.json = fits.c_str();
  assert(!events.push(65535, 65535, &longest, 1, 0) && events.dropped() == dropped + 1);
  assert(events.push(8, 1, five, XiaomiEventReport::MaxArguments, 0));
}
static void uploads() {
  Source source;
  XiaomiPropertyReport properties(&source, Source::read);
  XiaomiEventReport events;
  XiaomiUploads mux(events, properties);
  auto is_event = [] { return strstr(output, "event_occured") != nullptr; };
  assert(!mux.build(1, 1, 0, output, sizeof(output)));
  mux.acknowledge(false); // the session ends with nothing in flight
  source.value = "true";
  assert(events.push(9, 2, nullptr, 0, 0) && events.push(8, 1, nullptr, 0, 0));
  // Occurrences go first and in their order, then the state.
  assert(mux.build(1, 1, 0, output, sizeof(output)) && is_event() && parsed("1", 1, 0) == 902);
  mux.acknowledge(true);
  assert(mux.build(1, 2, 0, output, sizeof(output)) && is_event() && parsed("1", 2, 0) == 801);
  // An occurrence that failed lets a waiting property batch pass, then is tried again.
  mux.acknowledge(false);
  assert(mux.build(1, 3, 0, output, sizeof(output)) && !is_event());
  assert(strstr(output, "properties_changed") && strstr(output, "\"value\":true"));
  mux.acknowledge(true);
  assert(mux.build(1, 4, 0, output, sizeof(output)) && is_event() && parsed("1", 4, 0) == 801);
  // With no property batch waiting, the failed occurrence is the next upload.
  mux.acknowledge(false);
  assert(mux.build(1, 5, 0, output, sizeof(output)) && is_event() && parsed("1", 5, 0) == 801);
  mux.acknowledge(true);
  assert(!events.dropped() && !mux.build(1, 6, 0, output, sizeof(output)));
  // A failed property batch is not taken for an occurrence, and is sent again.
  source.value = "false";
  assert(mux.build(1, 7, 0, output, sizeof(output)) && !is_event());
  assert(events.push(8, 1, nullptr, 0, 0));
  mux.acknowledge(false);
  assert(mux.build(1, 8, 0, output, sizeof(output)) && is_event());
  mux.acknowledge(true);
  assert(mux.build(1, 9, 0, output, sizeof(output)) && strstr(output, "\"value\":false"));
  mux.acknowledge(true);
  assert(!mux.build(1, 10, 0, output, sizeof(output)));
}
/* The producer never waits for the consumer; what it was told is kept arrives once, in order. */
static void two_tasks() {
  static XiaomiEventReport events;
  constexpr unsigned Total = 20000;
  static std::atomic<unsigned> kept{0};
  std::thread producer([] {
    for (unsigned i = 1; i <= Total; ++i) {
      char text[12];
      snprintf(text, sizeof(text), "%u", i);
      Argument argument{1, text};
      kept += events.push(8, 1, &argument, 1, i);
    }
  });
  unsigned received = 0, last = 0;
  char local[XiaomiEventReport::MinOutput];
  for (bool done = false; !done;) {
    done = kept + events.dropped() == Total;
    while (events.build(1, 1, 0, local, sizeof(local))) {
      unsigned value = 0;
      assert(sscanf(strstr(local, "\"value\":"), "\"value\":%u", &value) == 1 && value > last);
      last = value;
      ++received;
      events.acknowledge(true);
    }
  }
  producer.join();
  assert(received == kept && received + events.dropped() == Total && received);
}
int main() {
  queue();
  arguments();
  uploads();
  two_tasks();
  puts("Event report order/retry/age/overflow fixtures passed");
}
