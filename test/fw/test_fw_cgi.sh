#!/bin/sh
# Test of fw.cgi (the web app's Firmware tab): list, send, delete, and what it refuses.
# Usage: sh test_fw_cgi.sh        (from this folder)
cd "$(dirname "$0")" || exit 1
CGI="$(pwd)/../../mkapp/app/portal/www/cgi-bin/fw.cgi"
T=$(mktemp -d) || exit 1
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/sd" "$T/mk"
export FW_DIR="$T/sd" FW_REC_FLAG="$T/rec" FW_LOCK="$T/lock" FW_PLATFORM=HDZGOGGLE2 FW_FREE_KB=1000000
fail=0

# a firmware like the real ones: a tar of the app archive, the RX and the VA
( cd "$T/mk" && head -c 1500000 /dev/urandom > hdzgoggle_app_ota-26.12.18-graphn.tar && echo rx > HDZGOGGLE_RX-77.bin && echo va > HDZGOGGLE_VA-191.bin \
  && tar cf "$T/good.bin" hdzgoggle_app_ota-26.12.18-graphn.tar HDZGOGGLE_RX-77.bin HDZGOGGLE_VA-191.bin )
head -c 2000000 /dev/urandom > "$T/notfw.bin"
head -c 1000 /dev/urandom > "$T/tiny.bin"
GOOD=$(wc -c < "$T/good.bin" | tr -d ' ')

# call METHOD QUERY BODYFILE [CONTENT_LENGTH]
call() {
    len=${4:-$(wc -c < "$3" | tr -d ' ')}
    REQUEST_METHOD="$1" QUERY_STRING="$2" CONTENT_LENGTH="$len" sh "$CGI" < "$3" | sed '1,3d'
}
check() { # name expected-substring got
    case "$3" in
    *"$2"*) echo "ok   $1" ;;
    *) echo "FAIL $1: wanted '$2' in: $3"; fail=1 ;;
    esac
}
none() { # name pattern got: the pattern must NOT be in got
    case "$3" in
    *"$2"*) echo "FAIL $1: found '$2' in: $3"; fail=1 ;;
    *) echo "ok   $1" ;;
    esac
}

check "list is empty" '"files":[]' "$(call GET op=list /dev/null 0)"
check "list names the pattern" '"pattern":"HDZERO_GOGGLE2-*.bin"' "$(call GET op=list /dev/null 0)"

r=$(call POST "op=put&name=HDZERO_GOGGLE2-77-191-26.12.18-graphn.bin" "$T/good.bin")
check "send a firmware" '"ok":1' "$r"
check "reports the contents" 'app 26.12.18-graphn, RX 77, VA 191' "$r"
want=$(md5sum "$T/good.bin" 2>/dev/null | cut -d' ' -f1); [ -n "$want" ] || want=$(md5 -q "$T/good.bin")
check "md5 is right" "$want" "$r"
cmp -s "$T/good.bin" "$T/sd/HDZERO_GOGGLE2-77-191-26.12.18-graphn.bin" && echo "ok   file is identical on the card" || { echo "FAIL file differs"; fail=1; }
[ -z "$(ls -A "$T/sd" | grep '^\.')" ] && echo "ok   no .part left" || { echo "FAIL leftovers: $(ls -A "$T/sd")"; fail=1; }
check "list shows it" '"n":"HDZERO_GOGGLE2-77-191-26.12.18-graphn.bin"' "$(call GET op=list /dev/null 0)"
check "list shows its versions" '"v":"app 26.12.18-graphn, RX 77, VA 191"' "$(call GET op=list /dev/null 0)"
check "send again replaces it" '"ok":1' "$(call POST "op=put&name=HDZERO_GOGGLE2-77-191-26.12.18-graphn.bin" "$T/good.bin")"

check "other goggle's name refused" '"error":"name"' "$(call POST "op=put&name=HDZERO_GOGGLE-77-191-26.12.18-graphn.bin" "$T/good.bin")"
for n in "../x.bin" "HDZERO_GOGGLE2-..%2F..%2Fetc.bin" "HDZERO_GOGGLE2-a b.bin" "HDZERO_GOGGLE2-x.bin;id" 'HDZERO_GOGGLE2-$(id).bin' ".HDZERO_GOGGLE2-x.bin" "HDZERO_GOGGLE2-x.sh" "" "HDZERO_GOGGLE2-"; do
    r=$(call POST "op=put&name=$n" "$T/good.bin")
    check "refused name '$n'" '"error"' "$r"
done
check "name too long" '"error":"name"' "$(call POST "op=put&name=HDZERO_GOGGLE2-$(printf 'a%.0s' $(seq 1 100)).bin" "$T/good.bin")"
check "not a firmware archive" '"error":"not a firmware"' "$(call POST "op=put&name=HDZERO_GOGGLE2-fake.bin" "$T/notfw.bin")"
[ ! -e "$T/sd/HDZERO_GOGGLE2-fake.bin" ] && echo "ok   the fake was not kept" || { echo "FAIL fake kept"; fail=1; }
check "too small" '"error":"size"' "$(call POST "op=put&name=HDZERO_GOGGLE2-tiny.bin" "$T/tiny.bin")"
check "body shorter than announced" '"error":"short"' "$(call POST "op=put&name=HDZERO_GOGGLE2-cut.bin" "$T/good.bin" $((GOOD + 5000)))"
[ ! -e "$T/sd/HDZERO_GOGGLE2-cut.bin" ] && [ -z "$(ls -A "$T/sd" | grep '^\.')" ] && echo "ok   nothing left after a short body" || { echo "FAIL left: $(ls -A "$T/sd")"; fail=1; }
check "bad length" '"error":"length"' "$(call POST "op=put&name=HDZERO_GOGGLE2-x.bin" "$T/good.bin" abc)"
check "GET cannot send" '"error":"POST only"' "$(call GET "op=put&name=HDZERO_GOGGLE2-x.bin" "$T/good.bin")"
check "GET cannot delete" '"error":"POST only"' "$(call GET "op=del&name=HDZERO_GOGGLE2-77-191-26.12.18-graphn.bin" /dev/null 0)"

check "no room" '"error":"space"' "$(FW_FREE_KB=3000 call POST "op=put&name=HDZERO_GOGGLE2-x.bin" "$T/good.bin")"
: > "$T/rec"
check "refused while recording" '"error":"recording"' "$(call POST "op=put&name=HDZERO_GOGGLE2-x.bin" "$T/good.bin")"
check "list says recording" '"recording":1' "$(call GET op=list /dev/null 0)"
rm -f "$T/rec"
mkdir "$T/lock"
check "one at a time" '"error":"busy"' "$(call POST "op=put&name=HDZERO_GOGGLE2-x.bin" "$T/good.bin")"
rmdir "$T/lock"
[ ! -d "$T/lock" ] && check "works again after" '"ok":1' "$(call POST "op=put&name=HDZERO_GOGGLE2-y.bin" "$T/good.bin")"

echo x > "$T/sd/other.txt"; echo x > "$T/sd/HDZERO_GOGGLE-old.bin"
none "list shows only this goggle's files" 'other.txt' "$(call GET op=list /dev/null 0)"
none "list hides the other goggle's file" 'HDZERO_GOGGLE-old' "$(call GET op=list /dev/null 0)"
check "delete" '"ok":1' "$(call POST "op=del&name=HDZERO_GOGGLE2-y.bin" /dev/null 0)"
[ ! -e "$T/sd/HDZERO_GOGGLE2-y.bin" ] && echo "ok   it is gone" || { echo "FAIL still there"; fail=1; }
check "delete nothing" '"error":"no such file"' "$(call POST "op=del&name=HDZERO_GOGGLE2-nope.bin" /dev/null 0)"
check "delete refuses other.txt" '"error":"name"' "$(call POST "op=del&name=other.txt" /dev/null 0)"
check "delete refuses the other goggle's file" '"error":"name"' "$(call POST "op=del&name=HDZERO_GOGGLE-old.bin" /dev/null 0)"
[ -e "$T/sd/other.txt" ] && [ -e "$T/sd/HDZERO_GOGGLE-old.bin" ] && echo "ok   they are still there" || { echo "FAIL deleted too much"; fail=1; }

# the other goggles' own names
FW_PLATFORM=HDZGOGGLE; export FW_PLATFORM
check "goggle 1: its name" '"ok":1' "$(call POST "op=put&name=HDZERO_GOGGLE-77-206-26.12.18-graphn.bin" "$T/good.bin")"
check "goggle 1: not the goggle 2 name" '"error":"name"' "$(call POST "op=put&name=HDZERO_GOGGLE2-77-191-1.bin" "$T/good.bin")"
FW_PLATFORM=HDZBOXPRO
check "box pro: its name" '"ok":1' "$(call POST "op=put&name=HDZERO_BOXPRO-77-211-26.12.18-graphn.bin" "$T/good.bin")"
FW_PLATFORM=
check "unknown goggle" '"error":"unknown goggle"' "$(call GET op=list /dev/null 0)"
FW_PLATFORM=HDZGOGGLE2
check "unknown op" '"error":"op"' "$(call GET op=zap /dev/null 0)"

[ $fail -eq 0 ] && echo "ALL PASSED" || echo "FAILED"
exit $fail
