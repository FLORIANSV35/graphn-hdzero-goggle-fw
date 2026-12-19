#!/bin/sh
# Register access for the debug page (debug.html): read and write the registers of the analog
# video decoder (TP2825, address 0x44) and of the video FPGA (address 0x64), on the goggle's I2C
# bus 2, while the goggle shows the live picture. The phone moves a slider, the picture changes.
#
# Off unless the file i2c_debug.txt exists in the root of the SD card (it is a way to write into
# the chips, so it is not left open to whoever joins the goggle's WiFi).
#
# Usage (two hex digits at most for reg and v):
#   /cgi-bin/i2c.cgi?op=info                     -> {"enabled":1|0,"version":N}
#   /cgi-bin/i2c.cgi?op=r&chip=tp|fpga&reg=12    -> {"v":81}                (-1 when the chip does not answer)
#   /cgi-bin/i2c.cgi?op=w&chip=tp|fpga&reg=12&v=60 -> {"v":96}              (the value read back)
#   /cgi-bin/i2c.cgi?op=dump&chip=tp|fpga        -> {"d":[256 values]}
# The tools and the flag can be overridden for testing (I2C_GET, I2C_SET, I2C_FLAG).
BUS=2
FLAG="${I2C_FLAG:-/mnt/extsd/i2c_debug.txt}"
GET="${I2C_GET:-i2cget}"
SET="${I2C_SET:-i2cset}"
# the tools are busybox applets: when the system has no link for them, use the busybox of the services package
BB=/mnt/app/services/busybox/busybox
if [ -z "$I2C_GET" ] && ! command -v i2cget > /dev/null 2>&1 && [ -x "$BB" ]; then
    i2cget() { "$BB" i2cget "$@"; }
    i2cset() { "$BB" i2cset "$@"; }
    GET=i2cget
    SET=i2cset
fi

reply() { printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n%s\n' "$1"; exit 0; }
q() { printf '%s' "$QUERY_STRING" | tr '&' '\n' | sed -n "s/^$1=//p" | head -n 1; }
hex2() { # one or two hex digits, nothing else
    case "$1" in
    '' | *[!0-9a-fA-F]* | ???*) return 1 ;;
    esac
}

enabled=0
[ -e "$FLAG" ] && enabled=1

op=$(q op)
if [ "$op" = info ]; then
    reply "{\"enabled\":$enabled,\"tp\":\"0x44\",\"fpga\":\"0x64\"}"
fi
[ "$enabled" -eq 1 ] || reply '{"error":"off","why":"create the file i2c_debug.txt in the root of the SD card"}'

case "$(q chip)" in
tp) ADDR=0x44 ;;
fpga) ADDR=0x64 ;;
*) reply '{"error":"chip"}' ;;
esac

# one register: prints its value, -1 when the read fails
rd() {
    v=$("$GET" -y "$BUS" "$ADDR" "$1" 2>/dev/null) || { echo -1; return; }
    case "$v" in
    0x[0-9a-fA-F] | 0x[0-9a-fA-F][0-9a-fA-F]) echo $((v)) ;;
    *) echo -1 ;;
    esac
}

case "$op" in
r)
    reg=$(q reg)
    hex2 "$reg" || reply '{"error":"reg"}'
    reply "{\"v\":$(rd "0x$reg")}"
    ;;
w)
    reg=$(q reg)
    val=$(q v)
    hex2 "$reg" || reply '{"error":"reg"}'
    hex2 "$val" || reply '{"error":"v"}'
    "$SET" -y "$BUS" "$ADDR" "0x$reg" "0x$val" 2>/dev/null || reply '{"error":"write"}'
    reply "{\"v\":$(rd "0x$reg")}"
    ;;
dump)
    out=""
    i=0
    while [ $i -lt 256 ]; do
        out="$out$(rd "$i"),"
        i=$((i + 1))
    done
    reply "{\"d\":[${out%,}]}"
    ;;
*)
    reply '{"error":"op"}'
    ;;
esac
