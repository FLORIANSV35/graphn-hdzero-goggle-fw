#!/bin/sh
# Firmware files on the SD card, for the web app's Firmware tab: list them, send one from the phone, delete one.
# The goggle's Firmware page (and its update scripts) look for them in the root of the SD card, as
# HDZERO_GOGGLE-*.bin, HDZERO_GOGGLE2-*.bin or HDZERO_BOXPRO*.bin; only a name of the goggle's own kind is taken.
# The file is not installed from here: it is chosen and installed from the goggle's menu (Firmware page).
#
#   GET  /cgi-bin/fw.cgi?op=list
#        -> {"platform":"HDZGOGGLE2","pattern":"HDZERO_GOGGLE2-*.bin","free_kb":N,"recording":0|1,
#            "files":[{"n":"NAME","s":BYTES,"t":SECONDS,"v":"app 26.12.18-graphn, RX 77, VA 191"}]}
#   POST /cgi-bin/fw.cgi?op=put&name=NAME      the body is the file itself, as it is (no multipart)
#        -> {"ok":1,"size":N,"md5":"..","v":".."}  or {"error":"..."}
#   POST /cgi-bin/fw.cgi?op=del&name=NAME      -> {"ok":1}
# Paths and platform can be overridden for testing (FW_DIR, FW_PLATFORM, FW_REC_FLAG, FW_LOCK, FW_FREE_KB).
DIR="${FW_DIR:-/mnt/extsd}"
REC="${FW_REC_FLAG:-/tmp/now_recording}"
LOCK="${FW_LOCK:-/tmp/portal_fw.lock}"
PLATFORM="${FW_PLATFORM:-$(cat /mnt/app/platform 2>/dev/null)}"
MIN_BYTES=1000000    # a firmware is about 10 MB
MAX_BYTES=33554432

reply() { printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n%s\n' "$1"; exit 0; }
q() { printf '%s' "$QUERY_STRING" | tr '&' '\n' | sed -n "s/^$1=//p" | head -n 1; }

case "$PLATFORM" in
HDZGOGGLE2) PAT='HDZERO_GOGGLE2-*.bin' ;;
HDZGOGGLE) PAT='HDZERO_GOGGLE-*.bin' ;;
HDZBOXPRO) PAT='HDZERO_BOXPRO*.bin' ;;
*) reply '{"error":"unknown goggle"}' ;;
esac

# the name is only letters, digits . _ - and is a firmware name of this goggle
valid_name() {
    case "$1" in
    '' | .* | *[!A-Za-z0-9._-]*) return 1 ;;
    esac
    [ "${#1}" -le 100 ] || return 1
    case "$1" in
    $PAT) return 0 ;;
    esac
    return 1
}

# what is inside: the app, RX and VA versions, from the names in the archive. Empty when it is not a firmware.
contents() {
    names=$(tar tf "$1" 2>/dev/null) || return 1
    app=$(printf '%s\n' "$names" | sed -n 's/^hdzgoggle_app_ota-\(.*\)\.tar$/\1/p' | head -n 1)
    [ -n "$app" ] || return 1
    rx=$(printf '%s\n' "$names" | sed -n 's/^HDZ[A-Z]*_RX-\(.*\)\.bin$/\1/p' | head -n 1)
    va=$(printf '%s\n' "$names" | sed -n 's/^HDZ[A-Z]*_VA-\(.*\)\.bin$/\1/p' | head -n 1)
    printf 'app %s' "$app"
    [ -n "$rx" ] && printf ', RX %s' "$rx"
    [ -n "$va" ] && printf ', VA %s' "$va"
    return 0
}

free_kb() {
    [ -n "$FW_FREE_KB" ] && { echo "$FW_FREE_KB"; return; }
    df -k "$DIR" 2>/dev/null | awk 'END{print $(NF-2)+0}'; }

op=$(q op)
case "$op" in
list)
    rec=0
    [ -e "$REC" ] && rec=1
    out=""
    for f in "$DIR"/$PAT; do
        [ -f "$f" ] || continue
        n=${f##*/}
        valid_name "$n" || continue
        s=$(wc -c < "$f" | tr -d ' ')
        t=$(date -r "$f" +%s 2>/dev/null || stat -c %Y "$f" 2>/dev/null || echo 0)
        v=$(contents "$f")
        out="$out{\"n\":\"$n\",\"s\":$s,\"t\":${t:-0},\"v\":\"$v\"},"
    done
    reply "{\"platform\":\"$PLATFORM\",\"pattern\":\"$PAT\",\"free_kb\":$(free_kb),\"recording\":$rec,\"files\":[${out%,}]}"
    ;;

put | del)
    [ "$REQUEST_METHOD" = POST ] || reply '{"error":"POST only"}'
    name=$(q name)
    valid_name "$name" || reply "{\"error\":\"name\",\"why\":\"a firmware of this goggle is named $PAT\"}"
    [ -d "$DIR" ] || reply '{"error":"no SD card"}'

    if [ "$op" = del ]; then
        [ -f "$DIR/$name" ] || reply '{"error":"no such file"}'
        rm -f "$DIR/$name" && reply '{"ok":1}'
        reply '{"error":"delete"}'
    fi

    [ -e "$REC" ] && reply '{"error":"recording","why":"stop the recording first: writing to the card could drop frames"}'
    len=${CONTENT_LENGTH:-0}
    case "$len" in
    '' | *[!0-9]* | 0?*) reply '{"error":"length"}' ;;
    esac
    [ "$len" -ge "$MIN_BYTES" ] && [ "$len" -le "$MAX_BYTES" ] || reply '{"error":"size","why":"not the size of a firmware file"}'
    avail=$(free_kb)
    [ $((avail * 1024)) -gt $((len + 4194304)) ] || reply '{"error":"space","why":"not enough room on the SD card"}'

    # one upload at a time; a lock left by a dead upload is taken over after 5 minutes
    if [ -d "$LOCK" ] && [ -n "$(find "$LOCK" -maxdepth 0 -mmin +5 2>/dev/null)" ]; then rmdir "$LOCK" 2>/dev/null; fi
    mkdir "$LOCK" 2>/dev/null || reply '{"error":"busy","why":"another file is being sent"}'
    part="$DIR/.$name.part"
    trap 'rm -f "$part"; rmdir "$LOCK" 2>/dev/null' EXIT

    head -c "$len" > "$part"
    got=$(wc -c < "$part" | tr -d ' ')
    [ "$got" = "$len" ] || reply "{\"error\":\"short\",\"why\":\"received $got of $len bytes\"}"
    v=$(contents "$part") || reply '{"error":"not a firmware","why":"the file is not a goggle firmware archive"}'
    mv -f "$part" "$DIR/$name" || reply '{"error":"write"}'
    sync
    md5=$(md5sum "$DIR/$name" | cut -d' ' -f1)
    reply "{\"ok\":1,\"size\":$got,\"md5\":\"$md5\",\"v\":\"$v\"}"
    ;;

*)
    reply '{"error":"op"}'
    ;;
esac
