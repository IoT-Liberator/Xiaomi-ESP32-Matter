/* Drive the firmware's planner, MIIO queue and UART parser with a virtual clock. */
#include "miot_uart.h"
#include "robot_link.h"
#include <stdio.h>
#include <string.h>

static bool capture(void *ctx, const char *bytes, size_t n) {
  bool *sent = ctx;
  if (!n || bytes[n - 1] != '\r')
    return false;
  *sent = true;
  printf("%.*s\n", (int)(n - 1), bytes);
  return true;
}

/* Explicit test requests exercise the shared cache without changing the
 * production robot poll schedule. */
static const miot_property_t history[] = {
    {9, 1, ""}, {9, 2, ""}, {9, 3, ""}, {9, 4, ""}, {9, 5, ""}};
static const miot_property_t supplies[] = {{11, 1, ""}, {11, 2, ""}, {14, 1, ""},
                                           {14, 2, ""}, {15, 1, ""}, {15, 2, ""}};
static const miot_property_t prefs[] = {{4, 1, ""}, {4, 2, ""}, {12, 1, ""}, {12, 2, ""}};
static const miot_property_t prefs_set[] = {
    {4, 1, "false"}, {4, 2, "42"}, {12, 1, "8"}, {12, 2, "true"}};

int main(void) {
  if (!robot_link_init() || !robot_link_start())
    return 1;
  bool sent = false;
  miot_uart_test_io(capture, &sent);
  rvc_task_t task;
  rvc_task_init(&task);
  rvc_view_t v = {0};
  rvc_miot_t m = {0};
  uint8_t selected = RVC_RUN_IDLE;
  char line[1024];
  while (fgets(line, sizeof(line) - 1, stdin)) {
    unsigned ms;
    int pos;
    if (sscanf(line, "%u %n", &ms, &pos) != 1)
      return 2;
    char *cmd = line + pos;
    cmd[strcspn(cmd, "\n")] = '\0';
    miot_uart_test_tick(ms);
    if (!strcmp(cmd, ":settings") || !strcmp(cmd, ":state")) {
      printf("queued %u\n", robot_link_poll(!strcmp(cmd, ":state")));
    } else if (!strcmp(cmd, ":history")) {
      printf("queued %u\n", miot_uart_request(MIOT_GET, history, sizeof history / sizeof *history));
    } else if (!strcmp(cmd, ":supplies")) {
      printf("queued %u\n",
             miot_uart_request(MIOT_GET, supplies, sizeof supplies / sizeof *supplies));
    } else if (!strcmp(cmd, ":prefs")) {
      printf("queued %u\n", miot_uart_request(MIOT_GET, prefs, sizeof prefs / sizeof *prefs));
    } else if (!strcmp(cmd, ":prefs-set")) {
      printf("queued %u\n",
             miot_uart_request(MIOT_SET, prefs_set, sizeof prefs_set / sizeof *prefs_set));
    } else if (!strcmp(cmd, ":invalid-volume")) {
      const miot_property_t bad = {4, 2, "101"};
      printf("queued %u\n", miot_uart_request(MIOT_SET, &bad, 1));
    } else if (!strncmp(cmd, ":cached ", 8)) {
      unsigned s, p;
      miot_cache_entry_t entry;
      if (sscanf(cmd + 8, "%u %u", &s, &p) != 2)
        return 5;
      puts(miot_uart_cached(s, p, &entry) ? entry.property.value : "absent");
    } else if (!strcmp(cmd, ":view")) {
      rvc_transition_t t;
      robot_link_snapshot(&m);
      robot_link_advance(&m);
      v = rvc_view(&m, &task, v.op_state, ms / 1000, &t);
      selected = robot_link_run_mode(&v, selected);
      printf("op=%u run=%u clean=%u have=%u battery=%u completion=%u paused=%u\n", v.op_state,
             v.run_mode, v.clean_mode, m.have, rvc_battery_half_percent(m.battery), t.completed,
             (unsigned)t.paused_s);
    } else if (!strcmp(cmd, ":selected")) {
      printf("selected %u\n", selected);
    } else if (!strcmp(cmd, ":sdk-idle") && selected == RVC_RUN_IDLE) {
      /* ModeBase skips the delegate if the requested mode is already selected. */
      puts("unchanged");
    } else if (!strncmp(cmd, ":network ", 9)) {
      const char *state = robot_link_network_state(cmd[9] == '1', cmd[10] == '1');
      printf("network %s %d\n", state, (int)robot_link_set_network(state));
    } else if (!strcmp(cmd, ":depth")) {
      miot_diagnostics_t d;
      miot_uart_get_diagnostics(&d);
      printf("queue %u\n", d.queue_depth);
    } else if (*cmd == ':') {
      rvc_plan_t p;
      if (!strcmp(cmd, ":edge"))
        p = rvc_plan_run_mode(&m, &v, RVC_RUN_EDGE);
      else if (!strcmp(cmd, ":auto"))
        p = rvc_plan_run_mode(&m, &v, RVC_RUN_AUTO);
      else if (!strcmp(cmd, ":idle") || !strcmp(cmd, ":sdk-idle"))
        p = rvc_plan_run_mode(&m, &v, RVC_RUN_IDLE);
      else if (!strcmp(cmd, ":max"))
        p = rvc_plan_clean_mode(&v, 3);
      else if (!strcmp(cmd, ":pause"))
        p = rvc_plan_pause(&v);
      else if (!strcmp(cmd, ":resume"))
        p = rvc_plan_resume(&v);
      else if (!strcmp(cmd, ":home"))
        p = rvc_plan_go_home(&v);
      else if (!strcmp(cmd, ":identify"))
        p = rvc_plan_identify();
      else
        return 3;
      /* A Stop with no planned steps can still cancel a queued start. */
      bool accepted = robot_link_send(&p);
      if (accepted && p.mode_status == RVC_MODE_SUCCESS) {
        if (!strcmp(cmd, ":edge"))
          selected = RVC_RUN_EDGE;
        else if (!strcmp(cmd, ":auto"))
          selected = RVC_RUN_AUTO;
        else if (!strcmp(cmd, ":idle") || !strcmp(cmd, ":sdk-idle"))
          selected = RVC_RUN_IDLE;
      }
      printf("queued %u\n", accepted ? p.count : 0);
    } else {
      size_t n = strlen(cmd);
      cmd[n] = '\r';
      cmd[n + 1] = '\0';
      sent = false;
      miot_uart_test_feed(cmd, ms);
      if (!sent)
        return 4;
    }
    fflush(stdout);
  }
  return 0;
}
