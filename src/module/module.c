#include "module.h"

#if defined(HDZGOGGLE)

#include <pthread.h>
#include <stdbool.h>
#include <sys/stat.h>

#include <log/log.h>

#include "core/common.hh"
#include "core/settings.h"
#include "driver/hardware.h"
#include "ui/page_common.h"

#include "rapidfire.h"
#include "softspi.h"
#include "steadyview.h"
#include "switch.h"

static module_def_t *modules[MODULE_TYPE_COUNT] = {
    NULL, // unknown/uncontrolled
    &switch_module,
    &rapidfire_module,
    &steadyview_module,
};

static pthread_mutex_t module_mutex = PTHREAD_MUTEX_INITIALIZER;
static module_def_t *module = NULL; // the module whose bus is currently claimed

static module_def_t *configured_module(void) {
    int type = g_setting.module.type;
    return (type > 0 && type < MODULE_TYPE_COUNT) ? modules[type] : NULL;
}

// The WiFi expansion module of the bay uses the same lines as its SDIO bus.
static bool bay_is_wifi(void) {
    struct stat st;
    return g_setting.wifi.enable || stat("/sys/class/net/wlan0", &st) == 0;
}

static void open_locked(void) {
    module = configured_module();
    if (!module)
        return;
    if (bay_is_wifi()) {
        LOGW("module bay: WiFi module in use, the bay lines are not driven");
        module = NULL;
        return;
    }
    if (!softspi_init()) {
        module = NULL;
        return;
    }
    module->init();
}

static void close_locked(void) {
    if (module) {
        module->close();
        module = NULL;
    }
}

void module_init(void) {
    pthread_mutex_lock(&module_mutex);
    close_locked();
    open_locked();
    pthread_mutex_unlock(&module_mutex);
}

void module_close(void) {
    pthread_mutex_lock(&module_mutex);
    close_locked();
    pthread_mutex_unlock(&module_mutex);
}

// A module that is not powered cannot be programmed, and a Steadyview would be switched on by its
// power cycle: with "AnalogRX Power" on Auto the mode is sent when the analog source starts.
static bool bay_powered(void) {
    return getHwRevision() < HW_REV_2 || g_setting.power.power_ana == 0 || g_source_info.source == SOURCE_AV_MODULE;
}

void module_set_mode(void) {
    pthread_mutex_lock(&module_mutex);
    if (module && bay_powered())
        module->set_mode();
    pthread_mutex_unlock(&module_mutex);
}

void module_apply(void) {
    pthread_mutex_lock(&module_mutex);
    if (module)
        module->set_mode(); // channel first, then the mode
    pthread_mutex_unlock(&module_mutex);
}

void module_set_channel(int channel) {
    pthread_mutex_lock(&module_mutex);
    if (module && channel >= 1 && channel <= module->num_channels)
        module->set_channel(channel - 1);
    pthread_mutex_unlock(&module_mutex);
}

int module_num_channels(void) {
    module_def_t *m = configured_module();
    return m ? m->num_channels : 0;
}

const char *module_channel_str(int channel) {
    module_def_t *m = configured_module();
    return (m && channel >= 1 && channel <= m->num_channels) ? m->name(channel - 1) : "";
}

#else

void module_init(void) {}
void module_set_mode(void) {}
void module_apply(void) {}
void module_close(void) {}
void module_set_channel(int channel) { (void)channel; }
int module_num_channels(void) { return 0; }
const char *module_channel_str(int channel) {
    (void)channel;
    return "";
}

#endif
