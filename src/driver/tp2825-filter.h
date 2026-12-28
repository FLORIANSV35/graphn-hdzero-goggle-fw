#pragma once
// Goggle 2 analog decoder filters and anti-roll "hold", from 0x1bd/kvhdz-firmware
// (MIT, https://github.com/0x1bd/kvhdz-firmware).

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    TP2825_FILTER_OFF = 0, // the firmware's usual behaviour
    TP2825_FILTER_NORMAL,  // anti-roll only
    TP2825_FILTER_SOFT,
    TP2825_FILTER_SHARP,
    TP2825_FILTER_RANGE,
    TP2825_FILTER_COUNT
} tp2825_filter_t;

void TP2825_Filter_Init(void);                        // right after the chip reset
void TP2825_Set_Filter(uint8_t filter);
void TP2825_Set_Hold(bool hold, bool is_pal);
bool TP2825_Filter_Active(void);
