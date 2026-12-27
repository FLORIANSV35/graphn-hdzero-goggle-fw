#ifndef __MODULE_SOFTSPI_H_
#define __MODULE_SOFTSPI_H_

#include <stdbool.h>

// Bit-banged 3-wire bus on the module bay of the Goggle 1 (GPIO 192/193/194, set in
// core/defines.h). The same three lines carry the SPI of a rapidFIRE, the RTC6705 bus of
// a Steadyview or the channel select of a plain switch module.
typedef enum {
    SOFTSPI_CLK,
    SOFTSPI_DAT,
    SOFTSPI_CS,
} softspi_pin_t;

typedef enum {
    SOFTSPI_OUTPUT,
    SOFTSPI_INPUT
} softspi_direction_t;

// Exports the three GPIOs. Returns false (and leaves everything released) when a line cannot be
// claimed, for instance because the WiFi expansion module owns it.
bool softspi_init(void);
void softspi_close(void);
bool softspi_is_open(void);
void softspi_set_direction(softspi_direction_t direction);
void softspi_set_pin(softspi_pin_t pin, int value);
int softspi_get_pin(softspi_pin_t pin);

#endif
