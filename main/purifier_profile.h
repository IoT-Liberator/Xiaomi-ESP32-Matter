#pragma once

/* Each additional controller uses its own MIIO map in both simulation and candidate builds.
 * PURIFIER_COMPANION selects that map independently of the image's OTA identity. */
#if (PURIFIER_MEB1 + PURIFIER_MB5 + PURIFIER_VB4 + PURIFIER_ZA1) > 1
#error "Select one purifier profile"
#endif

#ifndef PURIFIER_VB4
#define PURIFIER_VB4 0 /* also read in expressions */
#endif

#if PURIFIER_MEB1 || PURIFIER_MB5 || PURIFIER_VB4
#define PURIFIER_MODERN 1
#else
#define PURIFIER_MODERN 0
#endif
#if PURIFIER_MODERN || PURIFIER_ZA1
#define PURIFIER_COMPANION 1
#else
#define PURIFIER_COMPANION 0
#endif
#if PURIFIER_MB5 || PURIFIER_VB4
#define PURIFIER_LEVELS 12
#else
#define PURIFIER_LEVELS 15
#endif
/* 4 and 4 Pro read the filter tag, and report a missing one as fault 4. */
#if PURIFIER_MB5 || PURIFIER_VB4
#define PURIFIER_FILTER_TAG 1
#else
#define PURIFIER_FILTER_TAG 0
#endif
/* The products whose controller this image can update (docs/MCU_UPDATE.md). */
#if PURIFIER_COMPANION && !PURIFIER_VB4
#define PURIFIER_MCU_UPDATE 0
#else
#define PURIFIER_MCU_UPDATE 1
#endif
#if PURIFIER_ZA1
#define PURIFIER_HAS_MANUAL 0
#else
#define PURIFIER_HAS_MANUAL 1
#endif

#if PURIFIER_CANDIDATE
#define PURIFIER_BOARD_NAME(board) board " candidate"
#else
#define PURIFIER_BOARD_NAME(board) board " simulator"
#endif

#if PURIFIER_MEB1
#define MIOT_PRODUCT_MODEL "zhimi.airp.meb1"
#define MIOT_PRODUCT_NAME "Xiaomi Purifier Elite"
#define MIOT_HARDWARE_NAME PURIFIER_BOARD_NAME("MEB1")
#define PURIFIER_BLE_PID 7979
#elif PURIFIER_MB5
#define MIOT_PRODUCT_MODEL "zhimi.airp.mb5"
#define MIOT_PRODUCT_NAME "Xiaomi Smart Purifier 4"
#define MIOT_HARDWARE_NAME PURIFIER_BOARD_NAME("MB5")
#define PURIFIER_BLE_PID 5318
#elif PURIFIER_VB4
#define MIOT_PRODUCT_MODEL "zhimi.airp.vb4"
#define MIOT_PRODUCT_NAME "Xiaomi Purifier 4 Pro"
#define MIOT_HARDWARE_NAME PURIFIER_BOARD_NAME("VB4")
#define PURIFIER_BLE_PID 4589
#elif PURIFIER_ZA1
#define MIOT_PRODUCT_MODEL "zhimi.airpurifier.za1"
#define MIOT_PRODUCT_NAME "Smartmi Air Purifier"
#define MIOT_HARDWARE_NAME PURIFIER_BOARD_NAME("ZA1")
#define PURIFIER_BLE_PID 0
#endif
