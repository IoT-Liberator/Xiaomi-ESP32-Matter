#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// Fixed-size protocol fields only. Capacity includes the terminating NUL.
#define BASE64_TEXT_SIZE(bytes) (((bytes) + 2) / 3 * 4 + 1)
void base64_text(const uint8_t *in, uint16_t size, char *out);
#ifdef __cplusplus
}
#endif
