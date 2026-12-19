#!/bin/sh
# Builds and runs the off-device test of core/wifi_net.c (unit checks + a scan against a fake wpa_supplicant).
cd "$(dirname "$0")" || exit 1
T=${TMPDIR:-/tmp}/hdz_wifi_test.$$
mkdir -p "$T"
cc -std=gnu11 -Wall -Wextra -Wno-unused-parameter -DHDZGOGGLE2=1 -I../../src -I../../lib/lvgl -I../../lib/log/include -I../../lib/minIni/src \
    test_wifi_net.c ../../src/core/wifi_net.c -o "$T/t" -lpthread || exit 1
python3 fake_wpa.py "$T/ctrl" &
pid=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -e "$T/ctrl/ready" ] && break; sleep 0.2; done
"$T/t" scan "$T/ctrl"; r1=$?
kill $pid 2>/dev/null
"$T/t" noscan "$T/none"; r2=$?
rm -rf "$T"
[ $r1 -eq 0 ] && [ $r2 -eq 0 ]
