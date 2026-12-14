#pragma once

/* One controller contract per build. The standard image targets mb3.
 * The other four contracts belong exclusively to simulator images. */
#if (PURIFIER_MEB1 + PURIFIER_MB5 + PURIFIER_VB4 + PURIFIER_ZA1) > 1
#error "Select one purifier profile"
#endif

#if PURIFIER_MEB1 || PURIFIER_MB5 || PURIFIER_VB4
#define PURIFIER_MODERN 1
#else
#define PURIFIER_MODERN 0
#endif
#if PURIFIER_MODERN || PURIFIER_ZA1
#define PURIFIER_SIMULATED 1
#else
#define PURIFIER_SIMULATED 0
#endif
#if PURIFIER_MB5 || PURIFIER_VB4
#define PURIFIER_LEVELS 12
#else
#define PURIFIER_LEVELS 15
#endif
#if PURIFIER_ZA1
#define PURIFIER_HAS_MANUAL 0
#else
#define PURIFIER_HAS_MANUAL 1
#endif

#if PURIFIER_MEB1
#define MIOT_PRODUCT_MODEL "zhimi.airp.meb1"
#define MIOT_PRODUCT_NAME "Xiaomi Purifier Elite"
#define MIOT_HARDWARE_NAME "MEB1 simulator"
#define PURIFIER_BLE_PID 7979
#elif PURIFIER_MB5
#define MIOT_PRODUCT_MODEL "zhimi.airp.mb5"
#define MIOT_PRODUCT_NAME "Xiaomi Smart Purifier 4"
#define MIOT_HARDWARE_NAME "MB5 simulator"
#define PURIFIER_BLE_PID 5318
#elif PURIFIER_VB4
#define MIOT_PRODUCT_MODEL "zhimi.airp.vb4"
#define MIOT_PRODUCT_NAME "Xiaomi Purifier 4 Pro"
#define MIOT_HARDWARE_NAME "VB4 simulator"
#define PURIFIER_BLE_PID 4589
#elif PURIFIER_ZA1
#define MIOT_PRODUCT_MODEL "zhimi.airpurifier.za1"
#define MIOT_PRODUCT_NAME "Smartmi Air Purifier"
#define MIOT_HARDWARE_NAME "ZA1 simulator"
#define PURIFIER_BLE_PID 0
#endif
