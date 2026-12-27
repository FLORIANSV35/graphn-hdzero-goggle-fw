# Host-side tests for the module bay code (plain gcc, not part of the firmware build).
#   make -C utilities/module_bay_test test
# From juricabi/hdzero-goggle-juricabi, without SteadyView X.

CC ?= gcc
ROOT = ../..
SRC = $(ROOT)/src/module
OUT ?= /tmp/module_bay_test

CFLAGS_T = -O1 -g -std=gnu99 -DEMULATOR_BUILD -DHDZGOGGLE2=1 -DMODULE_BAY_HOST_TEST -D_GNU_SOURCE \
	-I$(ROOT)/src -I$(ROOT)/src/core -I$(ROOT)/lib/log/include -I$(ROOT)/lib/lvgl -I$(ROOT)/lib/minIni/src
WARN = -Wall -Wextra -Werror -Wno-unused-parameter -Wno-missing-field-initializers
TYPES_SRC = $(SRC)/module.c $(SRC)/switch.c $(SRC)/rapidfire.c $(SRC)/steadyview.c $(SRC)/module_def.c

all: $(OUT)/test_softspi $(OUT)/test_module_worker $(OUT)/test_module_types

# the real softspi.c, built as for the goggle, against a stand-in for /sys/class/gpio
$(OUT)/test_softspi: test_softspi.c $(SRC)/softspi.c $(SRC)/softspi.h
	mkdir -p $(OUT)
	$(CC) $(filter-out -DEMULATOR_BUILD,$(CFLAGS_T)) -DSOFTSPI_GPIO_SYSFS='"$(OUT)/sysfs_gpio"' $(WARN) \
		-Wno-unused-result -o $@ test_softspi.c $(SRC)/softspi.c $(ROOT)/src/util/filesystem.c

$(OUT)/test_module_worker: test_module_worker.c $(SRC)/module.c $(SRC)/module.h
	mkdir -p $(OUT)
	$(CC) $(CFLAGS_T) -DSDIO_RECHECK_MS=500 -DMODULE_C='"$(SRC)/module.c"' $(WARN) -o $@ test_module_worker.c -lpthread

$(OUT)/test_module_types: test_module_types.c $(TYPES_SRC) $(SRC)/module.h
	mkdir -p $(OUT)
	$(CC) $(CFLAGS_T) $(WARN) -o $@ test_module_types.c $(TYPES_SRC) -lpthread

test: all
	$(OUT)/test_softspi
	$(OUT)/test_module_worker
	MODULE_TEST_BATCH1=1 $(OUT)/test_module_worker
	$(OUT)/test_module_types

clean:
	rm -rf $(OUT)

.PHONY: all test clean
