// Off-device test of core/wifi_net.c: the remembered networks, the wpa_supplicant configuration, the parsing of a
// scan and the scan itself against a fake wpa_supplicant (fake_wpa.py, started by run.sh) on a unix socket.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "core/wifi_net.h"

static int fails = 0;
#define CHECK(c)                                              \
    do {                                                      \
        if (!(c)) {                                           \
            printf("FAIL line %d: %s\n", __LINE__, #c);       \
            fails++;                                          \
        }                                                     \
    } while (0)

static wifi_t W;

static void test_known(void) {
    memset(&W, 0, sizeof(W));
    wifi_known_remember(&W, "Home", "homepass1");
    wifi_known_remember(&W, "Cafe", "");
    CHECK(W.known_count == 2);
    CHECK(strcmp(W.known[0].ssid, "Cafe") == 0);       // last used first
    wifi_known_remember(&W, "Home", "newpass99");      // known: password replaced, goes first
    CHECK(W.known_count == 2);
    CHECK(strcmp(W.known[0].ssid, "Home") == 0 && strcmp(W.known[0].passwd, "newpass99") == 0);
    CHECK(wifi_known_find(&W, "Cafe") == 1);
    CHECK(wifi_known_find(&W, "Nope") == -1);
    wifi_known_forget(&W, 0);
    CHECK(W.known_count == 1 && strcmp(W.known[0].ssid, "Cafe") == 0);
    wifi_known_forget(&W, 5);                          // out of range: nothing
    CHECK(W.known_count == 1);

    memset(&W, 0, sizeof(W));
    char name[16];
    for (int i = 0; i < WIFI_KNOWN_MAX + 3; i++) {
        snprintf(name, sizeof(name), "net%d", i);
        wifi_known_remember(&W, name, "password1");
    }
    CHECK(W.known_count == WIFI_KNOWN_MAX);             // full: the oldest are dropped
    CHECK(strcmp(W.known[0].ssid, "net10") == 0);
    CHECK(wifi_known_find(&W, "net0") == -1 && wifi_known_find(&W, "net3") >= 0);
    wifi_known_remember(&W, "", "x");                   // no name: ignored
    CHECK(W.known_count == WIFI_KNOWN_MAX);
}

static void test_passwd(void) {
    CHECK(wifi_passwd_valid(""));
    CHECK(!wifi_passwd_valid("short"));
    CHECK(wifi_passwd_valid("12345678"));
    CHECK(!wifi_passwd_valid("12345678\n}\nnetwork={"));
    char p64[65];
    memset(p64, 'a', 64); p64[64] = 0;
    CHECK(wifi_passwd_valid(p64));
    p64[3] = 'z';
    CHECK(!wifi_passwd_valid(p64));
    char p63[64];
    memset(p63, 'b', 63); p63[63] = 0;
    CHECK(wifi_passwd_valid(p63));
}

static void test_conf(void) {
    memset(&W, 0, sizeof(W));
    snprintf(W.ssid[WIFI_MODE_STA], WIFI_SSID_MAX, "Typed \"net\"");
    snprintf(W.passwd[WIFI_MODE_STA], WIFI_PASSWD_MAX, "typedpass1");
    wifi_known_remember(&W, "Open", "");
    wifi_known_remember(&W, "Home", "homepass1");
    wifi_known_remember(&W, "Bad", "short");           // refused password: not written
    FILE *f = tmpfile();
    wifi_write_sta_conf(f, &W);
    long n = ftell(f);
    rewind(f);
    char buf[4096] = {0};
    size_t got = fread(buf, 1, sizeof(buf) - 1, f);
    (void)n; (void)got;
    fclose(f);
    CHECK(strstr(buf, "ctrl_interface=/var/log/wpa_supplicant"));
    CHECK(strstr(buf, "ssid=486f6d65\n"));              // Home, in hexadecimal
    CHECK(strstr(buf, "psk=\"homepass1\""));
    CHECK(strstr(buf, "ssid=4f70656e\nkey_mgmt=NONE"));  // Open
    CHECK(!strstr(buf, "short"));
    CHECK(strstr(buf, "ssid=547970656420226e657422\n")); // the typed one, quotes and all, in hex
    CHECK(!strstr(buf, "ssid=\"Home\""));
    // order of priorities: typed (not in the list) > Home > Open
    const char *a = strstr(buf, "priority="), *b = a ? strstr(a + 1, "priority=") : NULL;
    CHECK(a && b && atoi(a + 9) > atoi(b + 9));
    // a typed network that is also remembered is written once
    snprintf(W.ssid[WIFI_MODE_STA], WIFI_SSID_MAX, "Home");
    f = tmpfile();
    wifi_write_sta_conf(f, &W);
    rewind(f);
    memset(buf, 0, sizeof(buf));
    got = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    int count = 0;
    for (char *c = buf; (c = strstr(c, "ssid=486f6d65")); c++) count++;
    CHECK(count == 1);
}

static void test_parse(void) {
    const char *text =
        "bssid / frequency / signal level / flags / ssid\n"
        "aa:aa:aa:aa:aa:01\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\tHome\n"
        "aa:aa:aa:aa:aa:02\t2437\t-80\t[WPA2-PSK-CCMP][ESS]\tHome\n"           // same SSID, weaker
        "aa:aa:aa:aa:aa:03\t2462\t-70\t[ESS]\tCafe Free\n"                        // open
        "aa:aa:aa:aa:aa:04\t2412\t-60\t[WPA2-EAP-CCMP][ESS]\tCorp\n"              // 802.1X
        "aa:aa:aa:aa:aa:05\t2412\t-40\t[WPA2-PSK-CCMP][ESS]\t\n"                  // hidden
        "aa:aa:aa:aa:aa:06\t2412\t-45\t[WEP][ESS]\tOld\n"
        "aa:aa:aa:aa:aa:07\t2412\t-65\t[WPA2-PSK-CCMP+SAE-CCMP][ESS]\tCaf\\xc3\\xa9\n"
        "aa:aa:aa:aa:aa:08\t2412\t-55\t[WPA-PSK-TKIP][ESS]\tbad\\x0aname\n"       // control char: dropped
        "garbage line without tabs\n";
    wifi_ap_t ap[WIFI_SCAN_MAX];
    int n = wifi_scan_parse(text, ap, WIFI_SCAN_MAX);
    CHECK(n == 5);
    CHECK(strcmp(ap[0].ssid, "Home") == 0 && ap[0].bars == 4 && ap[0].secured && ap[0].supported);
    int cafe = -1, corp = -1, old = -1, accent = -1;
    for (int i = 0; i < n; i++) {
        if (!strcmp(ap[i].ssid, "Cafe Free")) cafe = i;
        if (!strcmp(ap[i].ssid, "Corp")) corp = i;
        if (!strcmp(ap[i].ssid, "Old")) old = i;
        if (!strcmp(ap[i].ssid, "Caf\xc3\xa9")) accent = i;
    }
    CHECK(cafe >= 0 && !ap[cafe].secured && ap[cafe].supported);
    CHECK(corp >= 0 && ap[corp].secured && !ap[corp].supported);
    CHECK(old >= 0 && !ap[old].supported);
    CHECK(accent >= 0 && ap[accent].secured && ap[accent].supported);
    for (int i = 1; i < n; i++) CHECK(ap[i - 1].bars >= ap[i].bars);
    CHECK(wifi_scan_parse("", ap, WIFI_SCAN_MAX) == 0);
    CHECK(wifi_scan_parse("bssid / frequency / signal level / flags / ssid\n", ap, WIFI_SCAN_MAX) == 0);
    CHECK(wifi_scan_parse(text, ap, 2) == 2);                                      // output limit
}

static void test_hint(void) {
    char h[64];
    wifi_join_hint("", h, sizeof(h));
    CHECK(h[0] == '\0');
    wifi_join_hint("wlan0: WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n", h, sizeof(h));
    CHECK(strcmp(h, "wrong password") == 0);
    wifi_join_hint("wlan0: CTRL-EVENT-ASSOC-REJECT bssid=aa status_code=17\n", h, sizeof(h));
    CHECK(strcmp(h, "refused by the router (code 17)") == 0);
    wifi_join_hint("CTRL-EVENT-NETWORK-NOT-FOUND\n", h, sizeof(h));
    CHECK(strcmp(h, "network not found") == 0);
    // the last event wins: it failed, then it connected
    wifi_join_hint("pre-shared key may be incorrect\nwlan0: CTRL-EVENT-CONNECTED - Connection to aa completed\n", h, sizeof(h));
    CHECK(strcmp(h, "connected, waiting for an address") == 0);
    wifi_join_hint("CTRL-EVENT-CONNECTED\nwlan0: WPA: 4-Way Handshake failed - pre-shared key may be incorrect\n", h, sizeof(h));
    CHECK(strcmp(h, "wrong password") == 0);
}

static void test_scan(const char *dir, int expect_ok) {
    wifi_ctrl_set_dir(dir);
    wifi_scan_set_wait_ms(100);
    if (expect_ok) {
        CHECK(wifi_ctrl_available());
        char st[32];
        CHECK(wifi_ctrl_state(st, sizeof(st)) && strcmp(st, "COMPLETED") == 0);
        CHECK(wifi_scan_start(NULL));
        CHECK(!wifi_scan_start(NULL));                                            // one at a time
        for (int i = 0; i < 100 && wifi_scan_state() == WIFI_SCAN_RUNNING; i++) usleep(100 * 1000);
        CHECK(wifi_scan_state() == WIFI_SCAN_DONE);
        CHECK(!wifi_scan_started_stack());
        memset(&W, 0, sizeof(W));
        wifi_known_remember(&W, "Cafe Free", "");
        wifi_ap_t ap[8];
        int n = wifi_scan_results(&W, ap, 8);
        CHECK(n == 5);
        CHECK(strcmp(ap[0].ssid, "Cafe Free") == 0 && ap[0].known);               // remembered first
        CHECK(strcmp(ap[1].ssid, "Home") == 0 && !ap[1].known);
    } else {
        CHECK(!wifi_ctrl_available());
        char st[32] = "x";
        CHECK(!wifi_ctrl_state(st, sizeof(st)) && st[0] == '\0');
        // no wpa_supplicant: the prepare command runs (here a command that does nothing useful), the scan fails
        CHECK(wifi_scan_start("true"));
        for (int i = 0; i < 200 && wifi_scan_state() == WIFI_SCAN_RUNNING; i++) usleep(100 * 1000);
        CHECK(wifi_scan_state() == WIFI_SCAN_FAILED);
        CHECK(wifi_scan_started_stack());
    }
}

int main(int argc, char **argv) {
    test_known();
    test_passwd();
    test_conf();
    test_parse();
    test_hint();
    if (argc > 2 && !strcmp(argv[1], "scan"))
        test_scan(argv[2], 1);
    else if (argc > 2 && !strcmp(argv[1], "noscan"))
        test_scan(argv[2], 0);
    printf(fails ? "%d FAILED\n" : "all ok\n", fails);
    return fails != 0;
}
