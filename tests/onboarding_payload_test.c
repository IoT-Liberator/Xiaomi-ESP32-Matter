/* The onboarding payload encoders against vectors of the pinned connectedhomeip
 * (sdk-versions.json): src/setup_payload/tests/run_python_setup_payload_test.py, TestHelpers.h and
 * TestManualCode.cpp, and the published code of its examples (passcode 20202021, discriminator
 * 3840). None of these is a credential of a unit. */
#include "onboarding_payload.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  onboarding_fields_t fields;
  const char *code;
} vector_t;

static const vector_t qr_vectors[] = {
    {{4891, 2, 0, 2, 3431, 49910688}, "MT:U9VJ0OMV172PX813210"},
    {{0, 0, 0, 4, 3840, 20202021}, "MT:00000CQM00KA0648G00"},
    {{1, 1, 1, 4, 3781, 12349876}, "MT:A3L90ARR15G6N57Y900"},
    {{65523, 32920, 2, 4, 2310, 23005908}, "MT:MZWA6G6026O2XP0II00"},
    {{4387, 18, 2, 2, 3091, 43338551}, "MT:KSNK4M5113-JPR4UY00"},
    {{9029, 4131, 2, 6, 80, 54757432}, "MT:0A.T0P--00Y0OJ0.510"},
    {{69, 16, 1, 7, 174, 81235604}, "MT:EPX0482F26DAVY09R10"},
    /* TestHelpers.h, GetDefaultPayload(): soft access point, discriminator 128, passcode 2048. */
    {{12, 1, 0, 1, 128, 2048}, "MT:M5L90MP500K64J00000"},
    {{12, 1, 0, 1, 129, 2049}, "MT:M5L90U.D010K4J00000"},
    {{12, 1, 0, 1, 130, 2050}, "MT:M5L900CM02IX4J00000"},
    {{12, 1, 0, 1, 131, 2051}, "MT:M5L908OU03-85J00000"},
};

/* The manual code carries the upper four bits of the discriminator only. */
static const vector_t manual_vectors[] = {
    {{4387, 18, 2, 0, 12 << 8, 43338551}, "702871264504387000187"},
    {{9029, 4131, 2, 0, 0, 54757432}, "402104334209029041311"},
    {{69, 16, 2, 0, 0, 81235604}, "403732495800069000166"},
    {{0xFFF1, 0x8001, 0, 0, 3840, 20202021}, "34970112332"},
};

int main(void) {
  char qr[ONBOARDING_QR_SIZE], manual[ONBOARDING_MANUAL_SIZE];
  for (size_t i = 0; i < sizeof(qr_vectors) / sizeof(qr_vectors[0]); ++i) {
    assert(onboarding_qr(&qr_vectors[i].fields, qr));
    assert(!strcmp(qr, qr_vectors[i].code));
    assert(strlen(qr) == ONBOARDING_QR_SIZE - 1);
  }
  for (size_t i = 0; i < sizeof(manual_vectors) / sizeof(manual_vectors[0]); ++i) {
    assert(onboarding_manual(&manual_vectors[i].fields, manual));
    assert(!strcmp(manual, manual_vectors[i].code));
  }
  /* TestManualCode.cpp states its expectations without the check digit and appends the
   * reference implementation's; the digits below are the ones that implementation yields. */
  onboarding_fields_t fields = {0, 0, 0, 0, 2560, 12345679};
  assert(onboarding_manual(&fields, manual) && !strncmp(manual, "2412950753", 10));
  assert(strlen(manual) == 11 && manual[10] == onboarding_check_digit("2412950753"));
  fields.flow = 2;
  assert(onboarding_manual(&fields, manual) && !strncmp(manual, "64129507530000000000", 20));
  fields.vendor_id = 45367;
  fields.product_id = 14526;
  assert(onboarding_manual(&fields, manual) && !strncmp(manual, "64129507534536714526", 20));
  assert(strlen(manual) == 21);
  /* The vendor and product id do not enter the short code. */
  fields.flow = 0;
  assert(onboarding_manual(&fields, manual) && !strncmp(manual, "2412950753", 10));
  /* Only the upper four bits of the discriminator enter the manual code. */
  fields.discriminator = 2560 + 255;
  assert(onboarding_manual(&fields, manual) && !strncmp(manual, "2412950753", 10));

  /* The check digit: every single-digit error and every adjacent transposition is detected. */
  assert(onboarding_check_digit("") == '0');
  assert(onboarding_check_digit("236") == '3'); /* the textbook example of Verhoeff's scheme */
  assert(onboarding_check_digit("12a4") == 0 && onboarding_check_digit(NULL) == 0);
  char code[12] = "3497011233";
  char check = onboarding_check_digit(code);
  assert(check == '2');
  for (int position = 0; position < 10; ++position) {
    char original = code[position];
    for (char digit = '0'; digit <= '9'; ++digit) {
      code[position] = digit;
      assert((onboarding_check_digit(code) == check) == (digit == original));
    }
    code[position] = original;
    if (position < 9 && code[position] != code[position + 1]) {
      char next = code[position + 1];
      code[position + 1] = original;
      code[position] = next;
      assert(onboarding_check_digit(code) != check);
      code[position] = original;
      code[position + 1] = next;
    }
  }

  /* Passcodes the specification excludes, and the bounds. */
  static const uint32_t excluded[] = {0,        11111111, 22222222, 33333333, 44444444,
                                      55555555, 66666666, 77777777, 88888888, 99999999,
                                      12345678, 87654321, 99999999, 100000000, 0x7FFFFFF,
                                      0xFFFFFFFF};
  for (size_t i = 0; i < sizeof(excluded) / sizeof(excluded[0]); ++i) {
    assert(!onboarding_passcode_valid(excluded[i]));
    fields = (onboarding_fields_t){0xFFF2, 0x8001, 0, 6, 1, excluded[i]};
    memset(qr, 'x', sizeof(qr));
    memset(manual, 'x', sizeof(manual));
    assert(!onboarding_qr(&fields, qr) && qr[0] == '\0');
    assert(!onboarding_manual(&fields, manual) && manual[0] == '\0');
  }
  assert(onboarding_passcode_valid(1) && onboarding_passcode_valid(ONBOARDING_PASSCODE_MAX));
  assert(onboarding_passcode_valid(12345679) && onboarding_passcode_valid(11111112));
  /* Fields out of range, and missing arguments. */
  fields = (onboarding_fields_t){0xFFF2, 0x8001, 0, 6, 4096, 2048};
  assert(!onboarding_qr(&fields, qr) && !onboarding_manual(&fields, manual));
  fields = (onboarding_fields_t){0xFFF2, 0x8001, 3, 6, 1, 2048};
  assert(!onboarding_qr(&fields, qr) && !onboarding_manual(&fields, manual));
  assert(!onboarding_qr(NULL, qr) && !onboarding_manual(NULL, manual));
  fields.flow = 0;
  assert(!onboarding_qr(&fields, NULL) && !onboarding_manual(&fields, NULL));
  /* Extremes of every field stay inside the buffers and the alphabet. */
  fields = (onboarding_fields_t){0xFFFF, 0xFFFF, 2, 0xFF, 4095, ONBOARDING_PASSCODE_MAX};
  assert(onboarding_qr(&fields, qr) && strlen(qr) == ONBOARDING_QR_SIZE - 1);
  assert(strspn(qr + 3, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-.") == 19);
  assert(onboarding_manual(&fields, manual) && strlen(manual) == 21);
  assert(strspn(manual, "0123456789") == 21);
  puts("onboarding payload tests passed");
  return 0;
}
