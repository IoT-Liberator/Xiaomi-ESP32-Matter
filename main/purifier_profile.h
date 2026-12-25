#pragma once
#include <stdint.h>

/* The purifier the image runs on. An image for one model (PURIFIER_MEB1, _MB5, _VB4 or _ZA1 set
 * by the build, none for the 3H) has it as a constant, and the compiler drops the rest. The image
 * for all five (PURIFIER_UNIFIED) finds it at the start, before the MCU link and Matter
 * (main/purifier_select.c). Both read the same names below. */
#define PURIFIER_ID_UNKNOWN 0
#define PURIFIER_ID_MB3 1
#define PURIFIER_ID_MEB1 2
#define PURIFIER_ID_MB5 3
#define PURIFIER_ID_VB4 4
#define PURIFIER_ID_ZA1 5
#define PURIFIER_IDS 6

#if (PURIFIER_MEB1 + PURIFIER_MB5 + PURIFIER_VB4 + PURIFIER_ZA1 + PURIFIER_UNIFIED) > 1
#error "Select one purifier profile"
#endif

#if PURIFIER_UNIFIED
#ifdef __cplusplus
extern "C" {
#endif
extern uint8_t purifier_id; /* set once, before anything reads it */
#ifdef __cplusplus
}
#endif
#define PURIFIER_WITH_RAW_LOADER 1
#define PURIFIER_WITH_MCU_UPDATE 1
#else
#if PURIFIER_MEB1
#define purifier_id PURIFIER_ID_MEB1
#elif PURIFIER_MB5
#define purifier_id PURIFIER_ID_MB5
#elif PURIFIER_VB4
#define purifier_id PURIFIER_ID_VB4
#elif PURIFIER_ZA1
#define purifier_id PURIFIER_ID_ZA1
#else
#define purifier_id PURIFIER_ID_MB3
#endif
/* What is compiled in at all, for #if. */
#define PURIFIER_WITH_RAW_LOADER                                                                   \
  (purifier_id == PURIFIER_ID_MB5 || purifier_id == PURIFIER_ID_VB4 ||                             \
   purifier_id == PURIFIER_ID_ZA1)
#define PURIFIER_WITH_MCU_UPDATE (purifier_id == PURIFIER_ID_MB3 || PURIFIER_WITH_RAW_LOADER)
#endif

#undef PURIFIER_MEB1
#undef PURIFIER_MB5
#undef PURIFIER_VB4
#undef PURIFIER_ZA1
#define PURIFIER_MEB1 (purifier_id == PURIFIER_ID_MEB1)
#define PURIFIER_MB5 (purifier_id == PURIFIER_ID_MB5)
#define PURIFIER_VB4 (purifier_id == PURIFIER_ID_VB4)
#define PURIFIER_ZA1 (purifier_id == PURIFIER_ID_ZA1)

/* The MIIO dialect of Elite, 4 and 4 Pro. */
#define PURIFIER_MODERN (purifier_id >= PURIFIER_ID_MEB1 && purifier_id <= PURIFIER_ID_VB4)
/* Everything but the 3H. */
#define PURIFIER_COMPANION (purifier_id != PURIFIER_ID_MB3)
/* 4 and 4 Pro: 12 speeds, and a filter tag whose absence is fault 4. */
#define PURIFIER_FILTER_TAG (purifier_id == PURIFIER_ID_MB5 || purifier_id == PURIFIER_ID_VB4)
#define PURIFIER_LEVELS (PURIFIER_FILTER_TAG ? 12 : 15)
/* The products whose controller can be updated (docs/MCU_UPDATE.md). */
#define PURIFIER_MCU_UPDATE (purifier_id != PURIFIER_ID_MEB1 && purifier_id != PURIFIER_ID_UNKNOWN)
/* 4, 4 Pro and Smartmi: a transfer file with checks of its own, written over the application. */
#define PURIFIER_RAW_LOADER                                                                        \
  (purifier_id == PURIFIER_ID_MB5 || purifier_id == PURIFIER_ID_VB4 ||                             \
   purifier_id == PURIFIER_ID_ZA1)
#define PURIFIER_HAS_MANUAL (purifier_id != PURIFIER_ID_ZA1)

#if PURIFIER_UNIFIED
#define PURIFIER_BOARD_NAME(board) board
#elif PURIFIER_CANDIDATE
#define PURIFIER_BOARD_NAME(board) board " candidate"
#else
#define PURIFIER_BOARD_NAME(board) board " simulator"
#endif

/* model, name, hardware, BLE product, RPM of the highest speed */
// clang-format off
#define PURIFIER_PRODUCT_MB3                                                                       \
  {"zhimi.airpurifier.mb3", "Mi Air Purifier 3H", "MB3 prototype", 0, 2150}
#define PURIFIER_PRODUCT_MEB1                                                                      \
  {"zhimi.airp.meb1", "Xiaomi Purifier Elite", PURIFIER_BOARD_NAME("MEB1"), 7979, 1700}
#define PURIFIER_PRODUCT_MB5                                                                       \
  {"zhimi.airp.mb5", "Xiaomi Smart Purifier 4", PURIFIER_BOARD_NAME("MB5"), 5318, 2000}
#define PURIFIER_PRODUCT_VB4                                                                       \
  {"zhimi.airp.vb4", "Xiaomi Purifier 4 Pro", PURIFIER_BOARD_NAME("VB4"), 4589, 1650}
#define PURIFIER_PRODUCT_ZA1                                                                       \
  {"zhimi.airpurifier.za1", "Smartmi Air Purifier", PURIFIER_BOARD_NAME("ZA1"), 0, 2150}
// clang-format on
typedef struct {
  const char *model, *name, *hardware;
  uint16_t ble_pid, full_rpm;
} purifier_product_t;
#if PURIFIER_UNIFIED
#ifdef __cplusplus
extern "C" {
#endif
extern const purifier_product_t purifier_products[PURIFIER_IDS]; /* empty strings while unknown */
/* The id of a MIIO model name, PURIFIER_ID_UNKNOWN for another device. */
uint8_t purifier_id_of(const char *model);
/* The controller named its model (`model <name>`): the only one who knows it for certain. Called
 * with the MIIO lock held. */
void purifier_announced(uint8_t id);
/* The announced model when it is not the one this start chose, otherwise PURIFIER_ID_UNKNOWN. */
uint8_t purifier_contradicted(void);
#ifdef __cplusplus
}
#endif
#define PURIFIER_PRODUCT (purifier_products[purifier_id])
#else
#if purifier_id == PURIFIER_ID_MEB1
static const purifier_product_t purifier_product = PURIFIER_PRODUCT_MEB1;
#elif purifier_id == PURIFIER_ID_MB5
static const purifier_product_t purifier_product = PURIFIER_PRODUCT_MB5;
#elif purifier_id == PURIFIER_ID_VB4
static const purifier_product_t purifier_product = PURIFIER_PRODUCT_VB4;
#elif purifier_id == PURIFIER_ID_ZA1
static const purifier_product_t purifier_product = PURIFIER_PRODUCT_ZA1;
#else
static const purifier_product_t purifier_product = PURIFIER_PRODUCT_MB3;
#endif
#define PURIFIER_PRODUCT purifier_product
#endif
#define MIOT_PRODUCT_MODEL (PURIFIER_PRODUCT.model)
#define MIOT_PRODUCT_NAME (PURIFIER_PRODUCT.name)
#define MIOT_HARDWARE_NAME (PURIFIER_PRODUCT.hardware)
#define PURIFIER_BLE_PID (PURIFIER_PRODUCT.ble_pid)
#define PURIFIER_FULL_RPM (PURIFIER_PRODUCT.full_rpm)
