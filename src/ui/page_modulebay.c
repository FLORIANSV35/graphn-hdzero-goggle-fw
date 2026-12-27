#include "page_modulebay.h"

#if defined(HDZGOGGLE)

#include <stdio.h>

#include <log/log.h>
#include <minIni.h>

#include "../conf/ui.h"

#include "core/common.hh"
#include "core/settings.h"
#include "driver/hardware.h"
#include "lang/language.h"
#include "module/module.h"
#include "page_common.h"
#include "ui/ui_style.h"

enum {
    ROW_TYPE = 0,
    ROW_MODE,
    ROW_BACK,

    ROW_COUNT
};

static btn_group_t btn_group_type;
static btn_group_t btn_group_mode;

static lv_coord_t col_dsc[] = {UI_POWER_COLS};
static lv_coord_t row_dsc[] = {UI_POWER_ROWS};

static bool changed_type = false;
static bool changed_mode = false;

static const char *rapidfire_modes[4] = {"legacy", "rapidFIRE 1", "rapidFIRE 2", ""};
static const char *steadyview_modes[4] = {"Diversity", "Mix 1", "Mix 2", "Mix 3"};

// How many mode choices the selected module has (0 = none).
static int mode_count(int type) {
    switch (type) {
    case MODULE_RAPIDFIRE:
        return 3;
    case MODULE_STEADYVIEW:
        // The mode is read by the module when it powers up, which an old (batch 1) goggle cannot do
        return getHwRevision() >= HW_REV_2 ? 4 : 0;
    default:
        return 0;
    }
}

static void update_mode_row(void) {
    const int type = btn_group_get_sel(&btn_group_type);
    const int count = mode_count(type);
    const char **names = type == MODULE_RAPIDFIRE ? rapidfire_modes : steadyview_modes;

    for (int i = 0; i < 4; i++) {
        lv_label_set_text(btn_group_mode.btn_a[i].label, count > 0 ? names[i] : "");
        if (i < count) {
            lv_obj_clear_flag(btn_group_mode.btn_a[i].container, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(btn_group_mode.btn_a[i].container, LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (count > 0) {
        lv_obj_clear_flag(btn_group_mode.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(pp_modulebay.p_arr.panel[ROW_MODE], FLAG_SELECTABLE);
        int mode = g_setting.module.setting < count ? g_setting.module.setting : 0;
        btn_group_set_sel(&btn_group_mode, mode);
    } else {
        lv_obj_add_flag(btn_group_mode.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(pp_modulebay.p_arr.panel[ROW_MODE], FLAG_SELECTABLE);
    }
}

static lv_obj_t *page_modulebay_create(lv_obj_t *parent, panel_arr_t *arr) {
    char buf[128];

    lv_obj_t *page = lv_menu_page_create(parent, NULL);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(page, UI_PAGE_VIEW_SIZE);
    lv_obj_add_style(page, &style_subpage, LV_PART_MAIN);

    lv_obj_t *section = lv_menu_section_create(page);
    lv_obj_add_style(section, &style_submenu, LV_PART_MAIN);
    lv_obj_set_size(section, UI_PAGE_VIEW_SIZE);

    snprintf(buf, sizeof(buf), "%s:", _lang("Module Bay"));
    create_text(NULL, section, false, buf, LV_MENU_ITEM_BUILDER_VARIANT_2);

    lv_obj_t *cont = lv_obj_create(section);
    lv_obj_set_size(cont, UI_PAGE_VIEW_SIZE);
    lv_obj_set_pos(cont, 0, 0);
    lv_obj_set_layout(cont, LV_LAYOUT_GRID);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_style(cont, &style_context, LV_PART_MAIN);

    lv_obj_set_style_grid_column_dsc_array(cont, col_dsc, 0);
    lv_obj_set_style_grid_row_dsc_array(cont, row_dsc, 0);

    create_select_item(arr, cont);

    create_btn_group_item(&btn_group_type, cont, 4, _lang("Receiver"), _lang("None"), _lang("Switch"), "rapidFIRE", "Steadyview", ROW_TYPE);
    create_btn_group_item(&btn_group_mode, cont, 4, _lang("Mode"), "", "", "", "", ROW_MODE);

    snprintf(buf, sizeof(buf), "< %s", _lang("Back"));
    create_label_item(cont, buf, 1, ROW_BACK, 1);

    btn_group_set_sel(&btn_group_type, g_setting.module.type);
    update_mode_row();

    changed_type = false;
    changed_mode = false;
    return page;
}

static void page_modulebay_on_click(uint8_t key, int sel) {
    (void)key;
    switch (sel) {
    case ROW_TYPE:
        btn_group_toggle_sel(&btn_group_type);
        g_setting.module.type = btn_group_get_sel(&btn_group_type);
        g_setting.module.setting = 0; // the modes of one module mean nothing for another
        ini_putl("module", "type", g_setting.module.type, SETTING_INI);
        ini_putl("module", "setting", g_setting.module.setting, SETTING_INI);
        changed_type = true;
        update_mode_row();
        break;

    case ROW_MODE:
        btn_group_toggle_sel(&btn_group_mode);
        g_setting.module.setting = btn_group_get_sel(&btn_group_mode);
        ini_putl("module", "setting", g_setting.module.setting, SETTING_INI);
        changed_mode = true;
        break;

    default:
        break;
    }
}

// The module is only driven when the page is left: a rapidFIRE takes a fraction of a second to
// answer and a Steadyview is power-cycled to change its mode.
static void page_modulebay_exit(void) {
    if (changed_type) {
        LOGI("module bay: type %d", g_setting.module.type);
        module_init();
        module_set_mode(); // only if the module is powered now, else when the analog source starts
    } else if (changed_mode) {
        LOGI("module bay: mode %d", g_setting.module.setting);
        module_set_mode();
    }
    changed_type = false;
    changed_mode = false;
}

page_pack_t pp_modulebay = {
    .p_arr = {
        .cur = 0,
        .max = ROW_COUNT,
    },
    .name = "Module Bay",
    .create = page_modulebay_create,
    .enter = NULL,
    .exit = page_modulebay_exit,
    .on_created = NULL,
    .on_update = NULL,
    .on_roller = NULL,
    .on_click = page_modulebay_on_click,
    .on_right_button = NULL,
};

#endif
