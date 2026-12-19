#pragma once

/**
 * WiFi Client helpers: the networks the goggle remembers, the wpa_supplicant configuration that holds them,
 * and a scan of the networks around (asked to the running wpa_supplicant over its control socket: the goggle
 * has no wpa_cli or iw).
 */

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "core/settings.h"

#define WIFI_SCAN_MAX 24

typedef struct {
    char ssid[WIFI_SSID_MAX];
    int bars;         // 1 (weak) .. 4 (strong)
    bool secured;     // needs a password
    bool supported;   // false: 802.1X (company networks) or WEP, which the goggle cannot join
    bool known;       // its password is remembered
    int level;        // signal level as the driver gives it (dBm)
    char flags[64];   // the flags wpa_supplicant printed ("[WPA2-PSK-CCMP][ESS]"), kept to understand a bad guess
} wifi_ap_t;

typedef enum {
    WIFI_SCAN_IDLE = 0,
    WIFI_SCAN_RUNNING,
    WIFI_SCAN_DONE,
    WIFI_SCAN_FAILED,
} wifi_scan_state_t;

/* ---- remembered networks (g_setting.wifi.known, saved with settings_wifi_known_save) ---- */

/** Index of the network in the list, -1 if it is not remembered. */
int wifi_known_find(const wifi_t *w, const char *ssid);

/** Remembers a network (a new password replaces the old one) and puts it first; the oldest is dropped if full. */
void wifi_known_remember(wifi_t *w, const char *ssid, const char *passwd);

/** Forgets the network at this index. */
void wifi_known_forget(wifi_t *w, int index);

/** True if wpa_supplicant can be given this password (8..63 characters, or 64 hexadecimal digits; empty = open). */
bool wifi_passwd_valid(const char *passwd);

/**
 * Writes the wpa_supplicant configuration of the Client mode: every remembered network (the last used one has the
 * highest priority), then the SSID of the Client settings if it is not one of them.
 */
void wifi_write_sta_conf(FILE *fp, const wifi_t *w);

/* ---- scan ---- */

/** The directory of wpa_supplicant's control sockets (ctrl_interface of the configuration). Default for tests. */
void wifi_ctrl_set_dir(const char *dir);

/** True if wpa_supplicant answers on its control socket. */
bool wifi_ctrl_available(void);

/** Any command to wpa_supplicant's control socket (STATUS, LIST_NETWORKS...). Returns the reply length, -1 if it does not answer. */
int wifi_ctrl_query(const char *cmd, char *reply, size_t size);

/**
 * What wpa_supplicant said (its output, kept in a file) boiled down to a short reason: "wrong password", "network not
 * found", "refused by the router (N)"... or "" if nothing explains it. Exposed for the tests.
 */
void wifi_join_hint(const char *wpa_output, char *out, size_t size);

/** wpa_supplicant's state ("COMPLETED", "SCANNING", "4WAY_HANDSHAKE", "DISCONNECTED"...). False if it does not answer. */
bool wifi_ctrl_state(char *out, size_t size);

/** Milliseconds to let a scan run before reading its results (default 4000; the tests shorten it). */
void wifi_scan_set_wait_ms(int ms);

/**
 * Starts a scan in a thread. If wpa_supplicant is not running, prepare_cmd (a shell command that starts the WiFi
 * Client stack) is run first and the socket is waited for. Returns false if a scan is already running.
 */
bool wifi_scan_start(const char *prepare_cmd);

wifi_scan_state_t wifi_scan_state(void);

/** True if the last scan had to start the WiFi stack itself (the page puts WiFi back as it was when it is left). */
bool wifi_scan_started_stack(void);

/** Copies the networks found, strongest first, remembered ones before the others. Returns how many. */
int wifi_scan_results(const wifi_t *w, wifi_ap_t *out, int max);

/** Parses the text of SCAN_RESULTS (exposed for the tests). One entry per SSID, the strongest signal. */
int wifi_scan_parse(const char *text, wifi_ap_t *out, int max);

#ifdef __cplusplus
}
#endif
