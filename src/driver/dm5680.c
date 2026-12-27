#include "module/module.h"
#include "dm5680.h"

#include <assert.h>
#include <errno.h>
#include <errno.h> /* ERROR Number Definitions           */
#include <fcntl.h>
#include <fcntl.h> /* File Control Definitions           */
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/select.h> // fd_set/select (transitive via sys/types on glibc; explicit for portability)
#include <sys/types.h>
#include <termios.h>
#include <termios.h> /* POSIX Terminal Control Definitions */
#include <unistd.h>
#include <unistd.h> /* UNIX Standard Definitions 	   */

#include <log/log.h>

#include "core/app_state.h"
#include "core/common.hh"
#include "core/input_device.h"
#include "core/msp_displayport.h"
#include "core/osd.h"
#include "driver/uart.h"
#include "ui/page_common.h"

#ifdef EMULATOR_BUILD
#include "emulator/dm5680_emu.h" // mock receiver that answers on the UART socketpairs
#endif

/////////////////////////////////////////////////////////////////////
// global
rx_status_t rx_status[2]; // global, 0=UART1 from Right DM5680, 1=UART2 from Left DM5680,
atomic_int g_osd_update_cnt = 0;

// local
uint8_t uart_buffer[2][256];
uint8_t uart_rptr[2], uart_wptr[2];
int fd_dm5680l = 0, fd_dm5680r = 0;
pthread_mutex_t cmd_to5680_mutex;
static struct timeval short_click_timeout;
struct timeval *wait_timeout = NULL;

// payload_ptr is a uint8_t, so 256 keeps every index in bounds
#define UART_PAYLOAD_SIZE 256

uint8_t uart_parse_core(uint8_t *buff, uint8_t *rptr, uint8_t *wptr, uint8_t *state, uint8_t *len, uint8_t *payload, uint8_t *payload_ptr) {
    uint8_t pkt_cnt = 0;
    while (*rptr != *wptr) {
        switch (*state) {
        case 0: //
            if (buff[*rptr] == 0xCC)
                *state = 1;
            break;

        case 1:
            if (buff[*rptr] == 0x33)
                *state = 2;
            else
                *state = 0;
            break;

        case 2:
            *len = buff[*rptr];
            // A packet is LEN + LEN bytes in payload[] (UART_PAYLOAD_SIZE). A zero
            // LEN (it would count down to 255) or one that does not fit is line
            // noise: drop it and wait for the next header.
            if (*len == 0 || *payload_ptr + *len + 1 > UART_PAYLOAD_SIZE) {
                *state = 0;
                break;
            }
            payload[*payload_ptr] = *len;
            (*payload_ptr)++;
            *state = 3;
            break;

        case 3:
            payload[*payload_ptr] = buff[*rptr];
            (*payload_ptr)++;

            (*len)--;
            if (*len == 0) {
                *state = 0;
                pkt_cnt++;
            }
            break;
        }
        (*rptr)++;
    }
    return pkt_cnt;
}

// ptr[0] is LEN (CMD + data bytes) and ptr[1] the CMD. The handlers read fixed
// offsets, so a packet shorter than its command needs (line noise) must not
// reach them: they would read past the end of the packet, even of payload[].
static bool uart_pkt_complete(const uint8_t *ptr) {
    uint8_t need = 0;
    switch (ptr[1]) {
    case 0x01: // ver
    case 0x11: // valid channel
    case 0x19: // reg value
    case 0x20: // right button
        need = 2;
        break;
    case 0x12: // rssi0 rssi1 DLQ Stat crc
        need = 6;
        break;
    case 0x14: // vtx_type vtx_ver vtx_stat crc
        need = 5;
        break;
    }
    return ptr[0] >= need;
}

// Reply tracking per DM5680 (index = rx_status index). Commands to the DM5680s
// are fire-and-forget, so this is the only evidence that a chip is listening.
static _Atomic uint32_t rx_reply_cnt[2];
static _Atomic uint32_t rx_reply_ms[2]; // CLOCK_MONOTONIC ms of the last parsed packet

static uint32_t mono_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

void uart_parse(uint8_t sel, uint8_t *state, uint8_t *len, uint8_t *payload, uint8_t *payload_ptr) {
    uint8_t *uart_buf = sel ? uart_buffer[1] : uart_buffer[0];
    uint8_t *uart_buf_rptr = sel ? &uart_rptr[1] : &uart_rptr[0];
    uint8_t *uart_buf_wptr = sel ? &uart_wptr[1] : &uart_wptr[0];

    uint8_t *ptr;
    uint8_t i, pkt_cnt;

    pkt_cnt = uart_parse_core(uart_buf, uart_buf_rptr, uart_buf_wptr, state, len, payload, payload_ptr);
    ptr = payload;
    while (pkt_cnt--) {
        rx_reply_cnt[sel ? 1 : 0]++;
        rx_reply_ms[sel ? 1 : 0] = mono_ms();
        // LOGI("UART%d:Cmd=%x,len=%x,Value=%x",sel+1,ptr[1],ptr[0],ptr[2]);
        switch (uart_pkt_complete(ptr) ? ptr[1] : -1) {
        case 0x01: // Ver
            DM5680_get_ver(sel, ptr);
            break;

        case 0x11: // Valid_channel
            DM5680_get_vldflg(sel, ptr);
            break;

        case 0x12: // rssi0 rssi1 DLQ Stat crc
            DM5680_get_rssi(sel, ptr);
            break;

        case 0x14: // vtx_type vtx_ver vtx_stat crc
            DM5680_get_vtxinfo(sel, ptr);
            break;

        case 0x15:      // osd_data....... crc
            if (!sel) { // Update OSD from UART1 only sel: 1=from left, 0= from right
                DM5680_OSD_parse(&ptr[2], ptr[0] - 1);
                g_osd_update_cnt = 0;
            }
            break;

        case 0x20: // right_btn
            if (sel) {
                g_key = RIGHT_KEY_CLICK + (ptr[2] & 1);
                LOGI("btn:%x", ptr[2]); // 0=short,1=long
                if (ptr[2]) {
                    rbtn_click(RIGHT_LONG_PRESS);
                } else if (wait_timeout != NULL) {
                    wait_timeout = NULL;
                    rbtn_click(RIGHT_DOUBLE_CLICK);
                } else {
                    wait_timeout = &short_click_timeout;
                    wait_timeout->tv_usec = 250000;
                }
            }
            break;

        case 0x19: // Read DM5680 reg
            DM5680_get_regval(sel, ptr);
            break;

        default:
            LOGE("UART%d bad command", sel + 1);
            break;
        }
        (*payload_ptr) -= (ptr[0] + 1);
        ptr += (ptr[0] + 1);
    }

    for (i = 0; i < (*payload_ptr); i++)
        payload[i] = (*ptr++);

    // LOGI("(UART%d:%d %d %d)",sel+1,*uart_buf_rptr,*uart_buf_wptr,*payload_ptr);
}

static void *pthread_recv_dm5680l(void *arg) {
    int i, len = 0;

    uint8_t buffer[128];
    fd_set rd;

    uint8_t state, len8, payload_ptr, payload[UART_PAYLOAD_SIZE];

    // Init UART buffers
    uart_rptr[0] = 0;
    uart_wptr[0] = 0;
    state = len8 = payload_ptr = 0;

    for (;;) {
        FD_ZERO(&rd);
        FD_SET(fd_dm5680l, &rd);
        while (FD_ISSET(fd_dm5680l, &rd)) {
            if (select(fd_dm5680l + 1, &rd, NULL, NULL, NULL) < 0)
                LOGE("UART1:select error!");
            else {
                len = uart_read(fd_dm5680l, buffer, 128);
                // if(len) LOGI("(UART1-%d)",len);
                for (i = 0; i < len; i++) {
                    uart_buffer[0][uart_wptr[0]] = buffer[i];
                    uart_wptr[0]++;

                    if (uart_wptr[0] == uart_rptr[0])
                        LOGW("UART1 fifo full!");
                }
                if (len)
                    uart_parse(0, &state, &len8, payload, &payload_ptr);
            }
        }
    }

    return NULL;
}

static void *pthread_recv_dm5680r(void *arg) {
    int i, len = 0;

    uint8_t buffer[128];
    fd_set rd;

    uint8_t state, len8, payload_ptr, payload[UART_PAYLOAD_SIZE];

    // Init UART buffers
    uart_rptr[1] = 0;
    uart_wptr[1] = 0;
    state = len8 = payload_ptr = 0;

    for (;;) {
        FD_ZERO(&rd);
        FD_SET(fd_dm5680r, &rd);
        int fds = select(fd_dm5680r + 1, &rd, NULL, NULL, wait_timeout);
        if (fds < 0)
            LOGE("UART2:select error!");
        else if (fds == 0) {
            // Short click timeout
            wait_timeout = NULL;
            rbtn_click(RIGHT_CLICK);
        } else {
            len = uart_read(fd_dm5680r, buffer, 128);
            // if(len) LOGI("(UART2-%d)",len);
            for (i = 0; i < len; i++) {
                uart_buffer[1][uart_wptr[1]] = buffer[i];
                uart_wptr[1]++;

                if (uart_wptr[1] == uart_rptr[1])
                    LOGW("UART2 fifo full!");
            }
            if (len)
                uart_parse(1, &state, &len8, payload, &payload_ptr);
        }
    }

    return NULL;
}

int uart_init() {
    static bool is_inited = false;
    pthread_t tid_l, tid_r;

    if (is_inited)
        return 0;

    fd_dm5680r = uart_open(1);
    fd_dm5680l = uart_open(2);

#ifdef EMULATOR_BUILD
    // Emulator: stand up the mock receiver on the UART peer ends before the recv
    // threads start, so their first blocking select() has a device to answer. On the
    // Windows emulator uart_emu_peer_fd() returns -1, so this attaches nothing.
    dm5680_emu_start();
#endif

#if !defined(_WIN32)
    // These recv threads block in select() on the UART fd -- real serial on the
    // goggle, a socketpair under the POSIX emulator -- so select() sleeps until data
    // arrives (no busy-spin). The Windows emulator has no selectable UART fd (its
    // compat select() is a stub), so its recv threads stay off.
    pthread_create(&tid_l, NULL, pthread_recv_dm5680l, NULL);
    pthread_create(&tid_r, NULL, pthread_recv_dm5680r, NULL);
#else
    (void)tid_l, (void)tid_r;
#endif

    pthread_mutex_init(&cmd_to5680_mutex, NULL);

    is_inited = true;
    return 0;
}

void UART1_TX(uint8_t d) {
    uart_write_byte(fd_dm5680r, d);
}

void UART2_TX(uint8_t d) {
    uart_write_byte(fd_dm5680l, d);
}

//////////////////////////////
// sel=0/URART1/Right,
// sel=1/URART2/Left
void Cmd_to_DM5680(uint8_t sel, uint8_t *cmd, uint8_t cmd_len) {
    uint8_t i;
    pthread_mutex_lock(&cmd_to5680_mutex);

    for (i = 0; i < cmd_len; i++) {
        if (sel == 0)
            UART1_TX(cmd[i]);
        else
            UART2_TX(cmd[i]);
    }

    pthread_mutex_unlock(&cmd_to5680_mutex);
}

void DM5680_req_ver() {
    uint8_t Cmd[4] = {0xAA, 0x55, 0x01, 0x1};
    Cmd_to_DM5680(0, Cmd, 4);
    Cmd_to_DM5680(1, Cmd, 4);
}

void DM5680_get_ver(uint8_t sel, uint8_t *payload) {
    rx_status_t *rx_status_ptr = sel ? (&rx_status[1]) : (&rx_status[0]);
    rx_status_ptr->rx_ver = payload[2];
}

uint32_t DM5680_reply_count(uint8_t sel) {
    return rx_reply_cnt[sel ? 1 : 0];
}

// ms since the last packet from this DM5680, UINT32_MAX if none since boot
uint32_t DM5680_reply_age_ms(uint8_t sel) {
    if (rx_reply_cnt[sel ? 1 : 0] == 0)
        return UINT32_MAX;
    return mono_ms() - rx_reply_ms[sel ? 1 : 0];
}

// Ask both DM5680s for their version until each has answered since the call
// (resending every 250 ms), or timeout_ms elapsed. Never blocks longer.
bool DM5680_wait_ready(uint32_t timeout_ms) {
    uint32_t base[2] = {DM5680_reply_count(0), DM5680_reply_count(1)};
    uint32_t t0 = mono_ms();
    uint32_t last_tx = 0;
    bool first = true;

    for (;;) {
        bool ok0 = DM5680_reply_count(0) != base[0];
        bool ok1 = DM5680_reply_count(1) != base[1];
        uint32_t el = mono_ms() - t0;
        if (ok0 && ok1) {
            LOGI("DM5680 ready after %u ms", el);
            return true;
        }
        if (el >= timeout_ms) {
            LOGE("DM5680 not ready after %u ms (UART1 %s, UART2 %s)", el, ok0 ? "ok" : "SILENT", ok1 ? "ok" : "SILENT");
            return false;
        }
        if (first || el - last_tx >= 250) {
            DM5680_req_ver();
            last_tx = el;
            first = false;
        }
        usleep(10000);
    }
}

void DM5680_log_health(const char *tag) {
    for (int i = 0; i < 2; i++) {
        uint32_t age = DM5680_reply_age_ms(i);
        LOGI("RXHEALTH %s UART%d: ver=%x valid=%d rssi=%d/%d dlq=%d stat=%x replies=%u age=%d ms",
             tag, i + 1, rx_status[i].rx_ver, rx_status[i].rx_valid,
             rx_status[i].rx_rssi[0], rx_status[i].rx_rssi[1],
             rx_status[i].rx_DLQ, rx_status[i].rx_Stat,
             DM5680_reply_count(i), age == UINT32_MAX ? -1 : (int)age);
    }
}

void DM5680_SetFanSpeed(uint8_t sel, uint8_t speed) {
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x2, 0x00};
    Cmd[4] = speed;

    Cmd_to_DM5680(sel, Cmd, 5);
}

void DM5680_Beep(uint8_t on) // 1=sound,0=off
{
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x3, 0x00};
    Cmd[4] = on;

    Cmd_to_DM5680(0, Cmd, 5); // Fix me, ntant
}

void DM5680_ResetRF(uint8_t on) // Reset DM6302, 0=reset
{
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x4, 0x00};
    Cmd[4] = on;

    Cmd_to_DM5680(0, Cmd, 5);
    Cmd_to_DM5680(1, Cmd, 5);
}

void DM5680_ResetHDMI_TX(uint8_t on) // Reset HDMI_TX,0=reset
{
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x5, 0x00};
    Cmd[4] = on;

    Cmd_to_DM5680(0, Cmd, 5);
}

void DM5680_ResetHDMI_RX(uint8_t on) // Reset HDMI_RX,0=reset
{
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x5, 0x00};
    Cmd[4] = on;

    Cmd_to_DM5680(1, Cmd, 5);
}

static void external_analog_power_cmd(uint8_t on) {
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x6, 0x00};
	      // Note Cmd[4] = 0 means power on for external analog module
	Cmd[4] = !on;
       // LOGI("DM5680_ExternalAnalog_Power %d", on);
    Cmd_to_DM5680(1, Cmd, 5);
}

// The expansion bay power.  The argument as its callers use it: 0 switches the bay on, 1 off
// (Analog_Module_Power(): "power state 0 = expansion module ON, 1 = OFF"; sleep_mode.c: 1).
// Every command is reported to the module bay (src/module/module.c): its pins are released while
// the bay is off and set up again MODULE_BOOT_MS after it came on.  bay_power_lock keeps the
// commands and SteadyView's power cycle (DM5680_ExternalAnalog_PowerCycle()) apart.
static pthread_mutex_t bay_power_lock = PTHREAD_MUTEX_INITIALIZER;
static int bay_power_on = -1; // after the last command: 1 on, 0 off, -1 none yet

void DM5680_ExternalAnalog_Power(uint8_t on) {
    pthread_mutex_lock(&bay_power_lock);
    external_analog_power_cmd(on);
    bay_power_on = on == 0;
    module_power_changed(bay_power_on);
    pthread_mutex_unlock(&bay_power_lock);
}

bool DM5680_ExternalAnalog_PowerCycle(void (*while_off)(void)) {
    bool done = false;
    pthread_mutex_lock(&bay_power_lock);
    if (bay_power_on == 1) {
        external_analog_power_cmd(1); // off
        usleep(70000);
        if (while_off)
            while_off();
        usleep(50);
        external_analog_power_cmd(0); // on again (not reported: the module bay asked for it)
        done = true;
    }
    pthread_mutex_unlock(&bay_power_lock);
    return done;
}
void DM5680_InternalAnalog_Power(uint8_t on) {
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x7, 0x00};
    // Note Cmd[4] = 0 means power on for internal analog module
    Cmd[4] = !on;
    // LOGI("DM5680_InternalAnalog_Power %d", on);
    Cmd_to_DM5680(1, Cmd, 5);
}

void DM5680_SetBB(uint8_t on) // Reset DM5680, 0 =reset
{
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x10, 0x00};
    Cmd[4] = on;

    Cmd_to_DM5680(0, Cmd, 5);
    Cmd_to_DM5680(1, Cmd, 5);
}

void DM5680_SetFPS(uint8_t fps) {
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x17, 0x00};
    Cmd[4] = fps;
    Cmd_to_DM5680(0, Cmd, 5);
    Cmd_to_DM5680(1, Cmd, 5);
}

void DM5680_req_rssi() {
    uint8_t Cmd[4] = {0xAA, 0x55, 0x01, 0x12};
    Cmd_to_DM5680(0, Cmd, 4);
    Cmd_to_DM5680(1, Cmd, 4);
}

void DM5680_WriteReg(uint8_t page, uint8_t addr, uint8_t wdat) {
    uint8_t Cmd[7] = {0xAA, 0x55, 0x04, 0x18, 0x00, 0x00, 0x00};
    Cmd[4] = page;
    Cmd[5] = addr;
    Cmd[6] = wdat;
    Cmd_to_DM5680(0, Cmd, 7);
    Cmd_to_DM5680(1, Cmd, 7);
}

void DM5680_ReadReg(uint8_t page, uint8_t addr) {
    uint8_t Cmd[6] = {0xAA, 0x55, 0x03, 0x19, 0x00, 0x00};
    Cmd[4] = page;
    Cmd[5] = addr;
    Cmd_to_DM5680(0, Cmd, 6);
    Cmd_to_DM5680(1, Cmd, 6);
}

void DM5680_SetBR(uint8_t d) // 0=27; 1=17
{
    uint8_t Cmd[5] = {0xAA, 0x55, 0x02, 0x1A, 0x00};
    Cmd[4] = d;
    Cmd_to_DM5680(0, Cmd, 5);
    Cmd_to_DM5680(1, Cmd, 5);
}

void filter_rssi(uint8_t *out, uint8_t in, uint8_t *buf) {
    uint8_t i, min;
    min = in;
    for (i = 0; i < 9; i++) {
        buf[i] = buf[i + 1];
        if (buf[i + 1] < min)
            min = buf[i + 1];
    }
    buf[9] = in;
    *out = min;
}

void DM5680_get_rssi(uint8_t sel, uint8_t *payload) {
    uint8_t crc;
    static uint8_t avg_buf[40];
    rx_status_t *rx_status_ptr = sel ? &rx_status[1] : &rx_status[0];

    crc = payload[2] + payload[3] + payload[4] + payload[5];
    if (crc == payload[6]) {
        filter_rssi(&rx_status_ptr->rx_rssi[0], payload[2], &avg_buf[sel * 20]);
        filter_rssi(&rx_status_ptr->rx_rssi[1], payload[3], &avg_buf[sel * 20 + 10]);
        rx_status_ptr->rx_DLQ = payload[4];
        rx_status_ptr->rx_Stat = payload[5];
#if 0
		LOGI("(RSSI %x %x %x %x)",	rx_status[0].rx_rssi[0],
										rx_status[0].rx_rssi[1],
										rx_status[1].rx_rssi[0],
										rx_status[1].rx_rssi[1]);
#endif
    } else {
        perror("GetRssi: CRC Error\n");
    }
}

void DM5680_req_vtxinfo(uint8_t sel) {
    uint8_t Cmd[4] = {0xAA, 0x55, 0x01, 0x14};
    Cmd_to_DM5680(sel, Cmd, 4);
}

void DM5680_get_vtxinfo(uint8_t sel, uint8_t *payload) {
    rx_status_t *rx_status_ptr = sel ? &rx_status[1] : &rx_status[0];
    uint8_t crc = payload[2] + payload[3] + payload[4];
    if (crc == payload[5]) {
        rx_status_ptr->rx_vtx_type = payload[2];
        rx_status_ptr->rx_vtx_ver = payload[3];
        rx_status_ptr->rx_vtx_stat = payload[4];
    } else {
        perror("GetVTXinfo: CRC Error\n");
    }
}

void DM5680_req_vldflg() {
    uint8_t Cmd[4] = {0xAA, 0x55, 0x01, 0x11};
    Cmd_to_DM5680(0, Cmd, 4);
    Cmd_to_DM5680(1, Cmd, 4);
}

void DM5680_clear_vldflg() {
    rx_status[0].rx_valid = 0;
    rx_status[1].rx_valid = 0;
}

void DM5680_get_vldflg(uint8_t sel, uint8_t *payload) {
    rx_status_t *rx_status_ptr = sel ? &rx_status[1] : &rx_status[0];
    rx_status_ptr->rx_valid = payload[2];
}

void DM5680_get_regval(uint8_t sel, uint8_t *payload) {
    rx_status_t *rx_status_ptr = sel ? &rx_status[1] : &rx_status[0];
    rx_status_ptr->rx_regval = payload[2];
}

void DM5680_OSD_parse(uint8_t *buf, uint8_t len) {
    if (g_app_state != APP_STATE_VIDEO)
        return;

    recive_one_frame(buf, len);
    lqStatistics();
}
