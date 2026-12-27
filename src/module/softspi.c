#include "softspi.h"

#if defined(HDZGOGGLE)

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <log/log.h>

#include "core/defines.h"
#include "driver/gpio.h"
#include "util/filesystem.h"

static const int pin_gpio[3] = {GPIO_MODULE_CLK, GPIO_MODULE_DAT, GPIO_MODULE_CS};

static int pins_fd[3] = {-1, -1, -1};
static int dat_dir_fd = -1;

static int open_value(int gpio) {
    char buf[64];
    snprintf(buf, sizeof(buf), "/sys/class/gpio/gpio%d/value", gpio);
    return open(buf, O_RDWR);
}

static void release_gpio(int gpio) {
    char buf[64];
    snprintf(buf, sizeof(buf), "/sys/class/gpio/gpio%d/direction", gpio);
    fs_printf(buf, "in"); // unexporting alone would leave the line driven
    fs_printf("/sys/class/gpio/unexport", "%d", gpio);
}

bool softspi_is_open(void) {
    return pins_fd[SOFTSPI_CLK] >= 0 && pins_fd[SOFTSPI_DAT] >= 0 && pins_fd[SOFTSPI_CS] >= 0;
}

void softspi_close(void) {
    if (dat_dir_fd >= 0) {
        close(dat_dir_fd);
        dat_dir_fd = -1;
    }
    for (int i = 0; i < 3; i++) {
        if (pins_fd[i] >= 0) {
            close(pins_fd[i]);
            pins_fd[i] = -1;
            release_gpio(pin_gpio[i]);
        }
    }
}

bool softspi_init(void) {
    softspi_close();

    for (int i = 0; i < 3; i++) {
        gpio_open(pin_gpio[i]); // export + direction out
        pins_fd[i] = open_value(pin_gpio[i]);
        if (pins_fd[i] < 0) {
            LOGE("module bay: GPIO %d cannot be claimed", pin_gpio[i]);
            softspi_close();
            return false;
        }
    }

    char buf[64];
    snprintf(buf, sizeof(buf), "/sys/class/gpio/gpio%d/direction", GPIO_MODULE_DAT);
    dat_dir_fd = open(buf, O_WRONLY);
    return true;
}

void softspi_set_pin(softspi_pin_t pin, int value) {
    if (pins_fd[pin] < 0)
        return;
    ssize_t r = write(pins_fd[pin], value ? "1" : "0", 1);
    (void)r;
}

int softspi_get_pin(softspi_pin_t pin) {
    char buf[1] = {0};
    if (pins_fd[pin] < 0)
        return 0;
    lseek(pins_fd[pin], 0, SEEK_SET);
    ssize_t r = read(pins_fd[pin], buf, 1);
    (void)r;
    return buf[0] == '1';
}

void softspi_set_direction(softspi_direction_t direction) {
    if (dat_dir_fd < 0)
        return;
    lseek(dat_dir_fd, 0, SEEK_SET);
    ssize_t r = direction == SOFTSPI_OUTPUT ? write(dat_dir_fd, "out\n", 4) : write(dat_dir_fd, "in\n", 3);
    (void)r;
}

#endif
