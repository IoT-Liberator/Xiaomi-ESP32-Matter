#pragma once
/* The steps of an update shown on the MCU as `down MIIO_net_change updating <step>`
 * (docs/UPDATE_PROGRESS.md). The numbers are a contract with the MCU firmware: never renumber
 * one, only add. 0..50 belong to the image that writes the update, 51..100 to the start of the
 * new image. */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
  UPDATE_STEP_WRITTEN_MAX = 49,   /* 0..49: application bytes written to the slot */
  UPDATE_STEP_READY = 50,         /* written, finalized, verified, selected: the restart follows */
  UPDATE_STEP_STARTED = 51,       /* the new image runs and its UART to the MCU is up */
  UPDATE_STEP_MAC_CRC_ERROR = 52, /* the base MAC in eFuse fails its CRC (ESP_ERR_INVALID_CRC) */
  UPDATE_STEP_MAC_OK = 55,        /* the base MAC in eFuse was read and its CRC holds */
  UPDATE_STEP_MATTER = 60,        /* the Matter stack is being started, Wi-Fi not yet */
  UPDATE_STEP_WIFI_STARTED = 65,  /* the Wi-Fi station started */
  UPDATE_STEP_NO_NETWORK = 70,    /* no network configured: none is needed for this start */
  UPDATE_STEP_CONNECTING = 75,    /* joining the configured network */
  UPDATE_STEP_CONNECTED = 80,     /* joined, with an IPv4 address */
  UPDATE_STEP_WORKING = 90,       /* the start works (Matter, Wi-Fi, MCU readback) */
  UPDATE_STEP_WAITING_OWNER = 93, /* on the network; the holder of the token was not heard yet */
  UPDATE_STEP_KEPT = 97,          /* not confirmed, kept: the other slot holds nothing to go to */
  UPDATE_STEP_DONE = 100,         /* confirmed by the checks this unit's configuration requires */
};

/* What a start after an update has shown so far. */
typedef struct {
  bool mac_crc_error;   /* the start's own check of the base MAC's eFuse CRC failed */
  bool mac_read;        /* the base MAC was read (its only failure here is the CRC's) */
  bool matter_started;  /* the Matter stack's start was begun */
  bool station_started; /* the Wi-Fi station started */
  bool station_ready;   /* the Wi-Fi broker finished its start (configuration restored) */
  bool configured;      /* a network is configured */
  bool addressed;       /* joined, with an IPv4 address */
  bool working;         /* boot health's local check holds */
  bool waiting_owner;   /* boot health waits for the token's holder only */
  bool confirmed;       /* boot health confirmed the image */
  bool kept;            /* boot health keeps the image unconfirmed */
  bool mac_crc_ignored; /* the image uses such a MAC anyway (CONFIG_ESP_MAC_IGNORE_MAC_CRC_ERROR) */
} update_start_t;

/* The step for what the start has shown: a pure function of it, so the same start always shows
 * the same steps, and a start that falls back shows the lower step again. */
uint8_t update_progress_start(const update_start_t *start);
/* 0..49 for `written` of `total` application bytes; 49 also when total is 0 or exceeded. */
/* total is at most a slot's size (well below 80 MiB, where written * 49 would overflow). */
uint8_t update_progress_written(uint32_t written, uint32_t total);

#ifdef __cplusplus
}
#endif
