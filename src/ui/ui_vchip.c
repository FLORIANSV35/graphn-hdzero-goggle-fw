#include "ui/ui_vchip.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <log/log.h>
#include <lvgl/lvgl.h>

#include "../conf/ui.h"
#include "core/common.hh"
#include "driver/hardware.h"
#include "driver/i2c.h"
#include "lang/language.h"
#include "ui/page_common.h"
#include "ui/ui_theme.h"

#define VCHIP_FLAG_FILE "/mnt/extsd/i2c_debug.txt"

#define CANVAS_WIDTH 445
#define ROW_H        40

enum {
    ROW_CHIP = 0,
    ROW_REG,
    ROW_VAL,
    ROW_BIT,
    ROW_FLIP,
    ROW_REAPPLY,
    ROW_RESTORE,
    ROW_CLOSE,

    ROW_COUNT
};

enum { CHIP_TP2825 = 0, CHIP_FPGA, CHIP_COUNT };

typedef enum { STATE_SCROLL = 0, STATE_FOCUSED } vchip_state_t;

static lv_coord_t col_dsc[] = {10, 95, 120, 120, 60, 30, LV_GRID_TEMPLATE_LAST};
static lv_coord_t row_dsc[] = {ROW_H, ROW_H, ROW_H, ROW_H, ROW_H, ROW_H, ROW_H, ROW_H, LV_GRID_TEMPLATE_LAST};

static panel_arr_t selection_panel = {.cur = 0, .max = ROW_COUNT};
static lv_obj_t *root;
static btn_group_t btn_chip;
static lv_obj_t *lbl_reg, *lbl_val, *lbl_bit, *lbl_flip, *lbl_reapply, *lbl_restore, *lbl_close;

static bool shown = false;
static int ui_state = STATE_SCROLL;
static int cur_row = ROW_CHIP;

static int chip = CHIP_TP2825;
static int reg = 0x12;
static int val = 0;      // the value of the register as known here (read, or last written)
static int readback = 0; // what the chip answered after the last write or read
static int bit = 0;

// what this menu changed, per chip and register
static uint8_t orig[CHIP_COUNT][256];
static uint8_t mine[CHIP_COUNT][256];
static uint8_t touched[CHIP_COUNT][256]; // 1 = changed from here, orig[] holds the value before
static int touched_count;

static bool restore_pending = false;
static uint32_t last_tick;

bool ui_vchip_enabled(void) {
    return access(VCHIP_FLAG_FILE, F_OK) == 0;
}

static void chip_write(int c, int r, int v) {
    I2C_Write(c == CHIP_TP2825 ? ADDR_TP2825 : ADDR_FPGA, (uint8_t)r, (uint8_t)v);
}

static int chip_read(int c, int r) {
    return I2C_Read(c == CHIP_TP2825 ? ADDR_TP2825 : ADDR_FPGA, (uint8_t)r);
}

// bigger steps when the dial is turned fast, for the value and the register
static int step(void) {
    uint32_t dt = lv_tick_elaps(last_tick);
    last_tick = lv_tick_get();
    if (dt <= 30)
        return 8;
    if (dt <= 80)
        return 3;
    return 1;
}

static void set_label(lv_obj_t *l, bool focus, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void set_label(lv_obj_t *l, bool focus, const char *fmt, ...) {
    char text[96], buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (focus)
        snprintf(buf, sizeof(buf), "#FFFF00 %s#", text);
    else
        snprintf(buf, sizeof(buf), "%s", text);
    lv_label_set_text(l, buf);
}

static void refresh(void) {
    bool f = (ui_state == STATE_FOCUSED);
    set_label(lbl_reg, f && cur_row == ROW_REG, "%s  0x%02X", _lang("Register"), reg);
    set_label(lbl_val, f && cur_row == ROW_VAL, "%s  0x%02X (%d)   %s 0x%02X", _lang("Value"), val, val, _lang("read"), readback);
    set_label(lbl_bit, f && cur_row == ROW_BIT, "%s  %d  = %d", _lang("Bit"), bit, (val >> bit) & 1);
    set_label(lbl_flip, false, "%s %d", _lang("Flip bit"), bit);
    set_label(lbl_reapply, false, "%s (%d)", _lang("Apply my changes again"), touched_count);
    if (restore_pending)
        set_label(lbl_restore, false, "#FFFF00 %s/%s#", _lang("click to confirm"), _lang("scroll to cancel"));
    else
        set_label(lbl_restore, false, "%s", _lang("Put the original values back"));
    set_label(lbl_close, false, "%s", _lang("Close"));
}

// the register being looked at changed: ask the chip
static void reload(void) {
    val = chip_read(chip, reg);
    readback = val;
    refresh();
}

static void write_current(void) {
    if (!touched[chip][reg]) {
        orig[chip][reg] = (uint8_t)chip_read(chip, reg);
        touched[chip][reg] = 1;
        touched_count++;
    }
    chip_write(chip, reg, val);
    mine[chip][reg] = (uint8_t)val;
    readback = chip_read(chip, reg);
    LOGI("vchip: %s 0x%02X <- 0x%02X (read 0x%02X)", chip == CHIP_TP2825 ? "TP2825" : "FPGA", reg, val, readback);
    refresh();
}

static void reapply(void) {
    for (int c = 0; c < CHIP_COUNT; c++)
        for (int r = 0; r < 256; r++)
            if (touched[c][r])
                chip_write(c, r, mine[c][r]);
    reload();
}

static void restore_originals(void) {
    for (int c = 0; c < CHIP_COUNT; c++)
        for (int r = 0; r < 256; r++)
            if (touched[c][r]) {
                chip_write(c, r, orig[c][r]);
                touched[c][r] = 0;
            }
    touched_count = 0;
    reload();
}

static void cancel_confirm(void) {
    if (restore_pending) {
        restore_pending = false;
        refresh();
    }
}

static void select_row(int row) {
    set_select_item(&selection_panel, row);
}

static int clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// d = +1 / -1 for one notch of the dial
static void roll(int d) {
    cancel_confirm();

    if (ui_state == STATE_SCROLL) {
        cur_row = (cur_row + d + ROW_COUNT) % ROW_COUNT;
        select_row(cur_row);
        return;
    }

    // same sense as the OSD element placement: up moves down the rows, and lowers a value
    d = -d;
    switch (cur_row) {
    case ROW_REG:
        reg = clampi(reg + d * step(), 0, 255);
        reload();
        break;
    case ROW_VAL:
        val = clampi(val + d * step(), 0, 255);
        write_current();
        break;
    case ROW_BIT:
        bit = clampi(bit + d, 0, 7);
        refresh();
        break;
    default:
        break;
    }
}

static int click(void) {
    switch (cur_row) {
    case ROW_CHIP:
        btn_group_toggle_sel(&btn_chip);
        chip = btn_group_get_sel(&btn_chip);
        reload();
        break;

    case ROW_REG:
    case ROW_VAL:
    case ROW_BIT:
        ui_state = (ui_state == STATE_FOCUSED) ? STATE_SCROLL : STATE_FOCUSED;
        refresh();
        break;

    case ROW_FLIP:
        val ^= (1 << bit);
        write_current();
        break;

    case ROW_REAPPLY:
        reapply();
        break;

    case ROW_RESTORE:
        if (restore_pending) {
            restore_pending = false;
            restore_originals();
        } else {
            restore_pending = true;
            refresh();
        }
        break;

    case ROW_CLOSE:
        return 1;

    default:
        break;
    }
    return 0;
}

void ui_vchip_init(void) {
    root = lv_obj_create(lv_scr_act());
    lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_size(root, CANVAS_WIDTH, ROW_H * ROW_COUNT + 30);
    lv_obj_align(root, LV_ALIGN_BOTTOM_MID, 0, -50);
    lv_obj_set_layout(root, LV_LAYOUT_GRID);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_style(root, &style_context, LV_PART_MAIN);
    lv_obj_set_style_grid_column_dsc_array(root, col_dsc, 0);
    lv_obj_set_style_grid_row_dsc_array(root, row_dsc, 0);
    create_select_item(&selection_panel, root);

    create_btn_group_item_compact(&btn_chip, root, 2, _lang("Chip"), "TP2825", "FPGA", "", "", ROW_CHIP, ROW_H, 80, UI_OSD_TEXT_FONT);

#define LABEL(var, row) var = create_label_item_compact(root, "", 1, row, 5, ROW_H, LV_TEXT_ALIGN_LEFT, LV_GRID_ALIGN_START, UI_OSD_TEXT_FONT)
    LABEL(lbl_reg, ROW_REG);
    LABEL(lbl_val, ROW_VAL);
    LABEL(lbl_bit, ROW_BIT);
    LABEL(lbl_flip, ROW_FLIP);
    LABEL(lbl_reapply, ROW_REAPPLY);
    LABEL(lbl_restore, ROW_RESTORE);
    LABEL(lbl_close, ROW_CLOSE);
#undef LABEL

    lv_obj_set_style_bg_opa(root, LV_OPA_70, 0);
    last_tick = lv_tick_get();
    select_row(ROW_CHIP);
    refresh();
}

void ui_vchip_on_enter(void) {
    ui_state = STATE_SCROLL;
    cur_row = ROW_CHIP;
    restore_pending = false;
    chip = CHIP_TP2825;
    btn_group_set_sel(&btn_chip, chip);
    select_row(cur_row);
    reload();
    shown = true;
}

void ui_vchip_close(void) {
    shown = false;
    ui_state = STATE_SCROLL;
}

void ui_vchip_update(void) {
    if (!root)
        return;
    if (shown)
        lv_obj_clear_flag(root, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(root, LV_OBJ_FLAG_HIDDEN);
}

int ui_vchip_handle_input(int key) {
    switch (key) {
    case DIAL_KEY_CLICK:
        if (click()) {
            ui_vchip_close();
            return 1;
        }
        return 0;
    case DIAL_KEY_UP:
        roll(+1);
        return 0;
    case DIAL_KEY_DOWN:
        roll(-1);
        return 0;
    default:
        return 0;
    }
}
