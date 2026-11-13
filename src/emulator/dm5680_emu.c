// dm5680_emu.c - Emulator-only mock of the DM5680 receiver's serial link.
//
// On the goggle, two DM5680 chips talk to the app over UART. The app polls them
// (version, valid-channel, RSSI) and they answer; dm5680.c's recv threads block in
// select() on the real serial fd until a reply arrives. The desktop emulator has no
// DM5680, so uart_open() hands back a socketpair instead of a tty (see uart.c). This
// module sits on the *device* end of those socketpairs and plays the receiver: it
// reads the goggle's command frames and writes back plausible telemetry, so the app
// sees a connected receiver -- and its recv threads block on real data at 0% CPU
// rather than spinning on a dead fd.
//
// Wire format (see dm5680.c):
//   host -> device command:  0xAA 0x55 LEN CMD [payload...]   (LEN = bytes after LEN)
//   device -> host response:  0xCC 0x33 LEN CMD [data...]      (LEN = bytes after LEN)

#ifdef EMULATOR_BUILD

#include "dm5680_emu.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <unistd.h>

#include <log/log.h>

#include "driver/uart.h"
#include "core/elrs.h"
#include "driver/dm6302.h"
#include "driver/esp32.h"
#include "driver/rtc.h"

// Canned telemetry the mock reports. Values chosen to look like a healthy link.
#define EMU_RX_VER   0x0F // receiver firmware version byte
#define EMU_RSSI_0   90
#define EMU_RSSI_1   88
#define EMU_DLQ      100  // downlink quality (0..100)
#define EMU_STAT     0
// Whether the mock reports a locked HDZero channel. 0 = present but no lock, so the
// app does NOT auto-tune out of the menu on boot/scan (the FPV view still shows the
// fake video -- compositing is gated on the view, not this flag). Set to 1 to
// emulate a live signal that autoscan will lock onto and switch to video.
#define EMU_CHANNEL_VALID 0

// DM5680 UART ports (must match uart_open() calls in uart_init()).
static const int kPorts[2] = {1, 2};

typedef struct {
    int fd; // device end of the UART socketpair
    pthread_t tid;
} emu_port_t;

static emu_port_t g_ports[2];

// Test hooks (emulator only, driven by the environment):
//   HDZ_EMU_RX_SILENT_MS=N  the mock on UART1 answers nothing for the first N ms
//                           (cold-start "receiver not listening" case)
//   HDZ_EMU_FUZZ=1          also send malformed/random frames on both UARTs
//   HDZ_EMU_SEED=S          seed of the fuzzer (default 1)
//   HDZ_EMU_ESP_FUZZ=1      mock ELRS backpack on UART3: MSPv2 packets, valid and
//                           corrupt (bad size/CRC, junk, truncated). The app only
//                           opens UART3 when [elrs] enable=1 in setting.ini.
//   HDZ_EMU_ESP_TEST=mode   one targeted scenario on the backpack link / drivers, for
//                           comparing two firmware versions (valid, trunc, cycle, huge,
//                           rtc, osd1, osd2, osd3, fd, dm6302)
static uint32_t g_silent_ms = 0;
static struct timespec g_t0;

static uint32_t emu_elapsed_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((t.tv_sec - g_t0.tv_sec) * 1000 + (t.tv_nsec - g_t0.tv_nsec) / 1000000);
}

// Frame a response payload (CMD + data) as 0xCC 0x33 LEN <payload> and send it.
static void send_resp(int fd, const uint8_t *payload, uint8_t len) {
    uint8_t frame[64];
    if (len > sizeof(frame) - 3)
        return;
    frame[0] = 0xCC;
    frame[1] = 0x33;
    frame[2] = len;
    memcpy(&frame[3], payload, len);
    ssize_t rc = write(fd, frame, (size_t)len + 3);
    (void)rc;
}

// Answer one command from the goggle. Only the polling queries need a reply;
// config writes (fan speed, resets, etc.) are accepted silently, like real HW.
static void handle_cmd(int fd, uint8_t cmd) {
    switch (cmd) {
    case 0x01: { // version request
        uint8_t d[] = {0x01, EMU_RX_VER};
        send_resp(fd, d, sizeof(d));
        break;
    }
    case 0x11: { // valid-channel request -> report the channel as valid
        uint8_t d[] = {0x11, 1};
        send_resp(fd, d, sizeof(d));
        break;
    }
    case 0x12: { // RSSI request -> rssi0, rssi1, DLQ, Stat, crc(sum of the four)
        uint8_t crc = (uint8_t)(EMU_RSSI_0 + EMU_RSSI_1 + EMU_DLQ + EMU_STAT);
        uint8_t d[] = {0x12, EMU_RSSI_0, EMU_RSSI_1, EMU_DLQ, EMU_STAT, crc};
        send_resp(fd, d, sizeof(d));
        break;
    }
    case 0x14: { // VTX info -> type, ver, stat, crc(sum of the three)
        uint8_t type = 1, ver = 1, stat = 1;
        uint8_t crc = (uint8_t)(type + ver + stat);
        uint8_t d[] = {0x14, type, ver, stat, crc};
        send_resp(fd, d, sizeof(d));
        break;
    }
    default:
        break; // no reply expected
    }
}

// Read host command bytes and drive a tiny 0xAA/0x55/LEN/CMD/payload parser. The
// read() blocks until the goggle actually sends something, so an idle link costs
// no CPU -- exactly like waiting on a real UART.
static void *port_thread(void *arg) {
    emu_port_t *p = (emu_port_t *)arg;
    uint8_t buf[128];
    int state = 0;
    uint8_t remaining = 0;

    for (;;) {
        ssize_t n = read(p->fd, buf, sizeof(buf));
        if (n <= 0) {
            if (n == 0)
                break; // peer closed
            usleep(5000);
            continue;
        }
        for (ssize_t i = 0; i < n; i++) {
            uint8_t b = buf[i];
            switch (state) {
            case 0:
                if (b == 0xAA)
                    state = 1;
                break;
            case 1:
                state = (b == 0x55) ? 2 : 0;
                break;
            case 2: // LEN = number of bytes after LEN (CMD + payload)
                remaining = b;
                state = remaining ? 3 : 0;
                break;
            case 3: // CMD
                if (!(p == &g_ports[0] && emu_elapsed_ms() < g_silent_ms))
                    handle_cmd(p->fd, b);
                remaining--;
                state = remaining ? 4 : 0;
                break;
            case 4: // consume this command's payload bytes
                if (--remaining == 0)
                    state = 0;
                break;
            }
        }
    }
    return NULL;
}

// Malformed traffic: junk bytes, truncated frames, wrong lengths, OSD (0x15)
// frames with random MSP content. The app must neither crash nor hang.
static void *fuzz_thread(void *arg) {
    (void)arg;
    uint8_t frame[300];

    for (;;) {
        int port = rand() & 1;
        int fd = g_ports[port].fd;
        size_t n = 0;

        switch (rand() % 4) {
        case 0: // pure junk
            n = 1 + rand() % 64;
            for (size_t i = 0; i < n; i++)
                frame[i] = (uint8_t)rand();
            break;
        case 1: // framed, random command, random declared length vs real length
            frame[0] = 0xCC;
            frame[1] = 0x33;
            frame[2] = (uint8_t)rand();
            n = 3 + rand() % 40;
            for (size_t i = 3; i < n; i++)
                frame[i] = (uint8_t)rand();
            break;
        case 2: // OSD frame carrying a random MSP DisplayPort-looking payload
            frame[0] = 0xCC;
            frame[1] = 0x33;
            n = 4 + rand() % 120;
            frame[2] = (uint8_t)(n - 3);
            frame[3] = 0x15;
            for (size_t i = 4; i < n; i++)
                frame[i] = (rand() % 3) ? (uint8_t)rand() : "$MD<>"[rand() % 5];
            break;
        default: // truncated valid-looking RSSI / vtx frames
            frame[0] = 0xCC;
            frame[1] = 0x33;
            frame[2] = (uint8_t)(rand() % 8);
            frame[3] = (uint8_t)(0x11 + rand() % 4);
            n = 3 + rand() % 6;
            for (size_t i = 4; i < n; i++)
                frame[i] = (uint8_t)rand();
            break;
        }
        ssize_t rc = write(fd, frame, n);
        (void)rc;
        usleep(1000 + rand() % 9000);
    }
    return NULL;
}

// ---- mock ELRS backpack (UART3) ------------------------------------------------

static uint8_t msp_crc(uint8_t crc, uint8_t a) {
    crc ^= a;
    for (int i = 0; i < 8; i++)
        crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0xD5) : (uint8_t)(crc << 1);
    return crc;
}

static void *esp_fuzz_thread(void *arg) {
    static const uint16_t funcs[] = {0x0300, 0x0301, 0x0302, 0x0303, 0x0304, 0x0305, 0x0306, 0x0307,
                                     0x0308, 0x0309, 0x030A, 0x030B, 0x030D, 0x030E, 0x030F, 0x00B6,
                                     0x0381, 0x0382};
    unsigned seed = (unsigned)(uintptr_t)arg;
    int fd = -1;
    for (;;) {
        int cur = uart_emu_peer_fd(3);
        if (cur < 0) {
            usleep(200000);
            continue;
        }
        if (cur != fd) {
            fd = cur; // the backpack was power-cycled: new socketpair
            LOGI("dm5680_emu: ESP mock attached on UART3");
            usleep(300000);
        }
        uint8_t drain[256];
        while (recv(fd, drain, sizeof(drain), MSG_DONTWAIT) > 0)
            ;

        uint8_t f[160];
        size_t n = 0;
        int kind = rand_r(&seed) % 100;
        if (kind < 8) { // junk
            n = 1 + rand_r(&seed) % 40;
            for (size_t i = 0; i < n; i++)
                f[i] = (uint8_t)rand_r(&seed);
        } else {
            uint16_t fn = (rand_r(&seed) % 10 == 0) ? (uint16_t)rand_r(&seed)
                                                    : funcs[rand_r(&seed) % (sizeof(funcs) / sizeof(funcs[0]))];
            int r = rand_r(&seed) % 100;
            uint16_t size = (uint16_t)(rand_r(&seed) % 12);
            if (r < 25)
                size = (uint16_t)(rand_r(&seed) % 81); // may exceed the 64-byte buffer
            if (r > 95)
                size = 0xFFFF; // corrupt header
            if (fn == 0x00B6 && r % 2) // OSD element: random row/col/attr/string
                size = (uint16_t)(4 + rand_r(&seed) % 40);
            f[0] = '$';
            f[1] = 'X';
            f[2] = (rand_r(&seed) % 4) ? '<' : '>';
            f[3] = 0;
            f[4] = fn & 0xFF;
            f[5] = fn >> 8;
            f[6] = size & 0xFF;
            f[7] = size >> 8;
            size_t body = size > 100 ? 100 : size;
            for (size_t i = 0; i < body; i++)
                f[8 + i] = (uint8_t)rand_r(&seed);
            if (fn == 0x00B6 && body >= 4 && (r % 2 == 0))
                f[8] = (uint8_t)(rand_r(&seed) % 6); // valid-ish OSD subcommand
            uint8_t crc = 0;
            for (size_t i = 3; i < 8 + body; i++)
                crc = msp_crc(crc, f[i]);
            if (rand_r(&seed) % 10 == 0)
                crc ^= 0x5A; // bad checksum
            f[8 + body] = crc;
            n = 9 + body;
            if (rand_r(&seed) % 100 < 12) { // truncated: the rest never comes
                n = 2 + (size_t)(rand_r(&seed) % (n - 2));
                ssize_t rc = send(fd, f, n, MSG_NOSIGNAL); // peer may be closed by a power-cycle
                (void)rc;
                usleep(250000 + (rand_r(&seed) % 100000)); // longer than the packet timeout
                continue;
            }
        }
        ssize_t rc = send(fd, f, n, MSG_NOSIGNAL); // peer may be closed by a power-cycle
        (void)rc;
        usleep(1000 + rand_r(&seed) % 9000);
    }
    return NULL;
}

// ---- targeted scenarios (HDZ_EMU_ESP_TEST) --------------------------------------

static size_t t_frame(uint8_t *f, uint16_t fn, const uint8_t *pl, uint16_t size) {
    f[0] = '$'; f[1] = 'X'; f[2] = '<'; f[3] = 0;
    f[4] = fn & 0xFF; f[5] = fn >> 8; f[6] = size & 0xFF; f[7] = size >> 8;
    if (size)
        memcpy(&f[8], pl, size);
    uint8_t crc = 0;
    for (size_t i = 3; i < (size_t)8 + size; i++)
        crc = msp_crc(crc, f[i]);
    f[8 + size] = crc;
    return 9 + (size_t)size;
}

static void t_send(int fd, const uint8_t *b, size_t n) {
    ssize_t rc = send(fd, b, n, MSG_NOSIGNAL);
    (void)rc;
}

static int t_wait_peer(void) {
    int fd;
    while ((fd = uart_emu_peer_fd(3)) < 0)
        usleep(200000);
    usleep(500000);
    return fd;
}

static void t_valid_burst(int fd, int count, int gap_us) {
    uint8_t f[32];
    for (int i = 0; i < count; i++) {
        size_t n = t_frame(f, 0x0309, NULL, 0); // MSP_GET_BAT_VOLTS
        t_send(fd, f, n);
        usleep(gap_us);
    }
}

static void *esp_test_thread(void *arg) {
    const char *mode = (const char *)arg;
    uint8_t f[160], pl[100];
    int fd = t_wait_peer();
    LOGI("TEST %s: start", mode);

    if (!strcmp(mode, "valid")) {
        t_valid_burst(fd, 20, 50000);
    } else if (!strcmp(mode, "trunc") || !strcmp(mode, "cycle")) {
        t_valid_burst(fd, 3, 50000);
        memset(pl, 0x11, sizeof(pl));
        size_t n = t_frame(f, 0x0309, pl, 40); // header says 40 bytes, only 10 come
        t_send(fd, f, 8 + 10);
        if (!strcmp(mode, "cycle")) {
            usleep(20000);
            LOGI("TEST cycle: power-cycling the backpack");
            disable_esp32();
            enable_esp32();
            usleep(500000);
            fd = uart_emu_peer_fd(3);
        } else {
            usleep(1000000);
        }
        (void)n;
        LOGI("TEST %s: sending 8 valid packets", mode);
        t_valid_burst(fd, 8, 20000);
    } else if (!strcmp(mode, "huge")) {
        t_valid_burst(fd, 3, 50000);
        uint8_t h[8] = {'$', 'X', '<', 0, 0x09, 0x03, 0xFF, 0xFF}; // size 65535
        t_send(fd, h, 8);
        for (int i = 0; i < 3; i++) {
            memset(pl, 0x22, sizeof(pl));
            t_send(fd, pl, 100);
            usleep(20000);
        }
        usleep(500000);
        LOGI("TEST huge: sending 8 valid packets");
        t_valid_burst(fd, 8, 20000);
    } else if (!strcmp(mode, "rtc")) {
        uint8_t d[6] = {255, 255, 255, 255, 255, 255}; // year 2155, month 256, ...
        size_t n = t_frame(f, 0x030E, d, 6);
        t_send(fd, f, n);
        usleep(800000);
        struct rtc_date rd;
        rtc_get_clock(&rd);
        LOGI("TEST rtc: RTC now y=%u m=%u d=%u", (unsigned)rd.year, (unsigned)rd.month, (unsigned)rd.day);
        // what the Clock page does with the stored date
        LOGI("TEST rtc: days in month = %d", rtc_days_per_month(rd.year, rd.month - 1));
    } else if (!strncmp(mode, "osd", 3)) {
        uint8_t o[8] = {3, 0, 0, 0, 'A', 'B', 0, 0};
        uint16_t size = 6;
        if (!strcmp(mode, "osd1")) { o[1] = 18; o[2] = 0; }        // row = HD_VMAX
        if (!strcmp(mode, "osd2")) { o[1] = 17; o[2] = 60; }       // col past the line
        if (!strcmp(mode, "osd3")) { o[1] = 17; o[2] = 0; size = 3; } // string length underflow
        size_t n = t_frame(f, 0x00B6, o, size);
        t_send(fd, f, n);
        usleep(800000);
    } else if (!strcmp(mode, "fd")) {
        usleep(500000);
        disable_esp32();
        int f1 = open("/tmp/hdz_fdtest.bin", O_RDWR | O_CREAT | O_TRUNC, 0666);
        LOGI("TEST fd: backpack off, an unrelated file got fd %d", f1);
        msp_send_packet(0x0381, MSP_PACKET_COMMAND, 0, NULL); // MSP_GET_BP_VERSION
        off_t sz = lseek(f1, 0, SEEK_END);
        LOGI("TEST fd: the unrelated file received %ld bytes of MSP", (long)sz);
        close(f1);
    } else if (!strcmp(mode, "dm6302")) {
        LOGI("TEST dm6302: SetChannel(low band, channel 11)");
        DM6302_SetChannel(1, 10);
        LOGI("TEST dm6302: SetChannel(race band, channel 16)");
        DM6302_SetChannel(0, 15);
    }
    LOGI("TEST %s: done", mode);
    return NULL;
}

void dm5680_emu_start(void) {
    int started = 0;
    clock_gettime(CLOCK_MONOTONIC, &g_t0);
    const char *e = getenv("HDZ_EMU_RX_SILENT_MS");
    g_silent_ms = e ? (uint32_t)atoi(e) : 0;
    if (g_silent_ms)
        LOGI("dm5680_emu: UART1 stays silent for %u ms", g_silent_ms);
    for (int i = 0; i < 2; i++) {
        int fd = uart_emu_peer_fd(kPorts[i]);
        if (fd < 0)
            continue;
        g_ports[i].fd = fd;
        if (pthread_create(&g_ports[i].tid, NULL, port_thread, &g_ports[i]) == 0)
            started++;
    }
    const char *fz = getenv("HDZ_EMU_FUZZ");
    if (fz && atoi(fz) && started) {
        const char *sd = getenv("HDZ_EMU_SEED");
        srand(sd ? (unsigned)atoi(sd) : 1u);
        pthread_t t;
        if (pthread_create(&t, NULL, fuzz_thread, NULL) == 0) {
            pthread_detach(t);
            LOGI("dm5680_emu: fuzzer running");
        }
    }
    const char *et = getenv("HDZ_EMU_ESP_TEST");
    if (et && *et) {
        pthread_t t;
        if (pthread_create(&t, NULL, esp_test_thread, (void *)et) == 0)
            pthread_detach(t);
    }
    const char *ef = getenv("HDZ_EMU_ESP_FUZZ");
    if (ef && atoi(ef)) {
        const char *sd = getenv("HDZ_EMU_SEED");
        pthread_t t;
        if (pthread_create(&t, NULL, esp_fuzz_thread, (void *)(uintptr_t)(sd ? (unsigned)atoi(sd) : 1u)) == 0) {
            pthread_detach(t);
            LOGI("dm5680_emu: ESP (backpack) fuzzer running");
        }
    }
    LOGI("dm5680_emu: mock receiver attached on %d UART(s) (version, valid channel, RSSI)", started);
}

#endif // EMULATOR_BUILD
