// Stand-in for CHIP in the SDK-free host suites.
#include "base64_text.h"
#include <openssl/evp.h>
void base64_text(const uint8_t *in, uint16_t size, char *out) {
  EVP_EncodeBlock((unsigned char *)out, in, size);
}
