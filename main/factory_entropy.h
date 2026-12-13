#pragma once
/* True random bytes for the factory record (main/factory_record.h), and nothing else.
 *
 * The hardware generator of the ESP32 only returns true random numbers while an entropy source
 * feeds it: the radio, or the SAR ADC source that bootloader_random_enable() switches on (pinned
 * ESP-IDF, docs/en/api-reference/system/random.rst). Otherwise esp_fill_random() is
 * pseudo-random. The record is generated before the radio exists, so this module switches the
 * SAR ADC source on for the first step of a start (factory_record_start()):
 *
 *   factory_entropy_open()   refuses unless Wi-Fi is uninitialised and the Bluetooth controller
 *                            idle (the source must not run beside them), then enables the source;
 *   factory_entropy_fill()   returns false, and writes nothing, outside an open bracket;
 *   factory_entropy_close()  disables the source again, as ESP-IDF requires before the radio.
 *
 * There is no other way to obtain bytes from here, and the record generator has no other source:
 * a draw outside the bracket fails instead of yielding weak values. */
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

bool factory_entropy_open(void);
bool factory_entropy_fill(void *out, size_t size);
void factory_entropy_close(void);

#ifdef __cplusplus
}
#endif
