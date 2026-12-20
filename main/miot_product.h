#pragma once

/* Select once per firmware. Both the UART identity and the station adapter
 * use this model. Stock RVC retains its original polling policy. */
#if defined(MIOT_PRODUCT_MJSTG1) && MIOT_PRODUCT_MJSTG1
#define MIOT_PRODUCT_MODEL "mijia.vacuum.v2"
#define MIOT_REQUEST_MCU_VERSION 0
#define MIOT_TASK_NAME "robot"
#define MIOT_ASCII_STACK_BYTES 8192
#define MIOT_PRODUCT_NAME "Mi Robot Vacuum-Mop Essential"
#define MIOT_HARDWARE_NAME "MJSTG1"
#else
#include "purifier_profile.h"
#ifndef MIOT_PRODUCT_MODEL
#define MIOT_PRODUCT_MODEL "zhimi.airpurifier.mb3"
#endif
#define MIOT_REQUEST_MCU_VERSION 1
#define MIOT_TASK_NAME "xiaomi"
#define MIOT_ASCII_STACK_BYTES 12288
#if !PURIFIER_COMPANION
#define MIOT_PRODUCT_NAME "Mi Air Purifier 3H"
#define MIOT_HARDWARE_NAME "MB3 prototype"
#endif
#endif
