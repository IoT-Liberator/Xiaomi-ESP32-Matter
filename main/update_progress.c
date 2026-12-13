#include "update_progress.h"

uint8_t update_progress_start(const update_start_t *s) {
  /* A MAC CRC error never ends at 100 in an image that cannot use that MAC: its radio start
   * aborts. An image that uses it anyway goes on, and shows 52 where 55 (CRC holds) would be. */
  if (s->mac_crc_error && !s->mac_crc_ignored)
    return UPDATE_STEP_MAC_CRC_ERROR;
  if (s->confirmed)
    return UPDATE_STEP_DONE;
  if (s->kept)
    return UPDATE_STEP_KEPT;
  if (!s->mac_read)
    return UPDATE_STEP_STARTED;
  if (!s->matter_started)
    return s->mac_crc_error ? UPDATE_STEP_MAC_CRC_ERROR : UPDATE_STEP_MAC_OK;
  if (!s->station_started)
    return UPDATE_STEP_MATTER;
  if (!s->station_ready)
    return UPDATE_STEP_WIFI_STARTED;
  if (!s->configured)
    return s->working ? UPDATE_STEP_WORKING : UPDATE_STEP_NO_NETWORK;
  if (!s->addressed)
    return UPDATE_STEP_CONNECTING;
  if (!s->working)
    return UPDATE_STEP_CONNECTED;
  return s->waiting_owner ? UPDATE_STEP_WAITING_OWNER : UPDATE_STEP_WORKING;
}

uint8_t update_progress_written(uint32_t written, uint32_t total) {
  if (!total || written >= total)
    return UPDATE_STEP_WRITTEN_MAX;
  return (uint8_t)(written * UPDATE_STEP_WRITTEN_MAX / total);
}
