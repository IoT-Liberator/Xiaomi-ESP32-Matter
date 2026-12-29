#include "base64_text.h"
#include <lib/support/Base64.h>

void base64_text(const uint8_t *in, uint16_t size, char *out) {
  out[chip::Base64Encode(in, size, out)] = 0;
}
