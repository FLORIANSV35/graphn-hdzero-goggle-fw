CC ?= cc
CFLAGS ?= -std=gnu11 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS_CLOCK = -DHDZGOGGLE2=1 -I../../src -I../../src/core -I../../src/driver -I../../lib/lvgl -I../../lib/log/include -I../../lib/minIni/src

.PHONY: all run clean

all: test_phone_time

test_phone_time: test_phone_time.c ../../src/driver/rtc.c ../../src/driver/rtc.h
	$(CC) $(CFLAGS) $(CPPFLAGS_CLOCK) $< -o $@

run: all
	./test_phone_time
	sh test_time_cgi.sh

clean:
	rm -f test_phone_time
