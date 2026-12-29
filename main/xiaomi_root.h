#pragma once
/* Public stock Mijia Root. Reuse the bundle input verbatim. Xtensa GCC 15
 * embeds the DER bytes in flash, which outlive the TLS client context. */
static constexpr unsigned char XiaomiRoot[] = {
#embed "certs/mijia-root.der"
};
