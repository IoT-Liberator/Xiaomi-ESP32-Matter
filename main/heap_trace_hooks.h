#pragma once
#ifdef __cplusplus
extern "C" {
#endif
/* Bench builds with CONFIG_HEAP_USE_HOOKS: the bytes held per caller in allocations of 256 bytes
 * or more, one "HH bytes pc pc pc" line each (main/heap_trace_hooks.c). Nothing otherwise. */
void heap_holders_print(const char *why);
#ifdef __cplusplus
}
#endif
