#include "wifi_net.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if !defined(_WIN32) && !defined(EMULATOR_BUILD)
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#define WIFI_NET_HAVE_SOCKETS 1
#endif

/* ---- remembered networks ---- */

int wifi_known_find(const wifi_t *w, const char *ssid) {
    for (int i = 0; i < w->known_count; i++)
        if (strcmp(w->known[i].ssid, ssid) == 0)
            return i;
    return -1;
}

void wifi_known_forget(wifi_t *w, int index) {
    if (index < 0 || index >= w->known_count)
        return;
    memmove(&w->known[index], &w->known[index + 1], (w->known_count - index - 1) * sizeof(w->known[0]));
    w->known_count--;
    memset(&w->known[w->known_count], 0, sizeof(w->known[0]));
}

void wifi_known_remember(wifi_t *w, const char *ssid, const char *passwd) {
    if (!ssid || !ssid[0])
        return;
    int at = wifi_known_find(w, ssid);
    if (at >= 0) {
        wifi_known_forget(w, at);
    } else if (w->known_count >= WIFI_KNOWN_MAX) {
        wifi_known_forget(w, w->known_count - 1);
    }
    memmove(&w->known[1], &w->known[0], w->known_count * sizeof(w->known[0]));
    memset(&w->known[0], 0, sizeof(w->known[0]));
    snprintf(w->known[0].ssid, sizeof(w->known[0].ssid), "%s", ssid);
    snprintf(w->known[0].passwd, sizeof(w->known[0].passwd), "%s", passwd ? passwd : "");
    w->known_count++;
}

bool wifi_passwd_valid(const char *passwd) {
    size_t n = strlen(passwd);
    if (n == 0)
        return true;
    for (size_t i = 0; i < n; i++)
        if (passwd[i] == '\n' || passwd[i] == '\r')
            return false;
    if (n >= 8 && n <= 63)
        return true;
    if (n == 64) {
        for (size_t i = 0; i < n; i++)
            if (!isxdigit((unsigned char)passwd[i]))
                return false;
        return true;
    }
    return false;
}

static void conf_network(FILE *fp, const char *ssid, const char *passwd, int priority) {
    if (!ssid[0] || !wifi_passwd_valid(passwd))
        return;
    fprintf(fp, "network={\n");
    // the SSID in hexadecimal: whatever it contains (quotes, spaces, accents) cannot break the file
    fprintf(fp, "ssid=");
    for (const unsigned char *c = (const unsigned char *)ssid; *c; c++)
        fprintf(fp, "%02x", *c);
    fprintf(fp, "\n");
    if (passwd[0] == '\0') {
        fprintf(fp, "key_mgmt=NONE\n");
    } else if (strlen(passwd) == 64) {
        fprintf(fp, "psk=%s\n", passwd);
    } else {
        fprintf(fp, "psk=\"%s\"\n", passwd);
    }
    fprintf(fp, "priority=%d\n", priority);
    fprintf(fp, "}\n");
}

void wifi_write_sta_conf(FILE *fp, const wifi_t *w) {
    fprintf(fp, "ctrl_interface=/var/log/wpa_supplicant\n");
    fprintf(fp, "update_config=1\n");
    int priority = WIFI_KNOWN_MAX + 2;
    const char *current = w->ssid[WIFI_MODE_STA];
    // the network chosen in the Client settings goes first, as the page may not have saved it in the list
    if (current[0] && wifi_known_find(w, current) < 0)
        conf_network(fp, current, w->passwd[WIFI_MODE_STA], priority--);
    for (int i = 0; i < w->known_count; i++)
        conf_network(fp, w->known[i].ssid, w->known[i].passwd, priority--);
}

/* ---- scan ---- */

#ifdef WIFI_NET_HAVE_SOCKETS

#define CTRL_DIR_DEFAULT "/var/log/wpa_supplicant"
#define CTRL_IFACE       "wlan0"

static char ctrl_dir[108] = CTRL_DIR_DEFAULT;
static int scan_wait_ms = 4000;

static pthread_mutex_t scan_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile wifi_scan_state_t scan_state = WIFI_SCAN_IDLE;
static volatile bool scan_stack_started = false;
static char scan_prepare[256];
static char scan_text[16384];

void wifi_ctrl_set_dir(const char *dir) {
    snprintf(ctrl_dir, sizeof(ctrl_dir), "%s", dir ? dir : CTRL_DIR_DEFAULT);
}

void wifi_scan_set_wait_ms(int ms) {
    scan_wait_ms = ms;
}

/** One request to wpa_supplicant's control socket. Returns the reply length, -1 on failure. */
static int ctrl_request(const char *cmd, char *reply, size_t size, int timeout_ms) {
    struct sockaddr_un srv = {.sun_family = AF_UNIX}, cli = {.sun_family = AF_UNIX};
    int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    snprintf(srv.sun_path, sizeof(srv.sun_path), "%s/%s", ctrl_dir, CTRL_IFACE);
    static int seq = 0;
    snprintf(cli.sun_path, sizeof(cli.sun_path), "/tmp/hdz_wpa_%d_%d", (int)getpid(), seq++);
    unlink(cli.sun_path);
    int n = -1;
    if (bind(fd, (struct sockaddr *)&cli, sizeof(cli)) == 0) {
        if (connect(fd, (struct sockaddr *)&srv, sizeof(srv)) == 0 && send(fd, cmd, strlen(cmd), 0) >= 0) {
            struct pollfd p = {.fd = fd, .events = POLLIN};
            if (poll(&p, 1, timeout_ms) > 0) {
                n = (int)recv(fd, reply, size - 1, 0);
                if (n >= 0)
                    reply[n] = '\0';
            }
        }
        unlink(cli.sun_path);
    }
    close(fd);
    return n;
}

int wifi_ctrl_query(const char *cmd, char *reply, size_t size) {
    return ctrl_request(cmd, reply, size, 1000);
}

bool wifi_ctrl_available(void) {
    char r[32];
    return ctrl_request("PING", r, sizeof(r), 500) > 0 && strncmp(r, "PONG", 4) == 0;
}

bool wifi_ctrl_state(char *out, size_t size) {
    char r[1024];
    out[0] = '\0';
    if (ctrl_request("STATUS", r, sizeof(r), 500) <= 0)
        return false;
    const char *k = strstr(r, "wpa_state=");
    if (!k)
        return false;
    k += strlen("wpa_state=");
    snprintf(out, size, "%.*s", (int)strcspn(k, "\r\n"), k);
    return out[0] != '\0';
}

static void *scan_thread(void *arg) {
    (void)arg;
    char reply[64];
    bool ok = false;
    scan_stack_started = false;

    if (!wifi_ctrl_available() && scan_prepare[0]) {
        scan_stack_started = true;
        int rc = system(scan_prepare);
        (void)rc;
        for (int i = 0; i < 40 && !wifi_ctrl_available(); i++) // up to 10 s for wpa_supplicant to answer
            usleep(250 * 1000);
    }

    if (wifi_ctrl_available()) {
        // "FAIL-BUSY" is a scan already running: its results are as good
        ctrl_request("SCAN", reply, sizeof(reply), 2000);
        for (int tries = 0; tries < 3 && !ok; tries++) {
            usleep(scan_wait_ms * 1000);
            static char text[sizeof(scan_text)];
            int n = ctrl_request("SCAN_RESULTS", text, sizeof(text), 2000);
            if (n <= 0)
                continue;
            // the header alone means no result yet: wait once or twice more, then take what there is
            const char *nl = strchr(text, '\n');
            if ((nl && strchr(nl + 1, '\t')) || tries == 2) {
                pthread_mutex_lock(&scan_lock);
                snprintf(scan_text, sizeof(scan_text), "%s", text);
                pthread_mutex_unlock(&scan_lock);
                ok = true;
            }
        }
    }
    scan_state = ok ? WIFI_SCAN_DONE : WIFI_SCAN_FAILED;
    return NULL;
}

bool wifi_scan_start(const char *prepare_cmd) {
    if (scan_state == WIFI_SCAN_RUNNING)
        return false;
    snprintf(scan_prepare, sizeof(scan_prepare), "%s", prepare_cmd ? prepare_cmd : "");
    scan_state = WIFI_SCAN_RUNNING;
    pthread_t t;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &attr, scan_thread, NULL) != 0)
        scan_state = WIFI_SCAN_FAILED;
    pthread_attr_destroy(&attr);
    return true;
}

wifi_scan_state_t wifi_scan_state(void) {
    return scan_state;
}

bool wifi_scan_started_stack(void) {
    return scan_stack_started;
}

#else // no sockets (emulator / Windows): there is nothing to scan

void wifi_ctrl_set_dir(const char *dir) {
    (void)dir;
}
void wifi_scan_set_wait_ms(int ms) {
    (void)ms;
}
bool wifi_ctrl_available(void) {
    return false;
}
int wifi_ctrl_query(const char *cmd, char *reply, size_t size) {
    (void)cmd;
    if (size)
        reply[0] = '\0';
    return -1;
}
bool wifi_ctrl_state(char *out, size_t size) {
    (void)size;
    out[0] = '\0';
    return false;
}
bool wifi_scan_start(const char *prepare_cmd) {
    (void)prepare_cmd;
    return false;
}
wifi_scan_state_t wifi_scan_state(void) {
    return WIFI_SCAN_FAILED;
}
bool wifi_scan_started_stack(void) {
    return false;
}
static char scan_text[1];
static int scan_lock __attribute__((unused));
#define pthread_mutex_lock(x)   ((void)0)
#define pthread_mutex_unlock(x) ((void)0)

#endif

void wifi_join_hint(const char *text, char *out, size_t size) {
    out[0] = '\0';
    if (!text || !size)
        return;
    // the last line that explains something wins: a later success or failure replaces an earlier one
    const char *best = NULL;
    const char *keys[] = {"pre-shared key may be incorrect", "WRONG_KEY", "CTRL-EVENT-ASSOC-REJECT", "CTRL-EVENT-NETWORK-NOT-FOUND",
                          "CTRL-EVENT-AUTH-REJECT", "CTRL-EVENT-CONNECTED"};
    int which = -1;
    for (int k = 0; k < 6; k++) {
        const char *p = text, *last = NULL;
        while ((p = strstr(p, keys[k])) != NULL) {
            last = p;
            p += strlen(keys[k]);
        }
        if (last && (!best || last > best)) {
            best = last;
            which = k;
        }
    }
    switch (which) {
    case 0:
    case 1:
        snprintf(out, size, "wrong password");
        break;
    case 2: {
        const char *sc = strstr(best, "status_code=");
        snprintf(out, size, "refused by the router (code %d)", sc ? atoi(sc + 12) : 0);
        break;
    }
    case 3:
        snprintf(out, size, "network not found");
        break;
    case 4:
        snprintf(out, size, "authentication refused");
        break;
    case 5:
        snprintf(out, size, "connected, waiting for an address");
        break;
    }
}

/** wpa_supplicant writes the bytes of an SSID that are not printable as \xHH, and \\ \" for the others. */
static bool unescape_ssid(const char *in, char *out, size_t size) {
    size_t o = 0;
    for (const char *c = in; *c; c++) {
        unsigned char v = (unsigned char)*c;
        if (v == '\\' && c[1]) {
            c++;
            if (*c == 'x' && isxdigit((unsigned char)c[1]) && isxdigit((unsigned char)c[2])) {
                char hex[3] = {c[1], c[2], 0};
                v = (unsigned char)strtol(hex, NULL, 16);
                c += 2;
            } else if (*c == 'n') {
                v = '\n';
            } else if (*c == 'r') {
                v = '\r';
            } else if (*c == 't') {
                v = '\t';
            } else {
                v = (unsigned char)*c;
            }
        }
        if (v < 0x20 || v == 0x7f) // a control character: not a name the user could type or see
            return false;
        if (o + 1 >= size)
            return false;
        out[o++] = (char)v;
    }
    out[o] = '\0';
    return o > 0;
}

static int bars_of(int level) {
    if (level > 0) // some drivers give a percentage
        return level >= 75 ? 4 : level >= 50 ? 3 : level >= 25 ? 2 : 1;
    return level >= -55 ? 4 : level >= -67 ? 3 : level >= -77 ? 2 : 1;
}

int wifi_scan_parse(const char *text, wifi_ap_t *out, int max) {
    int count = 0;
    int level[WIFI_SCAN_MAX];
    char line[512];
    const char *p = text;
    if (max > WIFI_SCAN_MAX)
        max = WIFI_SCAN_MAX;
    while (*p) {
        size_t n = strcspn(p, "\n");
        snprintf(line, sizeof(line), "%.*s", (int)(n < sizeof(line) - 1 ? n : sizeof(line) - 1), p);
        p += n + (p[n] ? 1 : 0);

        // bssid \t frequency \t signal level \t flags \t ssid
        char *f[5] = {0};
        char *c = line;
        int i;
        for (i = 0; i < 5; i++) {
            f[i] = c;
            char *t = (i < 4) ? strchr(c, '\t') : NULL;
            if (!t)
                break;
            *t = '\0';
            c = t + 1;
        }
        if (i < 4 || !f[4])
            continue; // the header, or a hidden network line without an SSID field
        char ssid[WIFI_SSID_MAX];
        if (!unescape_ssid(f[4], ssid, sizeof(ssid)))
            continue; // hidden (empty) or not displayable
        int lv = atoi(f[2]);

        int at = -1;
        for (int k = 0; k < count; k++)
            if (strcmp(out[k].ssid, ssid) == 0)
                at = k;
        if (at < 0) {
            if (count >= max)
                continue;
            at = count++;
            level[at] = -1000;
        }
        if (lv < level[at] && level[at] != -1000)
            continue; // another access point of the same network, weaker
        level[at] = lv;
        wifi_ap_t *ap = &out[at];
        memset(ap, 0, sizeof(*ap));
        snprintf(ap->ssid, sizeof(ap->ssid), "%s", ssid);
        ap->bars = bars_of(lv);
        ap->level = lv;
        snprintf(ap->flags, sizeof(ap->flags), "%s", f[3]);
        const char *fl = f[3];
        bool eap = strstr(fl, "EAP") != NULL;
        bool wep = strstr(fl, "WEP") != NULL && !strstr(fl, "WPA");
        ap->secured = strstr(fl, "WPA") || strstr(fl, "WEP") || strstr(fl, "SAE") || strstr(fl, "RSN");
        ap->supported = !eap && !wep;
    }

    // strongest first (a small insertion sort, the list is short): by bars, then by name
    for (int a = 1; a < count; a++) {
        wifi_ap_t cur = out[a];
        int b = a - 1;
        while (b >= 0 && out[b].bars < cur.bars) {
            out[b + 1] = out[b];
            b--;
        }
        out[b + 1] = cur;
    }
    return count;
}

int wifi_scan_results(const wifi_t *w, wifi_ap_t *out, int max) {
    static char text[sizeof(scan_text)];
    pthread_mutex_lock(&scan_lock);
    snprintf(text, sizeof(text), "%s", scan_text);
    pthread_mutex_unlock(&scan_lock);

    wifi_ap_t all[WIFI_SCAN_MAX];
    int n = wifi_scan_parse(text, all, WIFI_SCAN_MAX), k = 0;
    for (int i = 0; i < n; i++)
        all[i].known = wifi_known_find(w, all[i].ssid) >= 0;
    // the remembered networks first, then the others, each group strongest first
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n && k < max; i++)
            if ((pass == 0) == all[i].known)
                out[k++] = all[i];
    return k;
}
