#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Single owner on the isolated bench. Frames include CR, with no trailing NUL. */
#define BENCH_PEER_FRAME_MAX 160
void bench_peer_init(void);
bool bench_peer_receive(const char *line, size_t length, uint32_t now_ms);
size_t bench_peer_next(char *out, size_t capacity, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
