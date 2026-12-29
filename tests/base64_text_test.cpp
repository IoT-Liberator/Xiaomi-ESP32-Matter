#include "base64_text.h"
#include <lib/support/Base64.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <openssl/evp.h>

// Exercise all three padding cases with the actual connectedhomeip codec.
int main() {
  unsigned char data[97], expected[BASE64_TEXT_SIZE(sizeof data)], decoded[99];
  char encoded[sizeof expected];
  for (unsigned i = 0; i < sizeof data; ++i) {
    data[i] = static_cast<unsigned char>(i * 197 + 251);
    auto n = static_cast<uint16_t>(i + 1);
    int chars = EVP_EncodeBlock(expected, data, n);
    base64_text(data, n, encoded);
    assert(chars > 0 && !memcmp(encoded, expected, chars + 1));
    assert(chip::Base64Decode(encoded, chars, decoded) == n);
    assert(!memcmp(decoded, data, n));
  }
  puts("CHIP Base64: 97 lengths including OTS, salt and verifier passed");
}
