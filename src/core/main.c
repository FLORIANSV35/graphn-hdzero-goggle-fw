#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <log/log.h>
#include <lvgl/lvgl.h>
#include <minIni.h>

#include "lang/language.h"

#ifdef EMULATOR_BUILD
#include "SDLaccess.h"
SDL_mutex *global_sdl_mutex;
#endif

#include "bmi270/accel_gyro.h"
#include "../conf/ui.h"
#include "core/app_state.h"
#include "core/common.hh"
#include "core/elrs.h"
#include "core/ht.h"
#include "core/input_device.h"
#include "core/osd.h"
#include "core/scan_core.h"
#include "core/self_test.h"
#include "core/settings.h"
#include "core/sleep_mode.h"
#include "core/thread.h"
#include "platform/paths.h"
#include "driver/beep.h"
#include "driver/dm5680.h"
#include "driver/esp32.h"
#include "driver/fans.h"
#include "driver/gpadc.h"
#include "driver/gpio.h"
#include "driver/hardware.h"
#include "driver/i2c.h"
#include "driver/it66021.h"
#include "driver/it66121.h"
#include "driver/mcp3021.h"
#include "driver/rtc.h"
#include "driver/screen.h"
#include "driver/tp2825.h"
#include "module/module.h"
#include "ui/page_power.h"
#include "ui/page_scannow.h"
#include "ui/page_source.h"
#include "ui/page_storage.h"
#include "ui/ui_image_setting.h"
#include "ui/ui_main_menu.h"
#include "ui/ui_osd_element_pos.h"
#include "ui/ui_vchip.h"
#include "ui/ui_porting.h"
#include "ui/ui_statusbar.h"
#include "util/sdcard.h"

int gif_cnt = 0;

// See the ELRS backpack readiness gate in main()'s loop.
#define ELRS_ENABLE_MIN_DELAY_SEC 5
#define ELRS_ENABLE_MAX_DELAY_SEC 15

// Set for the lifetime of the boot-time auto-scan menu loop below, so the
// ELRS backpack readiness gate (main()) can wait it out instead of firing
// on a fixed delay while the scan is still actively driving the UI/app
// state.
static volatile bool g_boot_autoscan_running = false;

static void *thread_autoscan(void *ptr) {
    g_boot_autoscan_running = true;
    for (;;) {
        pthread_mutex_lock(&lvgl_mutex);
        main_menu_show(true);
        app_state_push(APP_STATE_SUBMENU);
        submenu_enter();
        pthread_mutex_unlock(&lvgl_mutex);

        if (g_autoscan_exit)
            goto a_exit;

        sleep(5);

        if (g_autoscan_exit)
            goto a_exit;
    }

a_exit:
    g_boot_autoscan_running = false;
    pthread_exit(NULL);
    return NULL;
}

// In normal operation the version thread animates progress_bar (its 100ms
// loop calls progress_bar_update, page_version.c), but start_running executes
// before create_threads -- so a direct boot entry showed a frozen menu for
// the 5-10s the source bring-up takes. Tick the bar from this short-lived
// thread so Load from Boot shows the same loading animation (and the same
// per-source/Auto-BW fill rates) as the equivalent Source-page pick; hand
// off as soon as the main loop starts.
static void *thread_boot_progress(void *ptr) {
    while (progress_bar.start && !g_init_done) {
        progress_bar_update();
        usleep(100000);
    }
    if (!g_init_done)
        progress_bar_update(); // run the bar's end-of-use cleanup tick
    pthread_exit(NULL);
    return NULL;
}

static void boot_progress_start(void) {
    pthread_t pid;
    progress_bar.start = 1;
    if (pthread_create(&pid, NULL, thread_boot_progress, NULL) == 0)
        pthread_detach(pid);
}

void start_running(void) {
    int source;
    if (g_setting.autoscan.source == SETTING_AUTOSCAN_SOURCE_LAST)
        source = g_setting.autoscan.last_source;
    else
        source = g_setting.autoscan.source;

#if defined(HDZBOXPRO) || defined(HDZGOGGLE2)
    // Booting into an explicit source must not inherit Dual mode from the
    // previous session (auto_protocol_detect persists in setting.ini): the
    // Source page's direct picks disable it, so the boot equivalents do too.
    // Without this, Default=HDZero booted with the Dual dial/channel
    // behavior after a Dual session.
    if (source != SETTING_AUTOSCAN_SOURCE_AUTO_DETECT &&
        g_setting.source.auto_protocol_detect) {
        g_setting.source.auto_protocol_detect = false;
        settings_put_bool("source", "auto_protocol_detect", false);
    }
#endif

    // Startup="Scan": run a Scan Now sweep for the default source's protocol
    // at boot instead of entering the source directly (HDZero's historical
    // behavior, now offered for Analog and Dual too). AV In and HDMI In
    // always load directly -- there is nothing to scan -- and the G1's
    // external analog module cannot be scanned either. A dial up/down during
    // initialization (g_init_done) skips the scan, as before.
    bool boot_scan = (g_setting.autoscan.status == SETTING_AUTOSCAN_STATUS_ON) &&
                     !g_setting.autoscan.load_from_boot && (g_init_done == 0);
    // Startup="Menu": open the main menu on the Source page (not the
    // default Scan Now) instead of entering the picked source -- applies
    // uniformly to every source below (boot_scan already implies status=ON,
    // so it never overlaps with this). Nothing gets tuned/loaded: the
    // goggles have a single physical display plane (video OR menu, never
    // both), so loading a channel here would force a visible video/OSD
    // flash before the menu could even appear. app_exit_menu() -- the
    // existing Menu->Video back-press handler -- loads the picked source on
    // demand instead, the first time the user actually leaves the menu.
    bool go_to_menu = (g_setting.autoscan.status == SETTING_AUTOSCAN_STATUS_OFF);

    if (source == SETTING_AUTOSCAN_SOURCE_HDZERO) { // HDZero
        g_source_info.source = SOURCE_HDZERO;
        if (boot_scan) {
            pthread_t pid;
            g_autoscan_exit = false;
            page_scannow_set_boot_scan_mode(0); // SCAN_MODE_HDZERO
            pthread_create(&pid, NULL, thread_autoscan, NULL);
        } else if (go_to_menu) {
            app_switch_to_menu_keep_source();
            main_menu_open_page(&pp_source);
        } else {
            app_state_push(APP_STATE_VIDEO);
            boot_progress_start(); // same loading bar as a Source-page pick
            app_switch_to_hdzero(true);
        }
#if defined(HDZBOXPRO) || defined(HDZGOGGLE2)
    } else if (source == SETTING_AUTOSCAN_SOURCE_AUTO_DETECT) {
        if (boot_scan) {
            pthread_t pid;
            g_autoscan_exit = false;
            page_scannow_set_boot_scan_mode(2); // SCAN_MODE_AUTO (Dual)
            pthread_create(&pid, NULL, thread_autoscan, NULL);
        } else if (go_to_menu) {
            // Skips the dual-protocol probe below (it enters video to test
            // each one) -- lands on Source with whichever source was last
            // active; app_exit_menu() re-probes properly on the way out.
            app_switch_to_menu_keep_source();
            main_menu_open_page(&pp_source);
        } else {
            // Probes both protocols at the current channel and enters video
            // on whichever responds; pushes APP_STATE_VIDEO and sets
            // g_source_info.source itself. It sets the bar's per-Auto-BW fill
            // rate; the ticker just needs to be running before it blocks.
            boot_progress_start();
            page_source_select_auto_detect();
        }
    } else if (source == SETTING_AUTOSCAN_SOURCE_AV_MODULE && boot_scan) {
        // Boot scan on the built-in analog receiver. (The G1 has no built-in
        // analog, so its AV Module default keeps the direct entry below.)
        pthread_t pid;
        g_autoscan_exit = false;
        page_scannow_set_boot_scan_mode(1); // SCAN_MODE_ANALOG
        pthread_create(&pid, NULL, thread_autoscan, NULL);
#endif
    } else if (go_to_menu) {
        if (source == SETTING_AUTOSCAN_SOURCE_AV_MODULE) { // AV Module
            g_hw_stat.av_pal[1] = g_setting.source.analog_format;
            g_source_info.source = SOURCE_AV_MODULE;
        } else if (source == SETTING_AUTOSCAN_SOURCE_AV_IN) { // AV in
            g_hw_stat.av_pal[0] = g_setting.source.analog_format;
            g_source_info.source = SOURCE_AV_IN;
        } else { // HDMI in
            g_source_info.source = SOURCE_HDMI_IN;
        }
        app_switch_to_menu_keep_source();
        main_menu_open_page(&pp_source);
    } else {
        app_state_push(APP_STATE_VIDEO);
        if (source == SETTING_AUTOSCAN_SOURCE_AV_MODULE) { // AV Module
            g_hw_stat.av_pal[1] = g_setting.source.analog_format;
            app_switch_to_analog(0);
            g_source_info.source = SOURCE_AV_MODULE;
        } else if (source == SETTING_AUTOSCAN_SOURCE_AV_IN) { // AV in
            g_hw_stat.av_pal[0] = g_setting.source.analog_format;
            app_switch_to_analog(1);
            g_source_info.source = SOURCE_AV_IN;
        } else { // HDMI in
            sleep(2);
            // g_source_info.hdmi_in_status = IT66021_Sig_det();
            // if (g_source_info.hdmi_in_status) {
            app_switch_to_hdmi_in();
            g_source_info.source = SOURCE_HDMI_IN;
            //} else {
            //    g_source_info.source = SOURCE_HDZERO;
            //    app_state_push(APP_STATE_MAINMENU);
            //}
        }
    }

    // ELRS backpack is brought up later, once the goggle has finished booting
    // (see deferred enable in main()). Enabling it here would land mid HDZero
    // bring-up and wedge the ESP.
}

static void device_init(void) {
    self_test();
    enable_bmi270();
    IT66021_init();
    IT66121_init();
    TP2825_init(1, g_setting.source.analog_format);
    DM5680_req_ver();
    fans_top_setspeed(g_setting.fans.top_speed);
}

#if !defined(HDZBOXPRO)
static lv_style_t style_flat;
static void (*theme_apply_parent)(lv_theme_t *, lv_obj_t *);

// Modern flat look: square corners, no drop shadow on buttons/dropdowns.
static void theme_apply_flat(lv_theme_t *th, lv_obj_t *obj) {
    if (theme_apply_parent)
        theme_apply_parent(th, obj);
    if (lv_obj_check_type(obj, &lv_btn_class) || lv_obj_check_type(obj, &lv_dropdown_class))
        lv_obj_add_style(obj, &style_flat, 0);
}
#endif

void lvgl_init() {
    lv_init();
    ui_theme_apply(g_setting.ui_theme);
    style_init();
    lvgl_init_porting();
    lv_disp_t *dispp = lv_disp_get_default();
    lv_theme_t *theme = lv_theme_default_init(dispp, lv_color_make(0xff, 0xff, 0xff), lv_color_hex(UI_COLOR_ACCENT),
                                              false, LV_FONT_DEFAULT);
#if !defined(HDZBOXPRO)
    lv_style_init(&style_flat);
    lv_style_set_radius(&style_flat, 0);
    lv_style_set_shadow_width(&style_flat, 0);
    theme_apply_parent = theme->apply_cb;
    theme->apply_cb = theme_apply_flat;
#endif
    lv_disp_set_theme(dispp, theme);
#if defined(HDZBOXPRO)
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_make(64, 64, 64), 0);
#else
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(UI_COLOR_BG_ROOT), 0);
#endif
}

int main(int argc, char *argv[]) {
    pthread_mutex_init(&lvgl_mutex, NULL);

#ifdef EMULATOR_BUILD
    global_sdl_mutex = SDL_CreateMutex();
    if (global_sdl_mutex == NULL) {
        LOGE("Failed to create an SDL mutex!");
    }
#endif

    // Resolve emulator filesystem roots before settings/resources are read.
    // On hardware this keeps the compiled-in /mnt/app and /mnt/extsd paths.
    paths_init();

    // 1. Recall configuration
    settings_init();
    settings_load();
#if defined(HDZBOXPRO) || defined(HDZGOGGLE2) || defined(HDZGOGGLE)
    scan_core_self_check();
#endif
    language_init();
#ifdef HDZGOGGLE2
    vclk_phase_init();
#endif
    pclk_phase_init();

    // 2. Initialize communications.
    rtc_init();
    iic_init();
    gpio_init();
    uart_init();

#if defined(HDZGOGGLE2) || defined(HDZBOXPRO)
    gpadc_init();
#endif

    // 3. Initialize core devices.
    mcp3021_init();
    input_device_init();
    hw_stat_init();
    device_init();
    esp32_init();
    elrs_init();
    ht_init();
    beep_init();
#if defined(HDZGOGGLE)
    module_init(); // external analog receiver in the module bay, if one is selected
#endif

    // 4. Initilize UI
    lvgl_init();
    main_menu_init();
    statusbar_init();
    lv_timer_handler();

    // 5. Prepare Display
    screen.start_up();
    Display_UI_init();
    screen.pattern(0, 0, 0);
    osd_init();
    ims_init();
    ui_osd_element_pos_init();
    ui_vchip_init();

    // 6. Enable functionality
    if (g_setting.ht.enable) {
        ht_enable();
    } else {
        ht_disable();
    }

    // 7. Start threads
    g_bootup_sdcard_state = sdcard_mounted() ? 1 : 0;
    start_running();
    create_threads();

    // 8. Synthetic counter for gif refresh
    gif_cnt = 0;

    // 8.1 set initial analog module power state
    Analog_Module_Power(0);

    // Head alarm
    head_alarm_init();

    // 10. Execute main loop
    g_init_done = 1;

#ifdef EMULATOR_BUILD
    input_device_print_help();
#endif

    // Bring the ELRS backpack up once boot has genuinely settled, not just
    // after a fixed delay: enabling it during the busy HDZero bring-up (or
    // while the boot-time auto-scan menu loop is still actively driving the
    // UI/app state) wedges the ESP. ELRS_ENABLE_MIN_DELAY_SEC gives the
    // synchronous HDZero switch time to finish; ELRS_ENABLE_MAX_DELAY_SEC
    // caps how long an idle boot-scan screen can hold the backpack off.
    // (The analog path settles well before the floor, so it is unaffected.)
    // A watchdog (elrs_watchdog_start) backstops whatever this gate misses.
    time_t boot_time = time(NULL);
    bool elrs_backpack_started = false;

    for (;;) {
        pthread_mutex_lock(&lvgl_mutex);
        main_menu_update();
        rtc_persist_tick();
        sleep_reminder();
        statubar_update();
        osd_hdzero_update();
#ifdef EMULATOR_BUILD
        if (gif_cnt % 200 == 0)
            osd_inject_mock_fc();
#endif
        ims_update();
        ui_osd_element_pos_update();
        ui_vchip_update();
        ht_detect_motion();
        lv_timer_handler();
        source_status_timer();
        pthread_mutex_unlock(&lvgl_mutex);

        if (!elrs_backpack_started) {
            time_t elapsed = time(NULL) - boot_time;
            bool settled = !g_boot_autoscan_running && elapsed >= ELRS_ENABLE_MIN_DELAY_SEC;
            if (settled || elapsed >= ELRS_ENABLE_MAX_DELAY_SEC) {
                elrs_backpack_started = true;
                if (g_setting.elrs.enable) {
                    enable_esp32();
                    elrs_watchdog_start();
                }
            }
        }

#if defined(EMULATOR_BUILD) && (defined(__APPLE__) || defined(_WIN32))
        // Cocoa and Windows require SDL events to be pumped on the main thread.
        input_device_pump();
#endif

        usleep(5000);
        gif_cnt++;
    }
    return 0;
}
