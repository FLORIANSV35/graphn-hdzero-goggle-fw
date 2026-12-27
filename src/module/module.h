#ifndef __MODULE_MODULE_H_
#define __MODULE_MODULE_H_

#ifdef __cplusplus
extern "C" {
#endif

// Control of the external analog receiver in the module bay of the Goggle 1 over the three bay
// lines (see softspi.h). Based on the analog-module-control work of Paul Kendall.
typedef enum {
    MODULE_UNKNOWN, // not controlled by the goggle (the module is tuned with its own buttons)
    MODULE_SWITCH,
    MODULE_RAPIDFIRE,
    MODULE_STEADYVIEW,
    MODULE_TYPE_COUNT,
} module_type_t;

// Claims the bay lines and sends the channel and mode to the module (boot).
void module_init(void);
// The mode setting changed (Module Bay page).
void module_set_mode(void);
// Sends the current channel and mode again, for instance after the module was powered on.
void module_apply(void);
void module_close(void);
// channel: 1-based analog channel index.
void module_set_channel(int channel);

int module_num_channels(void);
const char *module_channel_str(int channel);

#ifdef __cplusplus
}
#endif

#endif
