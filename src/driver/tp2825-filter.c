// Goggle 2 analog decoder filters and anti-roll "hold", adapted from
// 0x1bd/kvhdz-firmware (MIT, https://github.com/0x1bd/kvhdz-firmware).
// Its author notes that the registers follow the Renesas TW99xx decoders.
#include "tp2825-filter.h"

#if defined(HDZGOGGLE2)

#include <pthread.h>

#include <log/log.h>

#include "i2c.h"

#define FILTER_REG_NUM 5

// Not 0x12: that is the Sharpness ANA slider, which stays independent of the filter.
static const uint8_t filter_regs[FILTER_REG_NUM] = {0x17, 0x26, 0x28, 0x2C, 0x33};
static uint8_t filter_base[FILTER_REG_NUM];
static bool filter_ready = false;

typedef struct {
    uint8_t mask;
    uint8_t value;
} filter_field_t;

// Keep the picture from rolling: ride through more missed hsyncs, count the
// lines instead of searching for vsync, let go of the vertical lock late. These
// would also keep a wrong lock, so they are only used while holding a picture.
#define HOLD_HSYNC(count) {0xF0, (count) << 4}
#define HOLD_VSYNC        {0x39, 0x31}
#define KEEP              {0x00, 0x00}

static const filter_field_t filter_fields[TP2825_FILTER_COUNT][FILTER_REG_NUM] = {
    // 17: vertical peaking, 26: missed hsyncs, 28: vertical lock,
    // 2C: horizontal peaking, 33: noise reduction (and free run)
    [TP2825_FILTER_OFF] = {KEEP, KEEP, KEEP, KEEP, KEEP},
    [TP2825_FILTER_NORMAL] = {KEEP, HOLD_HSYNC(8), HOLD_VSYNC, KEEP, KEEP},
    [TP2825_FILTER_SOFT] = {{0x07, 0x00}, HOLD_HSYNC(8), HOLD_VSYNC, {0x0F, 0x03}, {0x30, 0x20}},
    [TP2825_FILTER_SHARP] = {{0x07, 0x03}, HOLD_HSYNC(8), HOLD_VSYNC, {0x0F, 0x0C}, {0x00, 0x00}},
    [TP2825_FILTER_RANGE] = {{0x07, 0x00}, HOLD_HSYNC(12), HOLD_VSYNC, {0x0F, 0x00}, {0x30, 0x30}},
};

static pthread_mutex_t filter_mutex = PTHREAD_MUTEX_INITIALIZER;
static uint8_t filter_current = TP2825_FILTER_OFF;
static uint8_t free_run = 0; // 0x33[7:6], 0=auto, 2=60Hz, 3=50Hz

static void write_reg(int i) {
    if (!filter_ready)
        return;

    const filter_field_t *field = &filter_fields[filter_current][i];
    const bool is_sync = filter_regs[i] == 0x26 || filter_regs[i] == 0x28;
    uint8_t value = filter_base[i];
    if (!is_sync || free_run)
        value = (value & ~field->mask) | field->value;
    if (filter_regs[i] == 0x33 && free_run && filter_current != TP2825_FILTER_OFF)
        value = (value & 0x3F) | (free_run << 6);
    I2C_Write(ADDR_TP2825, filter_regs[i], value);
}

static void write_all(void) {
    for (int i = 0; i < FILTER_REG_NUM; i++)
        write_reg(i);
}

// Remember the reset values, a filter only changes single fields of them
void TP2825_Filter_Init(void) {
    pthread_mutex_lock(&filter_mutex);
    // never write back what could not be read
    filter_ready = I2C_Read(ADDR_TP2825, 0x10) == 0x10 && I2C_Read(ADDR_TP2825, 0x11) == 0x48;
    if (filter_ready) {
        for (int i = 0; i < FILTER_REG_NUM; i++) {
            filter_base[i] = I2C_Read(ADDR_TP2825, filter_regs[i]);
            LOGI("TP2825 reg %02x = %02x", filter_regs[i], filter_base[i]);
        }
    } else {
        LOGE("TP2825 readback failed, filters disabled");
    }
    filter_current = TP2825_FILTER_OFF;
    free_run = 0;
    pthread_mutex_unlock(&filter_mutex);
}

void TP2825_Set_Filter(uint8_t filter) {
    pthread_mutex_lock(&filter_mutex);
    filter = filter < TP2825_FILTER_COUNT ? filter : TP2825_FILTER_OFF;
    // Off from the start of the source: the registers are left alone
    if (filter != filter_current) {
        filter_current = filter;
        if (filter == TP2825_FILTER_OFF)
            free_run = 0;
        write_all();
        LOGI("TP2825 filter: %d", filter_current);
    }
    pthread_mutex_unlock(&filter_mutex);
}

// Hold the picture and keep the field rate of the camera when the signal drops
void TP2825_Set_Hold(bool hold, bool is_pal) {
    pthread_mutex_lock(&filter_mutex);
    free_run = hold ? (is_pal ? 3 : 2) : 0;
    if (filter_current != TP2825_FILTER_OFF) {
        write_all();
        LOGI("TP2825 hold: %d, is_pal=%d", hold, is_pal);
    }
    pthread_mutex_unlock(&filter_mutex);
}

bool TP2825_Filter_Active(void) {
    return filter_current != TP2825_FILTER_OFF;
}

#endif
