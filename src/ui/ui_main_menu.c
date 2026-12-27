#include "ui/ui_main_menu.h"

#include <stdio.h>
#include <stdlib.h>

#include <log/log.h>

#include "../conf/ui.h"

#include "common.hh"
#include "core/app_state.h"
#include "driver/hardware.h"
#include "driver/mcp3021.h"
#include "driver/screen.h"
#include "lang/language.h"
#include "ui/page_analog_rssi.h"
#include "ui/page_audio.h"
#include "ui/page_autoscan.h"
#include "ui/page_clock.h"
#include "ui/page_common.h"
#include "ui/page_elrs.h"
#include "ui/page_fans.h"
#include "ui/page_headtracker.h"
#include "ui/page_imagesettings.h"
#include "ui/page_input.h"
#include "ui/page_modulebay.h"
#include "ui/page_osd.h"
#include "ui/page_playback.h"
#include "ui/page_power.h"
#include "ui/page_record.h"
#include "ui/page_scannow.h"
#include "ui/page_sleep.h"
#include "ui/page_source.h"
#include "ui/page_storage.h"
#include "ui/page_tools.h"
#include "ui/page_version.h"
#include "ui/page_wifi.h"
#include "ui/ui_image_setting.h"
#include "ui/ui_keyboard.h"
#include "ui/ui_porting.h"
#include "ui/ui_style.h"

LV_IMG_DECLARE(img_arrow);

progress_bar_t progress_bar;

static lv_obj_t *menu;
static lv_obj_t *root_page;

/**
 * To contain all menu pages.
 */

#define PAGE_PACK_MAX_NUM 24

static page_pack_t *page_packs[PAGE_PACK_MAX_NUM];
static size_t page_packs_count = 0;
static page_pack_t *post_bootup_actions[PAGE_PACK_MAX_NUM];
static size_t post_bootup_actions_count = 0;
static bool bootup_actions_fired = false;

static page_pack_t *find_pp(lv_obj_t *page) {
    for (uint32_t i = 0; i < page_packs_count; i++) {
        if (page_packs[i]->page == page) {
            return page_packs[i];
        }
    }
    return NULL;
}

#ifndef HDZBOXPRO
// Pill look: the active entry is a solid accent pill with dark text; every
// other entry goes back to the normal text colour.
static void pill_refresh_labels(void) {
    page_pack_t *cur = find_pp(lv_menu_get_cur_main_page(menu));
    for (uint32_t i = 0; i < page_packs_count; i++) {
        page_pack_t *pp = page_packs[i];
        lv_obj_set_style_text_color(pp->label,
                                    lv_color_hex(pp == cur ? ui_theme_ink(g_ui_theme->tab) : g_ui_theme->text), 0);
    }
}
#endif

static void select_menu_tab(page_pack_t *pp) {
    lv_obj_clear_flag(pp->icon, LV_OBJ_FLAG_HIDDEN);
#ifndef HDZBOXPRO
    lv_obj_set_style_bg_color(((lv_menu_t *)menu)->selected_tab, lv_color_hex(UI_COLOR_TAB), LV_STATE_CHECKED);
#endif
#ifdef HDZBOXPRO
    lv_obj_set_style_bg_opa(((lv_menu_t *)menu)->selected_tab, LV_OPA_20, LV_STATE_CHECKED);
#else
    lv_obj_set_style_bg_opa(((lv_menu_t *)menu)->selected_tab, LV_OPA_50, LV_STATE_CHECKED);
#endif
#ifndef HDZBOXPRO
    if (ui_theme_pills()) {
        lv_obj_set_style_bg_opa(((lv_menu_t *)menu)->selected_tab, LV_OPA_COVER, LV_STATE_CHECKED);
        pill_refresh_labels();
    }
#endif
}

static void deselect_menu_tab(page_pack_t *pp) {
    // LV_OPA_20 is the default for pressed menu
    // see lv_theme_default.c styles->menu_pressed
#ifndef HDZBOXPRO
    lv_obj_set_style_bg_color(((lv_menu_t *)menu)->selected_tab, lv_color_hex(UI_COLOR_TAB), LV_STATE_CHECKED);
#endif
    lv_obj_set_style_bg_opa(((lv_menu_t *)menu)->selected_tab, LV_OPA_20, LV_STATE_CHECKED);
#ifndef HDZBOXPRO
    if (ui_theme_pills()) {
        lv_obj_set_style_bg_opa(((lv_menu_t *)menu)->selected_tab, LV_OPA_COVER, LV_STATE_CHECKED);
        pill_refresh_labels();
    }
#endif
    lv_obj_add_flag(pp->icon, LV_OBJ_FLAG_HIDDEN);
}

void submenu_enter(void) {
    page_pack_t *pp = find_pp(lv_menu_get_cur_main_page(menu));
    if (!pp) {
        return;
    }

    select_menu_tab(pp);

    if (pp->p_arr.max) {
        // if we have selectable entries, select the first selectable one
        for (pp->p_arr.cur = 0; !lv_obj_has_flag(pp->p_arr.panel[pp->p_arr.cur], FLAG_SELECTABLE); ++pp->p_arr.cur)
            ;
        set_select_item(&pp->p_arr, pp->p_arr.cur);
    }

    if (pp->enter) {
        // if your page as a enter event handler, call it
        pp->enter();
    }
}

void submenu_right_button(bool is_short) {
    page_pack_t *pp = find_pp(lv_menu_get_cur_main_page(menu));
    if (!pp) {
        return;
    }

    if (pp->on_right_button) {
        // if your page has a right_button event handler, call it
        pp->on_right_button(is_short);
    }
}

void submenu_roller(uint8_t key) {
    page_pack_t *pp = find_pp(lv_menu_get_cur_main_page(menu));
    if (!pp) {
        return;
    }

    if (pp->p_arr.max) {
        // if we have selectable entries, move selection
        if (key == DIAL_KEY_UP) {
            do {
                if (pp->p_arr.cur < pp->p_arr.max - 1)
                    pp->p_arr.cur++;
                else
                    pp->p_arr.cur = 0;
            } while (!lv_obj_has_flag(pp->p_arr.panel[pp->p_arr.cur], FLAG_SELECTABLE));
        } else if (key == DIAL_KEY_DOWN) {
            do {
                if (pp->p_arr.cur > 0)
                    pp->p_arr.cur--;
                else
                    pp->p_arr.cur = pp->p_arr.max - 1;
            } while (!lv_obj_has_flag(pp->p_arr.panel[pp->p_arr.cur], FLAG_SELECTABLE));
        }
        LOGI("submenu_roller %d, %d", pp->p_arr.cur, pp->p_arr.max - 1);
        set_select_item(&pp->p_arr, pp->p_arr.cur);
    }

    // Allow roller to have latest item selected
    if (pp->on_roller) {
        // if your page as a roller event handler, call it
        pp->on_roller(key);
    }
}

// the submenu pages called on_roller event handler has to update
// the selection by setting pp->p_arr.cur if a selection change is needed
void submenu_roller_no_selection_change(uint8_t key) {
    page_pack_t *pp = find_pp(lv_menu_get_cur_main_page(menu));
    if (!pp) {
        return;
    }

    if (pp->on_roller) {
        // if your page as a roller event handler, call it
        pp->on_roller(key);
    }

    set_select_item(&pp->p_arr, pp->p_arr.cur);
}

bool submenu_back() {
    page_pack_t *pp = find_pp(lv_menu_get_cur_main_page(menu));
    if (pp && pp->on_back && pp->on_back()) {
        // Page absorbed the back gesture; stay on the page.
        return true;
    }
    submenu_exit();
    return false;
}

void submenu_exit() {
    LOGI("submenu_exit");
    app_state_push(APP_STATE_MAINMENU);

    page_pack_t *pp = find_pp(lv_menu_get_cur_main_page(menu));
    if (!pp) {
        return;
    }

    deselect_menu_tab(pp);

    if (pp->exit) {
        // if your page as a exit event handler, call it
        pp->exit();
    }

    if (pp->p_arr.max) {
        // if we have selectable icons, reset the selector
        pp->p_arr.cur = 0;
        set_select_item(&pp->p_arr, -1);
    }
}

void submenu_click(void) {
    page_pack_t *pp = find_pp(lv_menu_get_cur_main_page(menu));
    if (!pp) {
        return;
    }

    if (pp->on_click) {
        // if your page as a click event handler, call it
        pp->on_click(DIAL_KEY_CLICK, pp->p_arr.cur);
    }

    if (pp->p_arr.max && g_app_state != APP_STATE_WIFI) {
        // if we have selectable icons, check if we hit the back button
        if (pp->p_arr.cur == pp->p_arr.max - 1) {
            submenu_exit();
        }
    }
}

void menu_nav(uint8_t key) {
    static int8_t selected = 0;
    LOGI("menu_nav: key = %d,sel = %d", key, selected);
    if (key == DIAL_KEY_DOWN) {
        selected--;
        if (selected < 0)
            selected += page_packs_count;
    } else if (key == DIAL_KEY_UP) {
        selected++;
        if (selected >= page_packs_count)
            selected -= page_packs_count;
    }
    lv_obj_t *entry = lv_obj_get_child(lv_obj_get_child(lv_menu_get_cur_sidebar_page(menu), 0), selected);
    lv_event_send(entry, LV_EVENT_CLICKED, NULL);
#ifndef HDZBOXPRO
    if (ui_theme_pills())
        pill_refresh_labels();
#endif
    // The sidebar holds more entries than fit the BoxPro screen; keep the
    // selected entry visible (the sidebar is scrollable but nothing else
    // scrolls it).
    lv_obj_scroll_to_view(entry, LV_ANIM_ON);
}

static void menu_reinit(void) {
    LOGI("menu_reinit");

    page_pack_t *pp = find_pp(lv_menu_get_cur_main_page(menu));
    if (!pp) {
        return;
    }

    if (pp == &pp_scannow) {
        scan_reinit();
    }

    deselect_menu_tab(pp);

    if (pp->p_arr.max) {
        // if we have selectable icons, reset the selector
        pp->p_arr.cur = 0;
        set_select_item(&pp->p_arr, -1);
    }
}

bool main_menu_is_shown(void) {
    return !lv_obj_has_flag(menu, LV_OBJ_FLAG_HIDDEN);
}

void main_menu_show(bool is_show) {
    if (is_show) {
        menu_reinit();
        lv_obj_clear_flag(menu, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(menu, LV_OBJ_FLAG_HIDDEN);
    }
}

void main_menu_open_page(page_pack_t *pp) {
    if (!pp || !pp->page)
        return;
    // Every other caller that pushes APP_STATE_MAINMENU pairs it with this
    // (thread_autoscan, the back-navigation in input_device.c): the state
    // alone doesn't reveal the menu widget, whatever hid it last (entering
    // video) does that with its own, separate call. Do this FIRST, while
    // main_page is still whatever it was before (or nothing, at boot): it
    // runs menu_reinit(), which deselects the CURRENT tab's pill -- calling
    // it after the click below would immediately undo the selection that
    // click sets up, since both act on the same lv_menu selected_tab field.
    main_menu_show(true);

    // Same synthetic click menu_nav() sends when the roller highlights a
    // sidebar row: this is what actually repoints lv_menu's internal
    // selected_tab (and calls lv_menu_set_page()) to pp's own row.
    // lv_menu_set_page() alone only re-applies CHECKED styling to whichever
    // tab selected_tab ALREADY is -- it never repoints that field, so the
    // previously-selected tab (e.g. Scan Now, selected by default at boot)
    // stayed lit as a solid pill while pp's own tab never got the pill
    // styling at all (leaving both mislabeled: Scan Now's text invisible
    // against its own now-permanent highlight, Source's unlit and unreadable).
    lv_obj_t *entry = lv_obj_get_parent(pp->label);
    lv_event_send(entry, LV_EVENT_CLICKED, NULL);

    // Tab highlight and .enter() so pp's content is populated and visible --
    // but deliberately NOT submenu_enter()/APP_STATE_SUBMENU: this is a
    // preview (land on the sidebar, looking at pp's page), not navigation
    // into it. Entering would also highlight its first selectable card,
    // which is the "inside" look this is meant to avoid. Whichever key
    // actually enters the page (Enter/click) still works as normal from
    // APP_STATE_MAINMENU.
    select_menu_tab(pp);
    if (pp->enter) {
        pp->enter();
    }

    // Called from start_running(), this runs before the main loop starts
    // ticking lv_timer_handler() on its own (see thread_boot_progress's own
    // comment on the same restriction) -- without an explicit pump here the
    // widget tree above is correct but never actually reaches the screen,
    // and whatever was on screen before (the freshly-opened video) stays put
    // until the first regular frame, by which point something else may have
    // already drawn over it.
    lv_timer_handler();
}

static void main_menu_create_entry(lv_obj_t *menu, lv_obj_t *section, page_pack_t *pp) {
    LOGD("creating main menu entry %s", pp->name);

    pp->page = pp->create(menu, &pp->p_arr);
#ifndef HDZBOXPRO
    // Draw the row cards right away (no focused row yet).
    if (pp->p_arr.max && pp->p_arr.panel[0])
        set_select_item(&pp->p_arr, -1);
#endif

    lv_obj_t *cont = lv_menu_cont_create(section);
#ifndef HDZBOXPRO
    lv_obj_set_style_bg_color(cont, lv_color_hex(UI_COLOR_TAB), LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(cont, lv_color_hex(UI_COLOR_TAB), LV_STATE_CHECKED | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(cont, lv_color_hex(UI_COLOR_TAB), LV_STATE_CHECKED | LV_STATE_FOCUSED);
    if (ui_theme_pills()) {
        // Pill entry: a border the colour of the sidebar insets the fill.
        lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, LV_STATE_CHECKED | LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(cont, LV_OPA_COVER, LV_STATE_CHECKED | LV_STATE_FOCUSED);
        lv_obj_set_style_radius(cont, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(cont, 4, 0);
        lv_obj_set_style_border_color(cont, lv_color_hex(UI_COLOR_BG_ROOT), 0);
    }
#endif

    pp->label = lv_label_create(cont);
    lv_label_set_text(pp->label, _lang(pp->name));
    lv_obj_set_style_text_font(pp->label, UI_MENU_ENTRY_FONT, 0);
    lv_obj_set_style_text_color(pp->label, lv_color_hex(TEXT_COLOR_DEFAULT), 0);
    lv_label_set_long_mode(pp->label, LV_LABEL_LONG_SCROLL_CIRCULAR);

    pp->icon = lv_img_create(cont);
    lv_img_set_src(pp->icon, &img_arrow);
    lv_obj_add_flag(pp->icon, LV_OBJ_FLAG_HIDDEN);
#ifndef HDZBOXPRO
    // The filled pill already marks the active entry; no red arrow.
    if (ui_theme_pills())
        lv_obj_set_style_img_opa(pp->icon, LV_OPA_TRANSP, 0);
#endif

    lv_obj_set_style_text_font(cont, UI_MENU_ENTRY_FONT, 0);
    lv_menu_set_load_page_event(menu, cont, pp->page);

    if (pp->on_created) {
        pp->on_created();
    }
    LOGD("Done");
}

static int post_bootup_actions_cmp(const void *lhs, const void *rhs) {
    page_pack_t *lpp = *(page_pack_t **)lhs;
    page_pack_t *rpp = *(page_pack_t **)rhs;
    const int32_t lpri = lpp->post_bootup_run_priority;
    const int32_t rpri = rpp->post_bootup_run_priority;

    if (lpri < rpri) {
        return -1;
    } else if (lpri > rpri) {
        return 1;
    }

    return 0;
}

void main_menu_init(void) {
    // Initialize All Pages, in sidebar order. ELRS and WiFi only exist with
    // the full feature set; Analog RSSI only on the Goggle 2 and Box Pro.
    page_packs[page_packs_count++] = &pp_source;
    page_packs[page_packs_count++] = &pp_tools;
    page_packs[page_packs_count++] = &pp_scannow;
    page_packs[page_packs_count++] = &pp_playback;
    page_packs[page_packs_count++] = &pp_autoscan; // "Startup"
    page_packs[page_packs_count++] = &pp_storage;
    if (g_setting.has_all_features) {
        page_packs[page_packs_count++] = &pp_elrs;
    }
    page_packs[page_packs_count++] = &pp_record;
    page_packs[page_packs_count++] = &pp_audio;
    page_packs[page_packs_count++] = &pp_power;
    page_packs[page_packs_count++] = &pp_fans;
    page_packs[page_packs_count++] = &pp_osd;
    page_packs[page_packs_count++] = &pp_imagesettings;
    page_packs[page_packs_count++] = &pp_input;
    if (g_setting.has_all_features) {
        page_packs[page_packs_count++] = &pp_wifi;
    }
    page_packs[page_packs_count++] = &pp_headtracker;
    page_packs[page_packs_count++] = &pp_clock;
    page_packs[page_packs_count++] = &pp_version; // "Firmware"
#if defined(HDZBOXPRO) || defined(HDZGOGGLE2)
    page_packs[page_packs_count++] = &pp_analog_rssi;
#elif defined(HDZGOGGLE)
    page_packs[page_packs_count++] = &pp_modulebay;
#endif
    page_packs[page_packs_count++] = &pp_sleep;

    menu = lv_menu_create(lv_scr_act());
    lv_obj_clear_flag(menu, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_set_style_bg_color(menu, lv_color_hex(UI_COLOR_BG_PANEL), 0);
#ifndef HDZBOXPRO
    // Pill look has no vertical frame lines.
    lv_obj_set_style_border_width(menu, ui_theme_pills() ? 0 : 2, 0);
#else
    lv_obj_set_style_border_width(menu, 2, 0);
#endif
    lv_obj_set_style_border_color(menu, lv_color_hex(UI_COLOR_ACCENT), 0);
    lv_obj_set_style_border_side(menu, LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_size(menu, UI_MENU_SIZE);
    lv_obj_set_pos(menu, UI_MENU_POSITION);

    root_page = lv_menu_page_create(menu, "aaa");

    lv_obj_t *section = lv_menu_section_create(root_page);

    for (uint32_t i = 0; i < page_packs_count; i++) {
        main_menu_create_entry(menu, section, page_packs[i]);
        if (page_packs[i]->post_bootup_run_priority > 0 && page_packs[i]->post_bootup_run_function != NULL) {
            post_bootup_actions[post_bootup_actions_count++] = page_packs[i];
        }
    }

    // Resort based on priority
    qsort(post_bootup_actions, post_bootup_actions_count, sizeof(post_bootup_actions[0]), post_bootup_actions_cmp);

    lv_obj_add_style(section, &style_rootmenu, LV_PART_MAIN);
    lv_obj_set_size(section, UI_MENU_ROOT_SIZE);
    lv_obj_set_pos(section, 0, 0);

    lv_obj_set_size(root_page, UI_MENU_ROOT_SIZE);
    lv_obj_set_pos(root_page, 0, 0);
    lv_obj_set_style_border_width(root_page, 0, 0);
    lv_obj_set_style_radius(root_page, 0, 0);

    lv_menu_set_sidebar_page(menu, root_page);
#ifndef HDZBOXPRO
    if (ui_theme_pills()) {
        // LVGL's stock theme puts its own 1px divider on the sidebar
        // container (10% opacity, fixed to the stock light/dark theme's text
        // color) between the sidebar and the page, regardless of our own
        // colors -- it doesn't come from anything in conf/ui.h or ui_theme.c,
        // so no theme change here ever touches it. ->sidebar only exists
        // once the sidebar page is set (NULL before that -- do this after,
        // not next to the rest of the menu's own styling above).
        lv_obj_set_style_border_width(((lv_menu_t *)menu)->sidebar, 0, 0);
    }
#endif
    // Pre-select whichever page start_running() will actually land on, not
    // always Scan Now: the panel can power on and show this initial frame
    // before start_running() gets a chance to switch pages, so defaulting to
    // Scan Now here always showed it for a beat first on Startup="Menu" --
    // clicking straight to Source instead skips that intermediate frame.
    lv_obj_t *default_entry = (g_setting.autoscan.status == SETTING_AUTOSCAN_STATUS_OFF)
                                  ? lv_obj_get_parent(pp_source.label)
                                  : lv_obj_get_child(lv_obj_get_child(lv_menu_get_cur_sidebar_page(menu), 0), 0);
    lv_event_send(default_entry, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(lv_menu_get_sidebar_header(menu), LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(lv_menu_get_cur_sidebar_page(menu), LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(section, LV_OBJ_FLAG_SCROLLABLE);
    // Let the scroll run a little past the last entry so its descenders
    // (the "p" in "Sleep Now") aren't clipped at the bottom edge.
    lv_obj_set_style_pad_bottom(section, 16, 0);

    progress_bar.bar = lv_bar_create(lv_scr_act());
    lv_obj_set_size(progress_bar.bar, UI_MENU_PROG_BAR_SIZE);
    lv_obj_align(progress_bar.bar, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(progress_bar.bar, LV_OBJ_FLAG_HIDDEN);
    progress_bar.start = 0;
    progress_bar.val = 0;

    // Create Keyboard Object
    keyboard_init();
}

static void bootup_action_completed() {
    bootup_actions_fired = false;
}

static void handle_bootup_action() {
    static page_pack_t **next_bootup_action = &post_bootup_actions[0];
    if (next_bootup_action - &post_bootup_actions[0] >= post_bootup_actions_count) {
        return;
    }

    (*next_bootup_action++)->post_bootup_run_function(bootup_action_completed);
}

void main_menu_update() {
    static uint32_t delta_ms = 0;
    uint32_t now_ms = time_ms();
    delta_ms = now_ms - delta_ms;

    for (uint32_t i = 0; i < page_packs_count; i++) {
        if (page_packs[i]->on_update) {
            page_packs[i]->on_update(delta_ms);
        }
    }

    if (!bootup_actions_fired) {
        bootup_actions_fired = true;
        handle_bootup_action();
    }
    delta_ms = now_ms;
}

void progress_bar_update() {
    static uint8_t state = 0; // 0=idle, 1= in process
    static int frac = 0;      // tenths-of-a-percent carry for the fill rate

    switch (state) {
    case 0:
        if (progress_bar.start) { // to start the progress bar
            state = 1;
            lv_obj_add_flag(menu, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(progress_bar.bar, LV_OBJ_FLAG_HIDDEN);
            progress_bar.val = 0;
            frac = 0;
            // LOGI("Progress bar start");
        }
        break;

    case 1:
        if (progress_bar.start == 0) { // to end end progress bar
            state = 0;
            lv_obj_clear_flag(menu, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(progress_bar.bar, LV_OBJ_FLAG_HIDDEN);
            progress_bar.val = 0;
            progress_bar.step = 0; // back to default fill rate for the next use
            frac = 0;
            // LOGI("Progress bar end");
        }
        break;
    }

    if (state == 1) {
        // Fill rate is per-use: the caller may slow it (progress_bar.step) to
        // track a longer operation. Units are tenths of a percent per ~100ms
        // tick (so sub-percent rates are possible); 0 = the normal rate (40).
        int step = progress_bar.step ? progress_bar.step : 40;
        frac += step;
        if (progress_bar.val < 100)
            progress_bar.val += frac / 10;
        frac %= 10;
        if (progress_bar.val > 100)
            progress_bar.val = 100;
        lv_bar_set_value(progress_bar.bar, progress_bar.val, LV_ANIM_OFF);
        lv_timer_handler();
    }
}
