#include "page_wifi.h"

#include <arpa/inet.h>
#include <errno.h>
#if defined(__linux__)
#include <linux/if.h>
#else
#include <net/if.h>
#include <sys/socket.h>
#include <sys/sockio.h>
#endif
#include <stdlib.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <log/log.h>
#include <minIni.h>

#include "../conf/ui.h"

#include "core/app_state.h"
#include "core/common.hh"
#include "core/dvr.h"
#include "core/wifi_net.h"
#include "lang/language.h"
#include "module/module.h"
#include "ui/page_common.h"
#include "ui/ui_attribute.h"
#include "ui/ui_keyboard.h"
#include "ui/ui_style.h"
#include "util/filesystem.h"
#include "util/strings.h"
#include "util/system.h"

#define WPA_OUT    "/tmp/wpa_supplicant.out"
#define JOIN_REPORT "/mnt/extsd/wifi_debug.txt"

/**
 * Types
 */
typedef struct {
    btn_group_t button;
    bool dirty;
} button_t;

typedef struct {
    lv_obj_t *label;
    lv_obj_t *input;
    char text[WIFI_MODE_COUNT][WIFI_SSID_MAX];
    bool dirty;
} ssid_t;

typedef struct {
    lv_obj_t *label;
    lv_obj_t *input;
    lv_obj_t *status;
    char text[WIFI_MODE_COUNT][WIFI_PASSWD_MAX];
    bool dirty;
} passwd_t;

typedef struct {
    slider_group_t input;
    bool active;
    bool dirty;
} rf_channel_t;

typedef struct {
    lv_obj_t *label;
    lv_obj_t *input;
    lv_obj_t *status;
    char text[16];
    bool dirty;
} network_t;

typedef struct {
    button_t enable;
    button_t mode;
    ssid_t ssid;
    passwd_t passwd;
    lv_obj_t *apply_settings;
    lv_obj_t *back;
    lv_obj_t *note;
    int row_count;
} page_1_t;

typedef struct {
    button_t dhcp;
    network_t ip_addr;
    network_t netmask;
    network_t gateway;
    network_t dns;
    rf_channel_t rf_channel;
    lv_obj_t *apply_settings;
    int row_count;
} page_2_t;

#define NET_ROWS 5 // networks shown at once on the Networks page (rows 3..7)

typedef struct {
    lv_obj_t *scan;   // "Scan networks"
    lv_obj_t *status; // what is going on
    lv_obj_t *update;        // "Update from GitHub"
    lv_obj_t *update_status; // its progress
    lv_obj_t *live;          // where to watch the live stream
    bool updating;
    bool joining;       // a network was chosen: its result is followed on the status line
    uint32_t join_ms;   // since the apply ended
    bool available; // a newer firmware was found: the next click downloads it
    lv_obj_t *name[NET_ROWS];
    lv_obj_t *info[NET_ROWS];
    wifi_ap_t nets[NET_ROWS];
    int count;
    bool scanning;
    bool stack_temp;   // the scan started the WiFi stack itself: put WiFi back as it was when the page is left
    bool entering_pw;  // the keyboard is taking the password of pending
    wifi_ap_t pending;
    int row_count;
} page_3_t;

typedef struct {
    int item_select;
    button_t page_select;
    page_1_t page_1;
    page_2_t page_2;
    page_3_t page_3;
    int confirm_settings;
    bool dirty;
} page_options_t;

/**
 *  Constants
 */
static char INVALID_TOO_SHORT_STR[64];
static char INVALID_FORMAT_STR[64];

/**
 *  Globals
 */
static lv_coord_t col_dsc[] = {UI_WIFI_COLS};
static lv_coord_t row_dsc[] = {UI_WIFI_ROWS};
static page_options_t page_wifi = {0};
static lv_timer_t *page_wifi_apply_settings_timer = NULL;
static lv_timer_t *page_wifi_apply_settings_pending_timer = NULL;
static bool page_wifi_bootup_pending = true;

/**
 * Refresh WiFi service configuration parameters.
 */
static void page_wifi_update_services() {
    FILE *fp = NULL;

    if (!page_wifi_bootup_pending) {
        /**
         *  Host <-> Client switching
         *  must wipe previous settings.
         */
        unlink(WIFI_AP_ON);
        unlink(WIFI_STA_ON);
        unlink(WIFI_AP_CFG);
        unlink(WIFI_DHCP_CFG);
        unlink(WIFI_STA_CFG);
        unlink(WIFI_DNS_CFG);
    }

    if ((fp = fopen(WIFI_AP_ON, "w"))) {
        fprintf(fp, "#!/bin/sh\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_mac.ko\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_core.ko\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_wlan.ko\n");
        fprintf(fp, "ifconfig wlan0 ");
        str_write_shell_arg(fp, g_setting.wifi.ip_addr);
        fprintf(fp, " netmask ");
        str_write_shell_arg(fp, g_setting.wifi.netmask);
        fprintf(fp, " up\n");
        fprintf(fp, "hostapd /tmp/hostapd.conf&\n");
        fprintf(fp, "udhcpd /tmp/udhcpd.conf&\n");
        fprintf(fp, "route add default gw ");
        str_write_shell_arg(fp, g_setting.wifi.gateway);
        fprintf(fp, "\n");
        fprintf(fp, "/mnt/app/app/record/rtspLive > /tmp/rtspLive.log 2>&1 &\n");
        fclose(fp);
        system_exec("chmod +x " WIFI_AP_ON);
    }

    if ((fp = fopen(WIFI_STA_ON, "w"))) {
        fprintf(fp, "#!/bin/sh\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_mac.ko\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_core.ko\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_wlan.ko\n");
        fprintf(fp, "ifconfig wlan0 up\n");

        if (g_setting.wifi.dhcp) {
            fprintf(fp, "udhcpc -x hostname:");
            str_write_shell_arg(fp, g_setting.wifi.ssid[WIFI_MODE_AP]);
            fprintf(fp, " -x 0x3d:");
            str_write_shell_arg(fp, g_setting.wifi.clientid);
            fprintf(fp, " -r ");
            str_write_shell_arg(fp, g_setting.wifi.ip_addr);
            fprintf(fp, " -i wlan0 -b&\n");
        }

        fprintf(fp, "mkdir /var/log\n");
        // its messages (wrong key, network not found, association refused...) are kept: the Networks page reads them
        fprintf(fp, "wpa_supplicant -Dnl80211 -iwlan0 -c/tmp/wpa_supplicant.conf > " WPA_OUT " 2>&1 &\n");

        if (!g_setting.wifi.dhcp) {
            fprintf(fp, "ifconfig wlan0 ");
            str_write_shell_arg(fp, g_setting.wifi.ip_addr);
            fprintf(fp, "\nroute add default gw ");
            str_write_shell_arg(fp, g_setting.wifi.gateway);
            fprintf(fp, "\n");
        }

        fprintf(fp, "/mnt/app/app/record/rtspLive > /tmp/rtspLive.log 2>&1 &\n");

        fclose(fp);
        system_exec("chmod +x " WIFI_STA_ON);
    }

    if ((fp = fopen(WIFI_AP_CFG, "w"))) {
        fprintf(fp, "interface=wlan0\n");
        fprintf(fp, "driver=nl80211\n");
        fprintf(fp, "ssid=%s\n", g_setting.wifi.ssid[WIFI_MODE_AP]);
        fprintf(fp, "channel=%d\n", g_setting.wifi.rf_channel);
        fprintf(fp, "hw_mode=g\n");
        fprintf(fp, "ieee80211n=1\n");
        fprintf(fp, "wmm_enabled=1\n");
        fprintf(fp, "ignore_broadcast_ssid=0\n");
        fprintf(fp, "auth_algs=1\n");
        // WPA2 with AES (CCMP) only: the old WPA+WPA2 / TKIP mix makes iOS and
        // Android flag the network as "weak security".
        fprintf(fp, "wpa=2\n");
        fprintf(fp, "wpa_passphrase=%s\n", g_setting.wifi.passwd[WIFI_MODE_AP]);
        fprintf(fp, "wpa_key_mgmt=WPA-PSK\n");
        fprintf(fp, "rsn_pairwise=CCMP\n");
        fclose(fp);
    }

    if ((fp = fopen(WIFI_DHCP_CFG, "w"))) {
        int ip[4];
        sscanf(g_setting.wifi.ip_addr, "%d.%d.%d.%d", &ip[3], &ip[2], &ip[1], &ip[0]);
        fprintf(fp, "start\t%d.%d.%d.100\n", ip[3], ip[2], ip[1]);
        fprintf(fp, "end\t%d.%d.%d.254\n", ip[3], ip[2], ip[1]);
        fprintf(fp, "interface\twlan0\n");
        fprintf(fp, "opt\tdns\t0.0.0.0\n");
        fprintf(fp, "option\tsubnet\t%s\n", g_setting.wifi.netmask);
        // Phones (iOS) want a router in the lease: always the .1 of the hotspot's network
        // (192.168.2.1 by default), whatever the gateway kept for the client mode is.
        fprintf(fp, "opt\trouter\t%d.%d.%d.%d\n", ip[3], ip[2], ip[1], 1);
        fprintf(fp, "opt\twins\t0.0.0.0\n");
        fprintf(fp, "option\tdomain\tlocal\n");
        fprintf(fp, "option\tlease\t864000\n");
        fclose(fp);
    }

    if ((fp = fopen(WIFI_STA_CFG, "w"))) {
        // every network the goggle remembers (and the one of the Client settings): it joins the one in range
        wifi_write_sta_conf(fp, &g_setting.wifi);
        fclose(fp);
    }

    if (g_setting.wifi.mode == WIFI_MODE_STA &&
        !g_setting.wifi.dhcp &&
        (fp = fopen(WIFI_DNS_CFG, "w"))) {
        fprintf(fp, "nameserver %s\n", g_setting.wifi.dns);
        fprintf(fp, "options wlan0 trust-ad\n");
        fclose(fp);
        system_exec("ln -snf /tmp/resolve.conf /etc/resolve.conf");
    }
}

/**
 * Generate a unqiue Client ID based on a hex seed.
 */
static void page_wifi_generate_clientid(char *buffer, int size) {
    static const char *seed = "0123456789ABCDEF";
    for (int i = 0; i < size; i++) {
        buffer[i] = seed[rand() % 16];
    }
    buffer[size - 1] = '\0';
}

/**
 * Hide password text from being viewed when browsing menu.
 */
static void page_wifi_mask_password(lv_obj_t *obj, int size) {
    static char buffer[128];
    for (int i = 0; i < size; ++i) {
        buffer[i] = '*';
    }
    buffer[size] = 0;

    lv_label_set_text(obj, buffer);
}

static void page_wifi_activate_services();
static void page_wifi_apply_settings_timer_cb(struct _lv_timer_t *timer);
static const char *page_wifi_get_real_address();

/**
 * Update settings and apply them.
 *
 *  Note: This function will be invoked asynchronously post bootup and may
 *        require additional APP_STATE checks to ensure integrity of execution.
 */
static void page_wifi_update_settings() {
    g_setting.wifi.enable = btn_group_get_sel(&page_wifi.page_1.enable.button) == 0;
    g_setting.wifi.mode = btn_group_get_sel(&page_wifi.page_1.mode.button);
    g_setting.wifi.dhcp = btn_group_get_sel(&page_wifi.page_2.dhcp.button) == 0;

    snprintf(g_setting.wifi.ssid[g_setting.wifi.mode], WIFI_SSID_MAX, "%s", page_wifi.page_1.ssid.text[g_setting.wifi.mode]);
    snprintf(g_setting.wifi.passwd[g_setting.wifi.mode], WIFI_PASSWD_MAX, "%s", page_wifi.page_1.passwd.text[g_setting.wifi.mode]);

    snprintf(g_setting.wifi.ip_addr, WIFI_NETWORK_MAX, "%s", page_wifi.page_2.ip_addr.text);
    snprintf(g_setting.wifi.netmask, WIFI_NETWORK_MAX, "%s", page_wifi.page_2.netmask.text);
    snprintf(g_setting.wifi.gateway, WIFI_NETWORK_MAX, "%s", page_wifi.page_2.gateway.text);
    snprintf(g_setting.wifi.dns, WIFI_NETWORK_MAX, "%s", page_wifi.page_2.dns.text);

    if (0 == strlen(g_setting.wifi.clientid)) {
        page_wifi_generate_clientid(g_setting.wifi.clientid, WIFI_CLIENTID_MAX);
        ini_puts("wifi", "clientid", g_setting.wifi.clientid, SETTING_INI);
    }

    settings_put_bool("wifi", "enable", g_setting.wifi.enable);
    ini_putl("wifi", "mode", g_setting.wifi.mode, SETTING_INI);
    ini_puts("wifi", "ap_ssid", g_setting.wifi.ssid[WIFI_MODE_AP], SETTING_INI);
    ini_puts("wifi", "ap_passwd", g_setting.wifi.passwd[WIFI_MODE_AP], SETTING_INI);
    ini_puts("wifi", "sta_ssid", g_setting.wifi.ssid[WIFI_MODE_STA], SETTING_INI);
    ini_puts("wifi", "sta_passwd", g_setting.wifi.passwd[WIFI_MODE_STA], SETTING_INI);
    settings_put_bool("wifi", "dhcp", g_setting.wifi.dhcp);
    ini_puts("wifi", "ip_addr", g_setting.wifi.ip_addr, SETTING_INI);
    ini_puts("wifi", "netmask", g_setting.wifi.netmask, SETTING_INI);
    ini_puts("wifi", "gateway", g_setting.wifi.gateway, SETTING_INI);
    ini_puts("wifi", "dns", g_setting.wifi.dns, SETTING_INI);
    ini_putl("wifi", "rf_channel", g_setting.wifi.rf_channel, SETTING_INI);

    // Prepare WiFi interfaces
    if (!page_wifi_bootup_pending) {
        system_script(WIFI_OFF);
    }

    // The WiFi chip's SDIO bus is on the Goggle 1 module bay lines: module control lets go of
    // them before WiFi starts, and takes them again once it is off.
    module_wifi_hold(false);
    if (!module_wifi_changed()) {
        LOGE("WiFi not started: the module bay still holds its lines");
        g_setting.wifi.enable = false;
        settings_put_bool("wifi", "enable", false);
        btn_group_set_sel(&page_wifi.page_1.enable.button, 1);
        module_wifi_changed();
    }
    page_wifi_update_services();
    page_wifi_activate_services();
}

/**
 * Start the WiFi services the settings ask for (the services files are already written).
 */
static void page_wifi_activate_services() {
    if (g_setting.wifi.enable) {
        if (g_app_state == APP_STATE_MAINMENU) {
#if defined(HDZGOGGLE) || defined(HDZGOGGLE2)
            dvr_update_vi_conf(VR_1080P30);
#elif defined(HDZBOXPRO)
            dvr_update_vi_conf(VR_720P60);
#endif
        }
        if (WIFI_MODE_AP == g_setting.wifi.mode) {
            system_script(WIFI_AP_ON);
        } else {
            system_script(WIFI_STA_ON);
        }
    }
}

/**
 * WiFi Share: the web portal over a Host hotspot, only for the time of the share. The WiFi
 * Module (live stream) is its own thing and ends the share as it was before it:
 *   WiFi Module off              -> the share starts the hotspot, and stops it at the end
 *   on, as a Host                -> the share only adds the portal, hotspot / live stream stay
 *   on, as a Client              -> the Client is left for the share, and reconnected after it
 */
static bool wifi_share_running = false;
static bool wifi_share_was_on = false;
static bool wifi_share_was_host = false;

bool wifi_share_available(void) {
#if defined(_WIN32)
    return false;
#else
    return g_setting.has_all_features;
#endif
}

bool wifi_share_active(void) {
    return wifi_share_running;
}

void wifi_share_start(void) {
    if (wifi_share_running)
        return;

    if (!module_wifi_hold(true)) {
        LOGE("WiFi Share not started: the module bay still holds its lines");
        module_wifi_hold(false);
        return;
    }
    wifi_share_was_on = g_setting.wifi.enable;
    wifi_share_was_host = (g_setting.wifi.mode == WIFI_MODE_AP);

    if (access(WIFI_AP_ON, F_OK) != 0)
        page_wifi_update_services();

    if (!(wifi_share_was_on && wifi_share_was_host)) {
        if (wifi_share_was_on)
            system_script(WIFI_OFF); // leave the Client connection
        system_script(WIFI_AP_ON);
        // The share only serves files: the RTSP live server that script started is not needed
        // and takes CPU away from the transfer. (Left alone when the WiFi Module already runs
        // as a Host: it is its live stream.)
        system_exec("killall rtspLive");
    }

    char cmd[128];
    snprintf(cmd, sizeof(cmd), "%s start", WIFI_PORTAL);
    system_script(cmd);
    wifi_share_running = true;
}

void wifi_share_stop(void) {
    if (!wifi_share_running)
        return;
    wifi_share_running = false;

    system_script(WIFI_PORTAL " stop");

    if (!(wifi_share_was_on && wifi_share_was_host)) {
        system_script(WIFI_OFF);
        if (wifi_share_was_on) // it was a Client: reconnect it
            system_script(WIFI_STA_ON);
    }
    module_wifi_hold(false);
}

/**
 * Acquire the actual address in use.
 */
static const char *page_wifi_get_real_address() {
#if defined(_WIN32)
    // wlan0 SIOCGIFADDR has no Windows equivalent; wifi is device-only, inert here.
    return NULL;
#else
    const char *address = NULL;
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);

    if (fd >= 0) {
        struct ifreq ifr;
        strcpy(ifr.ifr_name, "wlan0");

        // Try to derive the real ip address
        if (0 == ioctl(fd, SIOCGIFADDR, &ifr)) {
            address = inet_ntoa(((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr);
        }

        close(fd);
    }

    return address;
#endif
}

/**
 * Updates the all notes on every page.
 */
static void page_wifi_update_page_1_notes() {
    const char *address = page_wifi_get_real_address();

    if (btn_group_get_sel(&page_wifi.page_1.mode.button) == WIFI_MODE_STA &&
        btn_group_get_sel(&page_wifi.page_2.dhcp.button) == 0 &&
        address == NULL) {
        address = "x.x.x.x";
    }

    static char buf[1024];
    snprintf(buf, sizeof(buf), "%s:\n    %s,%s.\n%s:\n    1. %s.\n    2. %s:\n        rtsp://%s:8554/hdzero\n",
             _lang("Password Requirements"),
             _lang("Minimum 8 characters"),
             _lang("maximum 64 characters"),
             _lang("Live stream"),
             _lang("Connect to the WiFi network identified above"),
             _lang("Use VLC Player to open a Network Stream"),
             address ? address : page_wifi.page_2.ip_addr.text);
    lv_label_set_text(page_wifi.page_1.note, buf);
}

/**
 * Acquire all settings and refresh UI text elements.
 */
static void page_wifi_sync_settings() {
    for (int i = 0; i < WIFI_MODE_COUNT; ++i) {
        snprintf(page_wifi.page_1.ssid.text[i], sizeof(page_wifi.page_1.ssid.text[i]), "%s", g_setting.wifi.ssid[i]);
        snprintf(page_wifi.page_1.passwd.text[i], sizeof(page_wifi.page_1.passwd.text[i]), "%s", g_setting.wifi.passwd[i]);
    }

    snprintf(page_wifi.page_2.ip_addr.text, sizeof(page_wifi.page_2.ip_addr.text), "%s", g_setting.wifi.ip_addr);
    snprintf(page_wifi.page_2.netmask.text, sizeof(page_wifi.page_2.netmask.text), "%s", g_setting.wifi.netmask);
    snprintf(page_wifi.page_2.gateway.text, sizeof(page_wifi.page_2.gateway.text), "%s", g_setting.wifi.gateway);
    snprintf(page_wifi.page_2.dns.text, sizeof(page_wifi.page_2.dns.text), "%s", g_setting.wifi.dns);
}

/**
 * Returns the max scrollable page elements for selected page.
 */
static int page_wifi_get_current_page_max() {
    switch (btn_group_get_sel(&page_wifi.page_select.button)) {
    default:
    case 0:
        return page_wifi.page_1.row_count;
    case 1:
        return page_wifi.page_2.row_count;
    case 2:
        return 3 + page_wifi.page_3.count; // the page selector, Scan, Update, then the networks found
    }
}

static void page_wifi_show_networks();
static void page_wifi_update_set_status(const char *text);

/**
 * Update UI to reflect current wifi page options.
 */
static void page_wifi_update_current_page(int which) {
    for (size_t i = 0; i < MAX_PANELS; i++) {
        lv_obj_add_flag(pp_wifi.p_arr.panel[i], FLAG_SELECTABLE);
    }

    // Page 1
    btn_group_show(&page_wifi.page_1.enable.button, false);
    btn_group_show(&page_wifi.page_1.mode.button, false);
    lv_obj_add_flag(page_wifi.page_1.ssid.label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_1.ssid.input, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_1.passwd.label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_1.passwd.input, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_1.passwd.status, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_1.apply_settings, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_1.back, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_1.note, LV_OBJ_FLAG_HIDDEN);

    // Page 2
    btn_group_show(&page_wifi.page_2.dhcp.button, false);
    lv_obj_add_flag(page_wifi.page_2.ip_addr.label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_2.ip_addr.input, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_2.netmask.label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_2.gateway.label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_2.gateway.input, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_2.netmask.input, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_2.dns.label, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_2.dns.input, LV_OBJ_FLAG_HIDDEN);
    slider_show(&page_wifi.page_2.rf_channel.input, false);
    lv_obj_add_flag(page_wifi.page_2.apply_settings, LV_OBJ_FLAG_HIDDEN);

    // Page 3
    lv_obj_add_flag(page_wifi.page_3.scan, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_3.status, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_3.update, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_3.update_status, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(page_wifi.page_3.live, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < NET_ROWS; i++) {
        lv_obj_add_flag(page_wifi.page_3.name[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(page_wifi.page_3.info[i], LV_OBJ_FLAG_HIDDEN);
    }

    switch (which) {
    case 0:
        pp_wifi.p_arr.max = page_wifi.page_1.row_count;
        btn_group_show(&page_wifi.page_1.enable.button, true);
        btn_group_show(&page_wifi.page_1.mode.button, true);
        lv_obj_clear_flag(page_wifi.page_1.ssid.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_1.ssid.input, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_1.passwd.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_1.passwd.input, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_1.passwd.status, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_1.apply_settings, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_1.back, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_1.note, LV_OBJ_FLAG_HIDDEN);
        page_wifi_update_page_1_notes();
        break;
    case 1:
        pp_wifi.p_arr.max = page_wifi.page_2.row_count;
        btn_group_show(&page_wifi.page_2.dhcp.button, true);
        btn_group_enable(&page_wifi.page_2.dhcp.button, page_wifi.page_1.mode.button.current == WIFI_MODE_STA);
        if (page_wifi.page_1.mode.button.current != WIFI_MODE_STA) {
            lv_obj_clear_flag(pp_wifi.p_arr.panel[1], FLAG_SELECTABLE);
        }

        lv_obj_clear_flag(page_wifi.page_2.ip_addr.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_2.ip_addr.input, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_2.netmask.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_2.netmask.input, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_2.gateway.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_2.gateway.input, LV_OBJ_FLAG_HIDDEN);

        if (page_wifi.page_1.mode.button.current == WIFI_MODE_AP ||
            (page_wifi.page_1.mode.button.current == WIFI_MODE_STA &&
             page_wifi.page_2.dhcp.button.current == 1)) {
            lv_obj_clear_state(page_wifi.page_2.netmask.label, STATE_DISABLED);
            lv_obj_clear_state(page_wifi.page_2.netmask.input, STATE_DISABLED);
            lv_obj_clear_state(page_wifi.page_2.gateway.label, STATE_DISABLED);
            lv_obj_clear_state(page_wifi.page_2.gateway.input, STATE_DISABLED);
        } else {
            lv_obj_add_state(page_wifi.page_2.netmask.label, STATE_DISABLED);
            lv_obj_add_state(page_wifi.page_2.netmask.input, STATE_DISABLED);
            lv_obj_add_state(page_wifi.page_2.gateway.label, STATE_DISABLED);
            lv_obj_add_state(page_wifi.page_2.gateway.input, STATE_DISABLED);
            lv_obj_clear_flag(pp_wifi.p_arr.panel[3], FLAG_SELECTABLE);
            lv_obj_clear_flag(pp_wifi.p_arr.panel[4], FLAG_SELECTABLE);
        }

        lv_obj_clear_flag(page_wifi.page_2.dns.label, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_2.dns.input, LV_OBJ_FLAG_HIDDEN);

        if (page_wifi.page_1.mode.button.current == WIFI_MODE_STA &&
            page_wifi.page_2.dhcp.button.current == 1) {
            lv_obj_clear_state(page_wifi.page_2.dns.label, STATE_DISABLED);
            lv_obj_clear_state(page_wifi.page_2.dns.input, STATE_DISABLED);
        } else {
            lv_obj_add_state(page_wifi.page_2.dns.label, STATE_DISABLED);
            lv_obj_add_state(page_wifi.page_2.dns.input, STATE_DISABLED);
            lv_obj_clear_flag(pp_wifi.p_arr.panel[5], FLAG_SELECTABLE);
        }

        slider_show(&page_wifi.page_2.rf_channel.input, true);
        slider_enable(&page_wifi.page_2.rf_channel.input, page_wifi.page_1.mode.button.current == WIFI_MODE_AP);
        if (page_wifi.page_1.mode.button.current != WIFI_MODE_AP) {
            lv_obj_clear_flag(pp_wifi.p_arr.panel[6], FLAG_SELECTABLE);
        }

        lv_obj_clear_flag(page_wifi.page_2.apply_settings, LV_OBJ_FLAG_HIDDEN);
        break;
    case 2:
        pp_wifi.p_arr.max = page_wifi_get_current_page_max();
        lv_obj_clear_flag(page_wifi.page_3.scan, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_3.status, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_3.update, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_3.update_status, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(page_wifi.page_3.live, LV_OBJ_FLAG_HIDDEN);
        page_wifi_show_networks();
        break;
    }
}

/**
 * Revert the 'Apply Settings' text back to it's initial text and colored state.
 */
static void page_wifi_apply_settings_reset() {
    lv_label_set_text(page_wifi.page_1.apply_settings, _lang("Apply Settings"));
    lv_label_set_text(page_wifi.page_2.apply_settings, _lang("Apply Settings"));
    page_wifi.confirm_settings = 0;
}

/**
 * Reset dirty flags across all objects.
 */
static void page_wifi_dirty_flag_reset() {
    page_wifi.dirty =
        page_wifi.page_1.enable.dirty =
            page_wifi.page_1.mode.dirty =
                page_wifi.page_1.ssid.dirty =
                    page_wifi.page_1.passwd.dirty =
                        page_wifi.page_2.dhcp.dirty =
                            page_wifi.page_2.ip_addr.dirty =
                                page_wifi.page_2.netmask.dirty =
                                    page_wifi.page_2.gateway.dirty =
                                        page_wifi.page_2.dns.dirty =
                                            page_wifi.page_2.rf_channel.dirty = false;
}

/**
 * Callback timer when changes are pending, `Apply Settings` will glow RED.
 */
static void page_wifi_apply_settings_pending_cb(struct _lv_timer_t *timer) {
    if (page_wifi.dirty && !page_wifi.confirm_settings) {
        static int dir = 20;
        static char buf[128];
        static uint8_t red = 150;
        snprintf(buf, sizeof(buf), "#%02x0000 %s#", red, _lang("Apply Settings"));
        lv_label_set_text(page_wifi.page_1.apply_settings, buf);
        lv_label_set_text(page_wifi.page_2.apply_settings, buf);
        if (red >= 250) {
            dir = -20;
            red = 250;
        } else if (red <= 150) {
            dir = 20;
            red = 150;
        }
        red += dir;
    }
}

/**
 * Callback invoked once `Apply Settings` is triggered and confirmed via the menu.
 */
static void page_wifi_apply_settings_timer_cb(struct _lv_timer_t *timer) {
    page_wifi_update_settings();
    page_wifi_dirty_flag_reset();
    page_wifi_apply_settings_reset();
}

/**
 * Verify if user entered text contains a valid network adresses.
 */
static bool page_wifi_is_network_address_valid(const char *address) {
#if defined(_WIN32)
    // Portable IPv4 validation (avoids winsock); equivalent to inet_pton for AF_INET.
    unsigned a, b, c, d;
    char extra;
    return sscanf(address, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) == 4 &&
           a < 256 && b < 256 && c < 256 && d < 256;
#else
    struct sockaddr_in sa;
    return 1 == inet_pton(AF_INET, address, &(sa.sin_addr));
#endif
}

/**
 * Marks the overall dirty bit and sets the callback if dirty.
 */
static void page_wifi_update_dirty_flag() {
    page_wifi.dirty =
        page_wifi.page_1.enable.dirty ||
        page_wifi.page_1.mode.dirty ||
        page_wifi.page_1.ssid.dirty ||
        page_wifi.page_1.passwd.dirty ||
        page_wifi.page_2.dhcp.dirty ||
        page_wifi.page_2.ip_addr.dirty ||
        page_wifi.page_2.netmask.dirty ||
        page_wifi.page_2.gateway.dirty ||
        page_wifi.page_2.dns.dirty ||
        page_wifi.page_2.rf_channel.dirty;

    if (page_wifi.dirty) {
        if (!page_wifi_apply_settings_pending_timer) {
            page_wifi_apply_settings_pending_timer = lv_timer_create(page_wifi_apply_settings_pending_cb, 50, NULL);
            lv_timer_set_repeat_count(page_wifi_apply_settings_pending_timer, -1);
        }
    } else {
        page_wifi_apply_settings_reset();
    }
}

/* ---- Networks page ---- */

#define WIFI_SCAN_ON  "/tmp/wlan_scan.sh"
#define WIFI_SCAN_CFG "/tmp/wpa_scan.conf"

/**
 * A network name made to fit a label: at most max characters (a UTF-8 character is never cut), "~" after a cut,
 * and no '#' (the labels take it for a colour code).
 */
static void page_wifi_short_name(char *out, size_t size, const char *ssid, int max) {
    size_t o = 0;
    int chars = 0;
    for (const char *c = ssid; *c && o + 5 < size; c++) {
        if (((unsigned char)*c & 0xC0) != 0x80) { // first byte of a character
            if (chars == max) {
                out[o++] = '~';
                break;
            }
            chars++;
        }
        out[o++] = *c == '#' ? '?' : *c;
    }
    out[o] = '\0';
}

static void page_wifi_set_status(const char *text) {
    lv_label_set_text(page_wifi.page_3.status, text);
}

/**
 * Fill the rows of the Networks page from the list of the last scan: the strength, and what the network needs.
 */
static void page_wifi_show_networks() {
    page_3_t *p = &page_wifi.page_3;
    bool visible = btn_group_get_sel(&page_wifi.page_select.button) == 2;
    bool joined = g_setting.wifi.enable && g_setting.wifi.mode == WIFI_MODE_STA && !p->stack_temp &&
                  page_wifi_get_real_address() != NULL;

    for (int i = 0; i < NET_ROWS; i++) {
        if (!visible || i >= p->count) {
            lv_obj_add_flag(p->name[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(p->info[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        const wifi_ap_t *ap = &p->nets[i];
        char name[WIFI_SSID_MAX], text[WIFI_SSID_MAX + 16], info[40];
        snprintf(name, sizeof(name), "%s", ap->ssid);
        for (char *c = name; *c; c++) // '#' would be taken as a colour code by the label
            if (*c == '#')
                *c = '?';
        if (joined && strcmp(ap->ssid, g_setting.wifi.ssid[WIFI_MODE_STA]) == 0)
            snprintf(text, sizeof(text), "#00FF00 %s#", name);
        else
            snprintf(text, sizeof(text), "%s", name);
        snprintf(info, sizeof(info), "%.*s%.*s  %s", ap->bars, "||||", 4 - ap->bars, "....",
                 !ap->supported ? _lang("n/a") : ap->known ? _lang("saved") : !ap->secured ? _lang("open") : "");
        lv_label_set_text(p->name[i], text);
        lv_label_set_text(p->info[i], info);
        lv_obj_clear_flag(p->name[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(p->info[i], LV_OBJ_FLAG_HIDDEN);
    }
}

/**
 * Put WiFi back as the settings want it, after a scan that had to start the Client stack by itself.
 */
static void page_wifi_restore_after_scan() {
    if (!page_wifi.page_3.stack_temp)
        return;
    page_wifi.page_3.stack_temp = false;
    system_script(WIFI_OFF);
    page_wifi_update_services();
    page_wifi_activate_services();
    module_wifi_hold(false);
}

static void page_wifi_scan_begin() {
    page_3_t *p = &page_wifi.page_3;
    if (p->scanning)
        return;

    // What starts the Client side when it is not running (a Host, or WiFi off): the modules, wlan0 and a
    // wpa_supplicant with no network, only there to scan.
    FILE *fp = fopen(WIFI_SCAN_CFG, "w");
    if (fp) {
        fprintf(fp, "ctrl_interface=/var/log/wpa_supplicant\nupdate_config=0\n");
        fclose(fp);
    }
    if ((fp = fopen(WIFI_SCAN_ON, "w"))) {
        fprintf(fp, "#!/bin/sh\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_mac.ko\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_core.ko\n");
        fprintf(fp, "insmod /mnt/app/ko/xradio_wlan.ko\n");
        fprintf(fp, "ifconfig wlan0 up\n");
        fprintf(fp, "mkdir -p /var/log\n");
        fprintf(fp, "wpa_supplicant -Dnl80211 -iwlan0 -c" WIFI_SCAN_CFG " &\n");
        fclose(fp);
        system_exec("chmod +x " WIFI_SCAN_ON);
    }

    p->count = 0;
    p->entering_pw = false;
    page_wifi_show_networks();
    if (module_wifi_hold(true) && wifi_scan_start(WIFI_OFF " > /tmp/wlan_stop.log 2>&1; " WIFI_SCAN_ON " > /tmp/wlan_scan.log 2>&1")) {
        p->scanning = true;
        page_wifi_set_status(_lang("Scanning..."));
    } else {
        page_wifi_set_status(_lang("No WiFi here"));
    }
    pp_wifi.p_arr.max = page_wifi_get_current_page_max();
}

/**
 * Invoked periodically: the scan runs in a thread, its end is picked up here.
 */
static void page_wifi_poll_scan() {
    page_3_t *p = &page_wifi.page_3;
    if (!p->scanning)
        return;
    wifi_scan_state_t st = wifi_scan_state();
    if (st == WIFI_SCAN_RUNNING)
        return;

    p->scanning = false;
    if (wifi_scan_started_stack())
        p->stack_temp = true;
    char buf[48];
    if (st == WIFI_SCAN_DONE) {
        p->count = wifi_scan_results(&g_setting.wifi, p->nets, NET_ROWS);
        for (int i = 0; i < p->count; i++)
            LOGI("wifi scan: '%s' %d dBm flags=%s secured=%d supported=%d known=%d", p->nets[i].ssid, p->nets[i].level,
                 p->nets[i].flags, p->nets[i].secured, p->nets[i].supported, p->nets[i].known);
        if (p->count > 0)
            snprintf(buf, sizeof(buf), "%d %s", p->count, _lang("networks"));
        else
            snprintf(buf, sizeof(buf), "%s", _lang("No network found"));
        page_wifi_set_status(buf);
    } else {
        p->count = 0;
        page_wifi_set_status(_lang("Scan failed"));
    }

    if (g_app_state != APP_STATE_WIFI) { // the page was left during the scan
        page_wifi_restore_after_scan();
        return;
    }
    page_wifi_show_networks();
    if (!keyboard_active())
        pp_wifi.p_arr.max = page_wifi_get_current_page_max();
}

/**
 * Join a network: remember it, set it as the Client network, and apply (WiFi on, Client mode).
 */
static void page_wifi_connect(const char *ssid, const char *passwd) {
    page_3_t *p = &page_wifi.page_3;
    wifi_known_remember(&g_setting.wifi, ssid, passwd);
    settings_wifi_known_save();

    btn_group_set_sel(&page_wifi.page_1.enable.button, 0); // On
    btn_group_set_sel(&page_wifi.page_1.mode.button, WIFI_MODE_STA);
    snprintf(page_wifi.page_1.ssid.text[WIFI_MODE_STA], WIFI_SSID_MAX, "%s", ssid);
    snprintf(page_wifi.page_1.passwd.text[WIFI_MODE_STA], WIFI_PASSWD_MAX, "%s", passwd);
    lv_label_set_text(page_wifi.page_1.ssid.input, page_wifi.page_1.ssid.text[WIFI_MODE_STA]);
    page_wifi_mask_password(page_wifi.page_1.passwd.input, strlen(passwd));

    p->stack_temp = false; // applying restarts WiFi from the start anyway
    char buf[WIFI_SSID_MAX + 32];
    snprintf(buf, sizeof(buf), "%s %s...", _lang("Joining"), ssid);
    page_wifi_set_status(buf);
    p->joining = true;
    p->join_ms = 0;
    page_wifi.confirm_settings = 2; // the roller is ignored until the apply is done
    page_wifi_apply_settings_timer = lv_timer_create(page_wifi_apply_settings_timer_cb, 300, NULL);
    lv_timer_set_repeat_count(page_wifi_apply_settings_timer, 1);
}

/**
 * Look on GitHub for a newer firmware of this fork and save it on the SD card (fw_update.sh, in the background).
 * It is then installed from the Version page, like any firmware file.
 */
static void page_wifi_update_set_status(const char *text) {
    lv_label_set_text(page_wifi.page_3.update_status, text);
}

static void page_wifi_update_begin() {
    page_3_t *p = &page_wifi.page_3;
    if (p->updating)
        return;
    if (page_wifi_get_real_address() == NULL || p->stack_temp || p->scanning) {
        page_wifi_update_set_status(_lang("Join a network first"));
        return;
    }
    unlink(FW_UPDATE_STATUS);
    // the first click only looks; if a newer firmware is found, a second click downloads it
    if (p->available)
        system_exec(WIFI_FW_UPDATE " download > /tmp/fw_update.log 2>&1 &");
    else
        system_exec(WIFI_FW_UPDATE " check > /tmp/fw_update.log 2>&1 &");
    p->updating = true;
    page_wifi_update_set_status(p->available ? _lang("Downloading") : _lang("Checking GitHub..."));
    p->available = false;
}

static void page_wifi_poll_update() {
    page_3_t *p = &page_wifi.page_3;
    if (!p->updating)
        return;
    FILE *fp = fopen(FW_UPDATE_STATUS, "r");
    if (!fp)
        return;
    char line[200] = {0};
    if (!fgets(line, sizeof(line), fp))
        line[0] = '\0';
    fclose(fp);
    line[strcspn(line, "\r\n")] = '\0';

    // STATE|ARG|ARG|ARG
    char *a1 = strchr(line, '|'), *a2 = NULL, *a3 = NULL;
    if (a1) {
        *a1++ = '\0';
        a2 = strchr(a1, '|');
        if (a2) {
            *a2++ = '\0';
            a3 = strchr(a2, '|');
            if (a3)
                *a3++ = '\0';
        }
    }
    char buf[256];
    if (!strcmp(line, "checking")) {
        snprintf(buf, sizeof(buf), "%s", _lang("Checking GitHub..."));
    } else if (!strcmp(line, "downloading") && a1) {
        snprintf(buf, sizeof(buf), "%s %s%%", _lang("Downloading"), a1);
    } else if (!strcmp(line, "uptodate") && a1) {
        snprintf(buf, sizeof(buf), "%s (%s)", _lang("Up to date"), a1);
        p->updating = false;
    } else if (!strcmp(line, "available") && a1 && a3) {
        snprintf(buf, sizeof(buf), "#FFFF00 %s# (%.1f MB): %s", a1, atof(a3) / 1048576.0, _lang("click to download"));
        p->available = true;
        p->updating = false;
    } else if (!strcmp(line, "ready") && a1) {
        snprintf(buf, sizeof(buf), "#00FF00 %s#  %s", _lang("Saved on the SD card"), a1);
        p->updating = false;
    } else if (!strcmp(line, "error") && a1) {
        snprintf(buf, sizeof(buf), "#FF0000 %s#", a1);
        p->updating = false;
    } else {
        return;
    }
    page_wifi_update_set_status(buf);
}

/**
 * The end of what wpa_supplicant printed, boiled down to a reason ("" if none).
 */
static void page_wifi_join_hint(char *out, size_t size) {
    char text[4096];
    size_t n = 0;
    FILE *fp = fopen(WPA_OUT, "r");
    out[0] = '\0';
    if (!fp)
        return;
    if (fseek(fp, 0, SEEK_END) == 0) {
        long end = ftell(fp);
        fseek(fp, end > (long)sizeof(text) - 1 ? end - (long)(sizeof(text) - 1) : 0, SEEK_SET);
    }
    n = fread(text, 1, sizeof(text) - 1, fp);
    fclose(fp);
    text[n] = '\0';
    wifi_join_hint(text, out, size);
}

/**
 * A join that failed: write what is known to the SD card, to be read on a computer (the password is hidden).
 */
static void page_wifi_write_join_report(const char *ssid) {
    FILE *fp = fopen(JOIN_REPORT, "w");
    if (!fp)
        return;
    char r[2048];
    fprintf(fp, "WiFi join report: '%s'\n\n== wpa_supplicant STATUS ==\n", ssid);
    if (wifi_ctrl_query("STATUS", r, sizeof(r)) > 0)
        fputs(r, fp);
    else
        fputs("(no answer: wpa_supplicant is not running)\n", fp);
    fprintf(fp, "\n== LIST_NETWORKS ==\n");
    if (wifi_ctrl_query("LIST_NETWORKS", r, sizeof(r)) > 0)
        fputs(r, fp);
    fprintf(fp, "\n== what the last scan saw (the flags tell the security of a network) ==\n");
    for (int i = 0; i < page_wifi.page_3.count; i++)
        fprintf(fp, "%s  %d dBm  %s\n", page_wifi.page_3.nets[i].ssid, page_wifi.page_3.nets[i].level, page_wifi.page_3.nets[i].flags);
    fclose(fp);
    system_exec("{ echo; echo '== wpa_supplicant output =='; tail -n 80 " WPA_OUT
                "; echo; echo '== configuration (keys hidden) =='; sed 's/psk=.*/psk=***/' " WIFI_STA_CFG
                "; echo; echo '== wlan0 =='; ifconfig wlan0; echo; echo '== processes =='; ps | grep -E 'wpa|udhcp'"
                "; echo; echo '== kernel =='; dmesg | tail -40; } >> " JOIN_REPORT " 2>&1");
}

/**
 * Once a second, with the Networks page open: the joined network in green, and where to watch the live stream.
 */
static void page_wifi_refresh_networks_info(uint32_t delta_ms) {
    static uint32_t acc = 0;
    acc += delta_ms;
    if (acc < 1000)
        return;
    acc = 0;
    if (g_app_state != APP_STATE_WIFI || btn_group_get_sel(&page_wifi.page_select.button) != 2)
        return;

    const char *address = page_wifi_get_real_address();
    page_3_t *p = &page_wifi.page_3;
    if (p->joining && !p->scanning) {
        const char *ssid = g_setting.wifi.ssid[WIFI_MODE_STA];
        char line[WIFI_SSID_MAX + 64], st[32];
        p->join_ms += 1000;
        char hint[64];
        page_wifi_join_hint(hint, sizeof(hint));
        bool wrong_key = strcmp(hint, "wrong password") == 0;
        if (address && g_setting.wifi.enable && g_setting.wifi.mode == WIFI_MODE_STA) {
            snprintf(line, sizeof(line), "#00FF00 %s#  %s", _lang("Connected"), address);
            p->joining = false;
        } else if (wrong_key || p->join_ms > 40000) {
            // the reason when wpa_supplicant gave one; the details go to the SD card
            snprintf(line, sizeof(line), "#FF0000 %s: %s#", _lang("Not joined"),
                     hint[0] ? hint : _lang("check the password"));
            p->joining = false;
            page_wifi_write_join_report(ssid);
        } else {
            // what wpa_supplicant is doing: scanning, associating, 4WAY_HANDSHAKE (the password is checked), COMPLETED (waiting for an address)
            char shown[40];
            page_wifi_short_name(shown, sizeof(shown), ssid, 14);
            if (hint[0])
                snprintf(line, sizeof(line), "%s... %s", _lang("Joining"), hint);
            else if (wifi_ctrl_state(st, sizeof(st)))
                snprintf(line, sizeof(line), "%s %s... %s", _lang("Joining"), shown, st);
            else
                snprintf(line, sizeof(line), "%s %s...", _lang("Joining"), shown);
        }
        if (p->join_ms % 5000 == 0 || !p->joining)
            LOGI("wifi join: '%s' %ds address=%s", ssid, (int)(p->join_ms / 1000), address ? address : "none");
        page_wifi_set_status(line);
    }
    char buf[96] = "";
    if (g_setting.wifi.enable && address && !page_wifi.page_3.stack_temp)
        snprintf(buf, sizeof(buf), "%s rtsp://%s:8554/hdzero", _lang("Live stream:"), address);
    lv_label_set_text(page_wifi.page_3.live, buf);
    if (page_wifi.page_3.count > 0)
        page_wifi_show_networks();
}

static void page_wifi_on_click_networks(int sel) {
    page_3_t *p = &page_wifi.page_3;
    if (keyboard_active()) {
        keyboard_press();
        return;
    }
    if (p->scanning)
        return;
    if (sel == 1) {
        page_wifi_scan_begin();
        return;
    }
    if (sel == 2) {
        page_wifi_update_begin();
        return;
    }
    int idx = sel - 3;
    if (idx < 0 || idx >= p->count)
        return;

    const wifi_ap_t *ap = &p->nets[idx];
    if (!ap->supported) {
        page_wifi_set_status(_lang("Company network: not supported"));
        return;
    }
    int k = wifi_known_find(&g_setting.wifi, ap->ssid);
    const char *saved = k >= 0 ? g_setting.wifi.known[k].passwd : "";
    // a network that needs a password and was remembered without one (it was taken for an open one): ask again
    if ((ap->known && (saved[0] != '\0' || !ap->secured)) || (!ap->known && !ap->secured)) {
        page_wifi_connect(ap->ssid, saved);
        return;
    }
    p->pending = *ap;
    p->entering_pw = true;
    char buf[WIFI_SSID_MAX + 32], shown[40];
    page_wifi_short_name(shown, sizeof(shown), ap->ssid, 20);
    snprintf(buf, sizeof(buf), "%s %s", _lang("Password of"), shown);
    page_wifi_set_status(buf);
    keyboard_clear_text();
    keyboard_open();
}

static void page_wifi_on_right_button_networks(bool is_short) {
    page_3_t *p = &page_wifi.page_3;
    if (keyboard_active()) {
        if (!is_short) {
            keyboard_clear_text();
            return;
        }
        char pw[WIFI_PASSWD_MAX] = {0};
        int written = keyboard_get_text(pw, sizeof(pw));
        if (written > 0 && !(wifi_passwd_valid(pw) && written >= WIFI_PASSWD_MIN)) {
            page_wifi_set_status("#FF0000 Invalid Too Short#"); // the keyboard stays: complete it
            return;
        }
        keyboard_close();
        p->entering_pw = false;
        pp_wifi.p_arr.max = page_wifi_get_current_page_max();
        if (written > 0)
            page_wifi_connect(p->pending.ssid, pw);
        else
            page_wifi_set_status("");
        return;
    }
    if (!is_short && !p->scanning) {
        // a long press on a remembered network forgets it
        int idx = pp_wifi.p_arr.cur - 3;
        if (idx >= 0 && idx < p->count) {
            int k = wifi_known_find(&g_setting.wifi, p->nets[idx].ssid);
            if (k >= 0) {
                wifi_known_forget(&g_setting.wifi, k);
                settings_wifi_known_save();
                p->nets[idx].known = false;
                char buf[WIFI_SSID_MAX + 32];
                snprintf(buf, sizeof(buf), "%s %s", _lang("Forgotten:"), p->nets[idx].ssid);
                page_wifi_set_status(buf);
                page_wifi_show_networks();
            }
        }
    }
}

/**
 * Page 1 contains basic settings.
 */
static void page_wifi_create_page_1(lv_obj_t *parent) {
    char buf[64];
    create_btn_group_item(&page_wifi.page_1.enable.button, parent, 2, _lang("Enable"), _lang("On"), _lang("Off"), "", "", 1);
    btn_group_set_sel(&page_wifi.page_1.enable.button, !g_setting.wifi.enable);

    create_btn_group_item(&page_wifi.page_1.mode.button, parent, 2, _lang("Mode"), _lang("Host"), _lang("Client"), "", "", 2);
    btn_group_set_sel(&page_wifi.page_1.mode.button, g_setting.wifi.mode);

    page_wifi.page_1.ssid.label = create_label_item(parent, "SSID", 1, 3, 1);
    page_wifi.page_1.ssid.input = create_label_item(parent, g_setting.wifi.ssid[g_setting.wifi.mode], 2, 3, 2);

    page_wifi.page_1.passwd.label = create_label_item(parent, _lang("Password"), 1, 4, 1);
    page_wifi.page_1.passwd.input = create_label_item(parent, "", 2, 4, 2);
    page_wifi.page_1.passwd.status = create_label_item(parent, "", 4, 4, 2);
    page_wifi_mask_password(page_wifi.page_1.passwd.input, strlen(g_setting.wifi.passwd[g_setting.wifi.mode]));

    page_wifi.page_1.apply_settings = create_label_item(parent, _lang("Apply Settings"), 1, 5, 3);
    snprintf(buf, sizeof(buf), "< %s", _lang("Back"));
    page_wifi.page_1.back = create_label_item(parent, buf, 1, 6, 3);

    page_wifi.page_1.note = lv_label_create(parent);
    lv_obj_set_style_text_font(page_wifi.page_1.note, UI_PAGE_LABEL_FONT, 0);
    lv_obj_set_style_text_align(page_wifi.page_1.note, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_color(page_wifi.page_1.note, lv_color_hex(TEXT_COLOR_DEFAULT), 0);
    lv_obj_set_style_pad_top(page_wifi.page_1.note, UI_PAGE_TEXT_PAD, 0);
    lv_label_set_long_mode(page_wifi.page_1.note, LV_LABEL_LONG_WRAP);
    lv_obj_set_grid_cell(page_wifi.page_1.note, LV_GRID_ALIGN_START, 1, 4, LV_GRID_ALIGN_START, 7, 2);

    page_wifi.page_1.row_count = 7;
}

/**
 * Page 2 contains network addressing settings.
 */
static void page_wifi_create_page_2(lv_obj_t *parent) {
    create_btn_group_item(&page_wifi.page_2.dhcp.button, parent, 2, "DHCP", _lang("On"), _lang("Off"), "", "", 1);
    btn_group_set_sel(&page_wifi.page_2.dhcp.button, !g_setting.wifi.dhcp);

    page_wifi.page_2.ip_addr.label = create_label_item(parent, _lang("Address"), 1, 2, 1);
    page_wifi.page_2.ip_addr.input = create_label_item(parent, g_setting.wifi.ip_addr, 2, 2, 2);
    page_wifi.page_2.ip_addr.status = create_label_item(parent, "", 4, 2, 2);
    page_wifi.page_2.netmask.label = create_label_item(parent, _lang("Netmask"), 1, 3, 1);
    page_wifi.page_2.netmask.input = create_label_item(parent, g_setting.wifi.netmask, 2, 3, 2);
    page_wifi.page_2.netmask.status = create_label_item(parent, "", 4, 3, 2);
    page_wifi.page_2.gateway.label = create_label_item(parent, _lang("Gateway"), 1, 4, 1);
    page_wifi.page_2.gateway.input = create_label_item(parent, g_setting.wifi.gateway, 2, 4, 2);
    page_wifi.page_2.gateway.status = create_label_item(parent, "", 4, 4, 2);
    page_wifi.page_2.dns.label = create_label_item(parent, "DNS", 1, 5, 1);
    page_wifi.page_2.dns.input = create_label_item(parent, g_setting.wifi.gateway, 2, 5, 2);
    page_wifi.page_2.dns.status = create_label_item(parent, "", 4, 5, 2);
    create_slider_item(&page_wifi.page_2.rf_channel.input, parent, _lang("RF Channel"), WIFI_RF_CHANNELS - 1, g_setting.wifi.rf_channel, 6);
    lv_slider_set_value(page_wifi.page_2.rf_channel.input.slider, g_setting.wifi.rf_channel - 1, LV_ANIM_OFF);
    page_wifi.page_2.apply_settings = create_label_item(parent, "Apply Settings", 1, 7, 3);

    page_wifi.page_2.row_count = 8;
}

/**
 * Page 3 lists the networks around: pick one, type its password (once: it is remembered), the goggle joins it.
 */
static void page_wifi_create_page_3(lv_obj_t *parent) {
    page_wifi.page_3.scan = create_label_item(parent, _lang("Scan networks"), 1, 1, 2);
    page_wifi.page_3.status = create_label_item(parent, "", 3, 1, 3);
    page_wifi.page_3.update = create_label_item(parent, _lang("Update from GitHub"), 1, 2, 2);
    page_wifi.page_3.update_status = create_label_item(parent, "", 3, 2, 3);
    for (int i = 0; i < NET_ROWS; i++) {
        page_wifi.page_3.name[i] = create_label_item(parent, "", 1, 3 + i, 3);
        page_wifi.page_3.info[i] = create_label_item(parent, "", 4, 3 + i, 2);
    }
    page_wifi.page_3.live = create_label_item(parent, "", 1, 8, 5);
    // texts that do not fit end with "..." instead of scrolling over the next column
    lv_label_set_long_mode(page_wifi.page_3.status, LV_LABEL_LONG_DOT);
    lv_label_set_long_mode(page_wifi.page_3.update_status, LV_LABEL_LONG_DOT);
    lv_label_set_long_mode(page_wifi.page_3.live, LV_LABEL_LONG_DOT);
    for (int i = 0; i < NET_ROWS; i++) {
        lv_label_set_long_mode(page_wifi.page_3.name[i], LV_LABEL_LONG_DOT);
        lv_label_set_long_mode(page_wifi.page_3.info[i], LV_LABEL_LONG_DOT);
    }
    page_wifi.page_3.row_count = 3 + NET_ROWS;
}

/**
 * Main allocation routine for this page.
 */
static lv_obj_t *page_wifi_create(lv_obj_t *parent, panel_arr_t *arr) {
    snprintf(INVALID_TOO_SHORT_STR, sizeof(INVALID_TOO_SHORT_STR), "#FF0000 %s#", _lang("Invalid Too Short"));
    snprintf(INVALID_FORMAT_STR, sizeof(INVALID_FORMAT_STR), "#FF0000 %s#", _lang("Invalid Format"));

    char buf[128];
    lv_obj_t *page = lv_menu_page_create(parent, NULL);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(page, UI_PAGE_VIEW_SIZE);
    lv_obj_add_style(page, &style_subpage, LV_PART_MAIN);

    lv_obj_t *section = lv_menu_section_create(page);
    lv_obj_add_style(section, &style_submenu, LV_PART_MAIN);
    lv_obj_set_size(section, UI_PAGE_VIEW_SIZE);

    snprintf(buf, sizeof(buf), "%s:", _lang("WiFi Module"));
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

    create_btn_group_item(&page_wifi.page_select.button, cont, 3, _lang("Page"), _lang("Basic"), _lang("Advanced"), _lang("Networks"), "", 0);
    page_wifi_create_page_1(cont);
    page_wifi_create_page_2(cont);
    page_wifi_create_page_3(cont);
    page_wifi_sync_settings();
    page_wifi_update_current_page(0);

    return page;
}

/**
 * Main entry routine for this page.
 */
static void page_wifi_enter() {
    app_state_push(APP_STATE_WIFI);
    keyboard_clear_text();
    page_wifi_update_current_page(0);
    page_wifi.item_select = 0;
}

/**
 * Main exit routine for this page.
 */
static void page_wifi_exit() {
    btn_group_set_sel(&page_wifi.page_select.button, 0);
    page_wifi_update_current_page(0);

    if (page_wifi.page_1.enable.dirty) {
        btn_group_toggle_sel(&page_wifi.page_1.enable.button);
    }

    if (page_wifi.page_1.mode.dirty) {
        btn_group_toggle_sel(&page_wifi.page_1.mode.button);
    }

    int mode = btn_group_get_sel(&page_wifi.page_1.mode.button);
    snprintf(page_wifi.page_1.ssid.text[mode], WIFI_SSID_MAX, "%s", g_setting.wifi.ssid[mode]);
    lv_label_set_text(page_wifi.page_1.ssid.input, page_wifi.page_1.ssid.text[mode]);
    snprintf(page_wifi.page_1.passwd.text[mode], WIFI_PASSWD_MAX, "%s", g_setting.wifi.passwd[mode]);
    page_wifi_mask_password(page_wifi.page_1.passwd.input, strlen(page_wifi.page_1.passwd.text[mode]));
    lv_label_set_text(page_wifi.page_1.passwd.status, "");

    page_wifi_dirty_flag_reset();
    page_wifi_apply_settings_reset();

    keyboard_close();
    page_wifi.page_3.entering_pw = false;
    if (!page_wifi.page_3.scanning)
        page_wifi_restore_after_scan(); // else when the scan ends (page_wifi_poll_scan)
    page_wifi.item_select = 0;
}

/**
 *  Invoked periodically.
 */
static void page_wifi_on_update(uint32_t delta_ms) {
    page_wifi_poll_scan();
    page_wifi_poll_update();
    page_wifi_refresh_networks_info(delta_ms);
}

/**
 * Main navigation routine for this page.
 */
static void page_wifi_on_roller(uint8_t key) {
    // Ignore commands until timer has expired before allowing user to proceed.
    if (page_wifi.confirm_settings == 2) {
        return;
    }

    // If a click was not previous pressed to confirm, then update is canceled.
    page_wifi.confirm_settings = 0;

    if (!page_wifi.dirty) {
        page_wifi_apply_settings_reset();
    }

    // Focused Scroll Wheel
    if (keyboard_active()) {
        keyboard_scroll(key);
    } else if (page_wifi.page_2.rf_channel.active) {
        int32_t value = lv_slider_get_value(page_wifi.page_2.rf_channel.input.slider);
        if (key == DIAL_KEY_DOWN) {
            if (value > 0) {
                value -= 1;
            }
        } else {
            if (value < WIFI_RF_CHANNELS - 1) {
                value += 1;
            }
        }
        char buf[12];
        snprintf(buf, sizeof(buf), "%d", value + 1);
        lv_label_set_text(page_wifi.page_2.rf_channel.input.label, buf);
        lv_slider_set_value(page_wifi.page_2.rf_channel.input.slider, value, LV_ANIM_OFF);
    }
}

/**
 * Common handling method of the "apply settings" buttons.
 */
static void page_wifi_handle_apply_button(lv_obj_t *apply_button) {
    uint8_t buf[256];
    if (page_wifi.confirm_settings) {
        snprintf(buf, sizeof(buf), "#FF0000 %s...#", _lang("Updating WiFi"));
        lv_label_set_text(apply_button, buf);
        page_wifi_apply_settings_timer = lv_timer_create(page_wifi_apply_settings_timer_cb, 1000, NULL);
        lv_timer_set_repeat_count(page_wifi_apply_settings_timer, 1);
        page_wifi.confirm_settings = 2;
    } else {
        snprintf(buf, sizeof(buf), "#FFFF00 %s...#", _lang("Click to confirm or Scroll to cancel"));
        lv_label_set_text(apply_button, buf);
        page_wifi.confirm_settings = 1;
    }
}

/**
 * Main input selection routine for this page.
 */
static void page_wifi_on_click(uint8_t key, int sel) {
    char buf[128];
    page_wifi.item_select = sel;

    if (sel >= 1 && btn_group_get_sel(&page_wifi.page_select.button) == 2) {
        page_wifi_on_click_networks(sel);
        pp_wifi.p_arr.max = keyboard_active() || page_wifi.page_3.scanning ? 0 : page_wifi_get_current_page_max();
        return;
    }

    switch (page_wifi.item_select) {
    case 0: // Page Toggle
        btn_group_toggle_sel(&page_wifi.page_select.button);
        page_wifi_update_current_page(btn_group_get_sel(&page_wifi.page_select.button));
        break;
    case 1:
        switch (btn_group_get_sel(&page_wifi.page_select.button)) {
        case 0: // Page Basic: Enable
            btn_group_toggle_sel(&page_wifi.page_1.enable.button);
            page_wifi.page_1.enable.dirty =
                (btn_group_get_sel(&page_wifi.page_1.enable.button) != !g_setting.wifi.enable);
            break;
        case 1: // Page Advanced: DHCP
            btn_group_toggle_sel(&page_wifi.page_2.dhcp.button);
            page_wifi.page_2.dhcp.dirty =
                (btn_group_get_sel(&page_wifi.page_2.dhcp.button) != !g_setting.wifi.dhcp);
            page_wifi_update_current_page(page_wifi.page_select.button.current);
            break;
        }
        break;
    case 2:
        switch (btn_group_get_sel(&page_wifi.page_select.button)) {
        case 0: // Page Basic: Mode
            btn_group_toggle_sel(&page_wifi.page_1.mode.button);
            int mode = btn_group_get_sel(&page_wifi.page_1.mode.button);
            lv_label_set_text(page_wifi.page_1.ssid.input, page_wifi.page_1.ssid.text[mode]);
            page_wifi_mask_password(page_wifi.page_1.passwd.input, strlen(page_wifi.page_1.passwd.text[mode]));
            page_wifi.page_1.mode.dirty =
                (btn_group_get_sel(&page_wifi.page_1.mode.button) != g_setting.wifi.mode);
            break;
        case 1: // Page Advance: Address
            if (!keyboard_active()) {
                keyboard_set_text(page_wifi.page_2.ip_addr.text);
                keyboard_open();
            } else {
                keyboard_press();
            }
            break;
        }
        break;
    case 3:
        switch (btn_group_get_sel(&page_wifi.page_select.button)) {
        case 0: // Page Basic: SSID
            if (!keyboard_active()) {
                int mode = btn_group_get_sel(&page_wifi.page_1.mode.button);
                keyboard_set_text(page_wifi.page_1.ssid.text[mode]);
                keyboard_open();
            } else {
                keyboard_press();
            }
            break;
        case 1: // Page Advance: Netmask
            if (!keyboard_active()) {
                keyboard_set_text(page_wifi.page_2.netmask.text);
                keyboard_open();
            } else {
                keyboard_press();
            }
            break;
        }
        break;
    case 4:
        switch (btn_group_get_sel(&page_wifi.page_select.button)) {
        case 0: // Page Basic: Password
            if (!keyboard_active()) {
                int mode = btn_group_get_sel(&page_wifi.page_1.mode.button);
                keyboard_set_text(page_wifi.page_1.passwd.text[mode]);
                keyboard_open();
            } else {
                keyboard_press();
            }
            break;
        case 1: // Page Advanced: Gateway
            if (!keyboard_active()) {
                keyboard_set_text(page_wifi.page_2.gateway.text);
                keyboard_open();
            } else {
                keyboard_press();
            }
            break;
        }
        break;
    case 5:
        switch (btn_group_get_sel(&page_wifi.page_select.button)) {
        case 0: // Page Basic: Apply Settings
            page_wifi_handle_apply_button(page_wifi.page_1.apply_settings);
            break;
        case 1: // Page Advanced: DNS
            if (!keyboard_active()) {
                keyboard_set_text(page_wifi.page_2.dns.text);
                keyboard_open();
            } else {
                keyboard_press();
            }
            break;
        }
        break;
    case 6:
        switch (btn_group_get_sel(&page_wifi.page_select.button)) {
        case 0: // Page Basic: Back
            submenu_exit();
            break;
        case 1: // Page Advanced: RF Channel
            if (!page_wifi.page_2.rf_channel.active) {
                page_wifi.page_2.rf_channel.active = true;
            } else {
                page_wifi.page_2.rf_channel.active = false;
                page_wifi.page_2.rf_channel.dirty =
                    lv_slider_get_value(page_wifi.page_2.rf_channel.input.slider) != g_setting.wifi.rf_channel - 1;
            }
            break;
        }
        break;
    case 7:
        switch (btn_group_get_sel(&page_wifi.page_select.button)) {
        case 1: // Page Advanced: Apply Settings
            page_wifi_handle_apply_button(page_wifi.page_2.apply_settings);
            break;
        }
        break;
    }

    // Enable/Disable panel scrolling when elements are in focus
    pp_wifi.p_arr.max =
        keyboard_active() || page_wifi.page_2.rf_channel.active
            ? 0
            : page_wifi_get_current_page_max();

    page_wifi_update_dirty_flag();
}

static void page_wifi_on_right_button(bool is_short) {
    if (btn_group_get_sel(&page_wifi.page_select.button) == 2) {
        page_wifi_on_right_button_networks(is_short);
        return;
    }
    if (is_short) {
        if (keyboard_active()) {
            switch (page_wifi.item_select) {
            case 2:
                switch (btn_group_get_sel(&page_wifi.page_select.button)) {
                case 1:
                    if (keyboard_get_text(page_wifi.page_2.ip_addr.text, WIFI_NETWORK_MAX)) {
                        lv_label_set_text(page_wifi.page_2.ip_addr.input, page_wifi.page_2.ip_addr.text);
                        if (!page_wifi_is_network_address_valid(page_wifi.page_2.ip_addr.text)) {
                            lv_label_set_text(page_wifi.page_2.ip_addr.status, INVALID_FORMAT_STR);
                        } else {
                            lv_label_set_text(page_wifi.page_2.ip_addr.status, "");
                        }
                        page_wifi.page_2.ip_addr.dirty =
                            (0 != strcmp(page_wifi.page_2.ip_addr.text, g_setting.wifi.ip_addr));
                    }
                    break;
                }
                break;
            case 3:
                switch (btn_group_get_sel(&page_wifi.page_select.button)) {
                case 0: {
                    int mode = btn_group_get_sel(&page_wifi.page_1.mode.button);
                    if (keyboard_get_text(page_wifi.page_1.ssid.text[mode], WIFI_SSID_MAX)) {
                        lv_label_set_text(page_wifi.page_1.ssid.input, page_wifi.page_1.ssid.text[mode]);
                        page_wifi.page_1.ssid.dirty =
                            (0 != strcmp(page_wifi.page_1.ssid.text[mode], g_setting.wifi.ssid[mode]));
                    }
                    break;
                }
                case 1:
                    if (keyboard_get_text(page_wifi.page_2.netmask.text, WIFI_NETWORK_MAX)) {
                        lv_label_set_text(page_wifi.page_2.netmask.input, page_wifi.page_2.netmask.text);
                        if (!page_wifi_is_network_address_valid(page_wifi.page_2.netmask.text)) {
                            lv_label_set_text(page_wifi.page_2.netmask.status, INVALID_FORMAT_STR);
                        } else {
                            lv_label_set_text(page_wifi.page_2.netmask.status, "");
                        }
                        page_wifi.page_2.netmask.dirty =
                            (0 != strcmp(page_wifi.page_2.netmask.text, g_setting.wifi.netmask));
                    }
                    break;
                }
                break;
            case 4:
                switch (btn_group_get_sel(&page_wifi.page_select.button)) {
                case 0: {
                    int mode = btn_group_get_sel(&page_wifi.page_1.mode.button);
                    int written = keyboard_get_text(page_wifi.page_1.passwd.text[mode], WIFI_PASSWD_MAX);
                    if (0 < written) {
                        page_wifi_mask_password(page_wifi.page_1.passwd.input, strlen(page_wifi.page_1.passwd.text[mode]));
                        if (written < 8) {
                            lv_label_set_text(page_wifi.page_1.passwd.status, INVALID_TOO_SHORT_STR);
                        } else {
                            lv_label_set_text(page_wifi.page_1.passwd.status, "");
                            page_wifi.page_1.passwd.dirty =
                                (0 != strcmp(page_wifi.page_1.passwd.text[mode], g_setting.wifi.passwd[mode]));
                        }
                    }
                    break;
                }
                case 1:
                    if (keyboard_get_text(page_wifi.page_2.gateway.text, WIFI_NETWORK_MAX)) {
                        lv_label_set_text(page_wifi.page_2.gateway.input, page_wifi.page_2.gateway.text);
                        if (!page_wifi_is_network_address_valid(page_wifi.page_2.gateway.text)) {
                            lv_label_set_text(page_wifi.page_2.gateway.status, INVALID_FORMAT_STR);
                        } else {
                            lv_label_set_text(page_wifi.page_2.gateway.status, "");
                        }
                        page_wifi.page_2.gateway.dirty =
                            (0 != strcmp(page_wifi.page_2.gateway.text, g_setting.wifi.gateway));
                    }
                    break;
                }
                break;
            case 5:
                switch (btn_group_get_sel(&page_wifi.page_select.button)) {
                case 1:
                    if (keyboard_get_text(page_wifi.page_2.dns.text, WIFI_NETWORK_MAX)) {
                        lv_label_set_text(page_wifi.page_2.dns.input, page_wifi.page_2.dns.text);
                        if (!page_wifi_is_network_address_valid(page_wifi.page_2.dns.text)) {
                            lv_label_set_text(page_wifi.page_2.dns.status, INVALID_FORMAT_STR);
                        } else {
                            lv_label_set_text(page_wifi.page_2.dns.status, "");
                        }
                        page_wifi.page_2.dns.dirty =
                            (0 != strcmp(page_wifi.page_2.dns.text, g_setting.wifi.dns));
                    }
                    break;
                }
                break;
            }

            // Restore panel scrolling when elements are in focus
            pp_wifi.p_arr.max = page_wifi_get_current_page_max();
            page_wifi_update_dirty_flag();
            keyboard_close();
        }
    } else {
        if (keyboard_active()) {
            keyboard_clear_text();
        }
    }
}

void page_wifi_post_bootup_action(void (*complete_callback)()) {
    page_wifi_update_settings();

    if (complete_callback != NULL) {
        page_wifi_bootup_pending = false;
        complete_callback();
    }
}

/**
 * Main Menu page data structure, notice max is set to zero
 * in order to allow us to override default user input logic.
 */
page_pack_t pp_wifi = {
    .p_arr = {
        .cur = 0,
        .max = 0,
    },
    .name = "WiFi Module",
    .create = page_wifi_create,
    .enter = page_wifi_enter,
    .exit = page_wifi_exit,
    .on_created = NULL,
    .on_update = page_wifi_on_update,
    .on_roller = page_wifi_on_roller,
    .on_click = page_wifi_on_click,
    .on_right_button = page_wifi_on_right_button,
    .post_bootup_run_priority = 100,
    .post_bootup_run_function = page_wifi_post_bootup_action,
};

/**
 * Provides the WiFi status string referenced by ui_statusbar.
 */
void page_wifi_get_statusbar_text(char *buffer, int size) {
    if (!g_setting.wifi.enable) {
        snprintf(buffer, size, "WiFi: %s", _lang("Off"));
    } else if (page_wifi_bootup_pending) {
        snprintf(buffer, size, "WiFi: %s", _lang("Pending"));
    } else {
        switch (g_setting.wifi.mode) {
        case WIFI_MODE_AP:
            snprintf(buffer, size, "WiFi: %s", g_setting.wifi.ssid[WIFI_MODE_AP]);
            break;
        case WIFI_MODE_STA:
            if (page_wifi_get_real_address()) {
                snprintf(buffer, size, "WiFi: %s", g_setting.wifi.ssid[WIFI_MODE_STA]);
            } else {
                snprintf(buffer, size, "WiFi: %s", _lang("Searching"));
            }
            break;
        }
    }
}
