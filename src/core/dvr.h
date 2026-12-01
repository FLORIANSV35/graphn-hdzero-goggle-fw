#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

#include "msp_displayport.h"

typedef enum {
    DVR_TOGGLE,
    DVR_STOP,
    DVR_START,
} osd_dvr_cmd_t;

extern bool dvr_is_recording;
extern bool record_pending;

void dvr_update_status();
void dvr_select_audio_source(uint8_t audio_source);
void dvr_set_dvr_audio_volume(int volume);
void dvr_set_live_audio_volume(int volume);
void dvr_set_mic_gain(int gain);
void dvr_set_linein_gain(int gain);
void dvr_mute_live_audio(void);
void dvr_restore_live_audio(void);
void dvr_enable_line_out(bool enable);
bool dvr_live_audio_is_enabled(void);
// True when there is enough room on the card to begin a recording. With rolling
// recording enabled the recorder frees space itself, so a nearly full card is no
// longer a reason to refuse the start.
bool dvr_space_allows_start(void);
void dvr_cmd(osd_dvr_cmd_t cmd);
// Start/stop requested by the ELRS backpack: a stop honours the DVR stop delay.
void dvr_cmd_remote(osd_dvr_cmd_t cmd);
// Ends a recording whose stop was delayed by the DVR stop delay.
void dvr_stop_delay_tick(void);
// True while recording and for a few seconds after a stop, while the record
// process is still closing the clip: the video timing must not change then.
bool dvr_is_busy(void);
// Goggle 2: starts a manual analog recording that was held until the decoder locked.
void dvr_analog_wait_tick(void);
// True while a manual recording is armed but held for the analog video standard
// to be detected (the OSD blinks the REC mark meanwhile).
bool dvr_analog_start_waiting(void);
void dvr_update_vi_conf(video_resolution_t fmt);
void dvr_toggle();
void dvr_star();
void dvr_set_race_label(const uint8_t *label, uint16_t len);
void dvr_clear_race_label(void);

#ifdef __cplusplus
}
#endif
