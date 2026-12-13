#include "heap_trace_hooks.h"
#include "sdkconfig.h"
#if CONFIG_HEAP_USE_HOOKS
/* Bench builds only (CONFIG_HEAP_USE_HOOKS, never in sdkconfig.defaults): who holds the heap.
 * Every allocation of 256 bytes or more is recorded with its size and the two return addresses
 * above the allocator's own wrappers; its release takes it out again. The bytes held are summed
 * per pair of addresses, and heap_holders_print() prints the sums: at each new low of the largest
 * free block (main/service_report.c), so the holders at the worst moment are on the log.
 * tools/heap-holders.py symbolises the pairs against the ELF. Recorded from the allocator's own
 * context: no allocation, no lock; a sum read while it changes is off by one allocation. */
#include "esp_attr.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_rom_sys.h"
#include <stddef.h>
#include <stdint.h>

#define LIVE 384
#define CALLERS 96
/* 8 bytes an entry: the tables come out of the heap they measure (fl2 lost 7.6 KB to them; now
 * 384 x 8 + 96 x 20 = 4.9 KB). Allocations of 64 KiB or more are not expected here. */
typedef struct {
  uintptr_t ptr;
  uint16_t size;
  uint8_t caller;
} live_t;
typedef struct {
  uint32_t pc[3];
  uint32_t bytes, count;
} caller_t;
static DRAM_ATTR live_t live[LIVE];
static DRAM_ATTR caller_t callers[CALLERS];
static DRAM_ATTR unsigned lost; /* allocations not recorded: a table was full */

IRAM_ATTR void esp_heap_trace_alloc_hook(void *ptr, size_t size, uint32_t caps) {
  (void)caps;
  if (!ptr || size < 256 || size > UINT16_MAX)
    return;
  esp_backtrace_frame_t frame;
  uint32_t pc[7] = {0};
  esp_backtrace_get_start(&frame.pc, &frame.sp, &frame.next_pc);
  for (int i = 0; i < 7 && esp_backtrace_get_next_frame(&frame); ++i)
    pc[i] = esp_cpu_process_stack_pc(frame.pc);
  /* pc[0..2] are the hook, the allocator and its wrapper (heap_caps_malloc_default, malloc...):
   * the three frames above them name who asked. */
  size_t c = 0;
  while (c < CALLERS && callers[c].count &&
         (callers[c].pc[0] != pc[3] || callers[c].pc[1] != pc[4] || callers[c].pc[2] != pc[5]))
    ++c;
  if (c == CALLERS) {
    ++lost;
    return;
  }
  for (size_t i = 0; i < LIVE; ++i)
    if (!live[i].ptr) {
      live[i] = (live_t){(uintptr_t)ptr, (uint16_t)size, (uint8_t)c};
      callers[c].pc[0] = pc[3];
      callers[c].pc[1] = pc[4];
      callers[c].pc[2] = pc[5];
      callers[c].bytes += size;
      ++callers[c].count;
      return;
    }
  ++lost;
}

IRAM_ATTR void esp_heap_trace_free_hook(void *ptr) {
  if (!ptr)
    return;
  for (size_t i = 0; i < LIVE; ++i)
    if (live[i].ptr == (uintptr_t)ptr) {
      callers[live[i].caller].bytes -= live[i].size;
      live[i].ptr = 0;
      return;
    }
}

void heap_holders_print(const char *why) {
  uint32_t total = 0;
  for (size_t c = 0; c < CALLERS && callers[c].count; ++c)
    total += callers[c].bytes;
  esp_rom_printf("heap_holders: %s; %u bytes in allocations of 256 or more, %u not recorded\n", why,
                 (unsigned)total, lost);
  for (size_t c = 0; c < CALLERS && callers[c].count; ++c)
    if (callers[c].bytes)
      esp_rom_printf("HH %u %08x %08x %08x\n", (unsigned)callers[c].bytes,
                     (unsigned)callers[c].pc[0], (unsigned)callers[c].pc[1],
                     (unsigned)callers[c].pc[2]);
}
#else
void heap_holders_print(const char *why) { (void)why; }
#endif
