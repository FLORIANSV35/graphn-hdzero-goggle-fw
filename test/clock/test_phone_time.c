// The clock set from a phone (rtc_apply_phone_time): date conversion, and the
// requests that must be ignored. The hardware clock and the logger are faked.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <utime.h>

#include "../../src/driver/rtc.c"

setting_t g_setting;
static struct rtc_date hw = {2026, 1, 1, 0, 0, 0};
static int writes;

void rtc_hw_read(struct rtc_date *rd) { *rd = hw; }
int rtc_hw_write(const struct rtc_date *rd) {
    hw = *rd;
    writes++;
    return 1;
}
void rtc_hw_log_devices(void) {}
int ini_putl(const char *s, const char *k, long v, const char *f) { return 1; }
int log_printf(const char *file, const char *func, int line, const int level, const char *fmt, ...) { return 0; }

#define REQ "/tmp/test_phone_time.req"

static void request(const char *text, long age) {
    FILE *f = fopen(REQ, "w");
    assert(f);
    fputs(text, f);
    fclose(f);
    struct utimbuf t = {time(NULL) - age, time(NULL) - age};
    assert(utime(REQ, &t) == 0);
}

int main(void) {
    // 1796223540 = 2026-12-02 14:59:00 (checked with `date -u -d @1796223540`)
    request("1796223540\n", 0);
    assert(rtc_apply_phone_time(REQ) == 1);
    assert(writes == 1 && hw.year == 2026 && hw.month == 12 && hw.day == 2);
    assert(hw.hour == 14 && hw.min == 59 && hw.sec <= 2);
    assert(access(REQ, F_OK) != 0); // consumed

    // leap day, and the seconds spent waiting are added
    request("1835395200\n", 10); // 2028-02-29 00:00:00
    assert(rtc_apply_phone_time(REQ) == 1);
    assert(hw.year == 2028 && hw.month == 2 && hw.day == 29 && hw.hour == 0 && hw.sec >= 10);

    int const done = writes;
    assert(rtc_apply_phone_time(REQ) == 0); // no request
    const char *bad[] = {"", "abc\n", "0\n", "-5\n", "1000000000\n", "9999999999\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        request(bad[i], 0);
        assert(rtc_apply_phone_time(REQ) == 0);
        assert(access(REQ, F_OK) != 0);
    }
    request("1796223540\n", 120); // left over from an earlier share
    assert(rtc_apply_phone_time(REQ) == 0);
    assert(writes == done);
    puts("phone time: all checks passed");
    return 0;
}
