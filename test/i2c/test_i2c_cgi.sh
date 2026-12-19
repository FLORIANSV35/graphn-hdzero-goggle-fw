#!/bin/sh
# Test of i2c.cgi (the register access of the debug page) with stand-in i2cget / i2cset.
# Usage: sh test_i2c_cgi.sh        (from this folder)
cd "$(dirname "$0")" || exit 1
HERE=$(pwd)
CGI="$HERE/../../mkapp/app/portal/www/cgi-bin/i2c.cgi"
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
export FAKE_I2C_DIR="$T/chips" I2C_GET="$HERE/fake_i2cget" I2C_SET="$HERE/fake_i2cset" I2C_FLAG="$T/flag"
chmod +x "$HERE/fake_i2cget" "$HERE/fake_i2cset"
fail=0
call() { QUERY_STRING="$1" sh "$CGI" | sed '1,3d'; }
check() { # name query expected-body
    got=$(call "$2")
    if [ "$got" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: $2 -> $got (wanted $3)"; fail=1; fi
}

check "off: info" "op=info" '{"enabled":0,"tp":"0x44","fpga":"0x64"}'
check "off: no read" "op=r&chip=tp&reg=12" '{"error":"off","why":"create the file i2c_debug.txt in the root of the SD card"}'
check "off: no write" "op=w&chip=tp&reg=12&v=55" '{"error":"off","why":"create the file i2c_debug.txt in the root of the SD card"}'
[ ! -e "$FAKE_I2C_DIR/0x44/18" ] && echo "ok   off: nothing written" || { echo "FAIL off: a register was written"; fail=1; }

: > "$I2C_FLAG"
check "on: info" "op=info" '{"enabled":1,"tp":"0x44","fpga":"0x64"}'
check "write tp" "op=w&chip=tp&reg=12&v=55" '{"v":85}'
check "read tp" "op=r&chip=tp&reg=12" '{"v":85}'
check "write fpga" "op=w&chip=fpga&reg=8E&v=ff" '{"v":255}'
check "chips are separate" "op=r&chip=tp&reg=8E" '{"v":0}'
check "one hex digit" "op=w&chip=tp&reg=a&v=7" '{"v":7}'
check "upper case" "op=r&chip=fpga&reg=8e" '{"v":255}'
check "extra parameters first" "x=1&op=r&chip=tp&reg=12&y=2" '{"v":85}'

for q in "op=r&chip=tp&reg=" "op=r&chip=tp&reg=100" "op=r&chip=tp&reg=0x12" "op=r&chip=tp&reg=g1" "op=r&chip=tp&reg=1;id" \
         'op=r&chip=tp&reg=$(id)' "op=r&chip=tp&reg=-1" "op=r&chip=tp&reg=1%20" "op=w&chip=tp&reg=12&v=" "op=w&chip=tp&reg=12&v=100" \
         "op=w&chip=tp&reg=12&v=zz" "op=w&chip=tp&reg=12" "op=r&reg=12" "op=r&chip=bmi&reg=12" "op=r&chip=0x44&reg=12" "op=r&chip=tp%00&reg=12" \
         "op=rm&chip=tp&reg=12" "op=" "" "chip=tp&reg=12"; do
    got=$(call "$q")
    case "$got" in
    '{"error":'*) echo "ok   rejected: $q" ;;
    *) echo "FAIL accepted: $q -> $got"; fail=1 ;;
    esac
done
check "register 0x12 untouched by the bad ones" "op=r&chip=tp&reg=12" '{"v":85}'

touch "$FAKE_I2C_DIR/0x44/dead"
check "chip silent" "op=r&chip=tp&reg=12" '{"v":-1}'
check "write to a silent chip" "op=w&chip=tp&reg=12&v=1" '{"v":-1}'
rm -f "$FAKE_I2C_DIR/0x44/dead"

d=$(call "op=dump&chip=fpga")
n=$(printf '%s\n' "$d" | tr ',' '\n' | wc -l | tr -d ' ')
[ "$n" -eq 256 ] && echo "ok   dump has 256 values" || { echo "FAIL dump has $n values"; fail=1; }
case "$d" in *'"d":[0,'*',255,'*) echo "ok   dump holds the written value (reg 0x8E=255)" ;; *) echo "FAIL dump content: $d"; fail=1 ;; esac

# nothing outside the two chips was touched
extra=$(ls "$FAKE_I2C_DIR" | grep -v -E '^0x(44|64)$')
[ -z "$extra" ] && echo "ok   only chips 0x44 and 0x64 touched" || { echo "FAIL other addresses touched: $extra"; fail=1; }
[ $fail -eq 0 ] && echo "ALL PASSED" || echo "FAILED"
exit $fail
