#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>

// Video chip debug: a small menu drawn over the live picture (like the OSD element placement) to
// read and write the registers of the analog decoder (TP2825) and of the video FPGA, and see the
// effect on the picture at once.

// true when the file i2c_debug.txt is in the root of the SD card (it is a way to write into the chips)
bool ui_vchip_enabled(void);

void ui_vchip_init(void);
void ui_vchip_update(void);                // call from the main loop with the LVGL lock held
void ui_vchip_on_enter(void);
void ui_vchip_close(void);                 // hide the menu; the chips keep what was written
int ui_vchip_handle_input(int key);        // DIAL_KEY_CLICK / _UP / _DOWN; returns 1 when the menu is to be closed

#ifdef __cplusplus
}
#endif
