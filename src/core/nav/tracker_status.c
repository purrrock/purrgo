#include "purrgo/tracker_status.h"

purrgo_tracker_rec_t purrgo_tracker_rec_status(const purrgo_tracker_status_in_t *in) {
    if (in->supply_blocked) {
        return PURRGO_TRACKER_REC_LOW_POWER;
    }
    if (in->storage_full) {
        return PURRGO_TRACKER_REC_SD_FULL;
    }
    if (in->logger_state == LOGGER_STATE_ERROR || in->sd_fault) {
        return PURRGO_TRACKER_REC_SD_ERROR;
    }
    if (in->logger_mode == LOGGER_MODE_OFF) {
        return PURRGO_TRACKER_REC_OFF;
    }
    if (in->logger_state != LOGGER_STATE_RECORDING) {
        return PURRGO_TRACKER_REC_WAIT_FIX;
    }
    return PURRGO_TRACKER_REC_RECORDING;
}

purrgo_tracker_gnss_t purrgo_tracker_gnss_status(const purrgo_tracker_status_in_t *in) {
    if (in->gnss_fault) {
        return PURRGO_TRACKER_GNSS_FAULT;
    }
    return in->gnss_fix ? PURRGO_TRACKER_GNSS_OK : PURRGO_TRACKER_GNSS_NO_FIX;
}

bool purrgo_tracker_status_ok(const purrgo_tracker_status_in_t *in) {
    const purrgo_tracker_rec_t rec = purrgo_tracker_rec_status(in);

    return (rec == PURRGO_TRACKER_REC_RECORDING || rec == PURRGO_TRACKER_REC_WAIT_FIX) &&
           purrgo_tracker_gnss_status(in) != PURRGO_TRACKER_GNSS_FAULT;
}

const char *purrgo_tracker_rec_text(purrgo_tracker_rec_t status) {
    switch (status) {
        case PURRGO_TRACKER_REC_RECORDING: return "RECORDING";
        case PURRGO_TRACKER_REC_WAIT_FIX:  return "WAITING FOR FIX";
        case PURRGO_TRACKER_REC_OFF:       return "OFF (LOG SETTING)";
        case PURRGO_TRACKER_REC_SD_ERROR:  return "SD ERROR";
        case PURRGO_TRACKER_REC_SD_FULL:   return "SD CARD FULL";
        case PURRGO_TRACKER_REC_LOW_POWER: return "STOPPED: LOW BATT";
    }
    return "?";
}

const char *purrgo_tracker_gnss_text(purrgo_tracker_gnss_t status) {
    switch (status) {
        case PURRGO_TRACKER_GNSS_OK:     return "OK";
        case PURRGO_TRACKER_GNSS_NO_FIX: return "NO FIX";
        case PURRGO_TRACKER_GNSS_FAULT:  return "FAULT";
    }
    return "?";
}
