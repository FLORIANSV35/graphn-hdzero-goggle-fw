#!/bin/sh
# Looks on GitHub for a newer goggle firmware (the releases of this fork) and, when asked, saves it on the SD card,
# where the Version page's "Update goggle" finds it. It never installs anything.
#   fw_update.sh check      only looks: says if a newer firmware is there (nothing is downloaded)
#   fw_update.sh download   looks again, then downloads the newer firmware
# Progress is written to the status file, one line: STATE|ARG|ARG|ARG
#   checking | uptodate|LOCAL|REMOTE | available|REMOTE|FILE|SIZE | downloading|PERCENT|FILE | ready|FILE|CHECKS | error|TEXT
# The paths and the repository can be overridden for testing off-device.
REPO="${FW_REPO:-FLORIANSV35/graphn-hdzero-goggle-fw}"
API="${FW_API:-https://api.github.com/repos/$REPO/releases/latest}"
CURL="${FW_CURL:-curl}"
DEST="${FW_DEST:-/mnt/extsd}"
STATUS="${FW_STATUS:-/tmp/fw_update.status}"
VERSION_FILE="${FW_VERSION_FILE:-/mnt/app/version}"
PLATFORM_FILE="${FW_PLATFORM_FILE:-/mnt/app/platform}"
WORK="${FW_WORK:-/tmp/fw_update}"
LOCK="${FW_LOCK:-/tmp/fw_update.lock}"
MODE="${1:-check}"

say() { printf '%s\n' "$1" > "$STATUS"; }
fsize() { if [ -f "$1" ]; then wc -c < "$1" | tr -d ' '; else echo 0; fi; }
fail() { say "error|$1"; rm -rf "$LOCK"; exit 1; }

if ! mkdir "$LOCK" 2>/dev/null; then
    # a run that died leaves its lock: older than 15 minutes it is not a running one
    if [ -n "$(find "$LOCK" -maxdepth 0 -mmin +15 2>/dev/null)" ]; then
        rm -rf "$LOCK"; mkdir "$LOCK" 2>/dev/null || exit 1
    else
        exit 0
    fi
fi
mkdir -p "$WORK"
rm -f "$WORK"/*

say "checking"

case "$(cat "$PLATFORM_FILE" 2>/dev/null)" in
HDZGOGGLE2) PREFIX="HDZERO_GOGGLE2-" ;;
HDZGOGGLE) PREFIX="HDZERO_GOGGLE-" ;;
HDZBOXPRO) PREFIX="HDZERO_BOXPRO-" ;;
*) fail "unknown device" ;;
esac

# A certificate that cannot be checked (no certificate store on the goggle) is retried without the check.
tls="verified"
fetch() { # url output [extra args]
    url=$1; out=$2; shift 2
    "$CURL" -sL -m 30 "$@" -o "$out" "$url"
    rc=$?
    if [ $rc -eq 60 ] || [ $rc -eq 77 ] || [ $rc -eq 35 ]; then
        tls="not verified"
        "$CURL" -sLk -m 30 "$@" -o "$out" "$url"
        rc=$?
    fi
    return $rc
}

fetch "$API" "$WORK/release.json" || fail "no connection to GitHub"
[ -s "$WORK/release.json" ] || fail "no answer from GitHub"

# name, size, sha256 digest and address of each asset of the release (the JSON lists them in this order)
# (one key per line first, so the JSON may be indented or on a single line)
asset=$(tr '{,}' '\n\n\n' < "$WORK/release.json" | awk -v pre="$PREFIX" '
    /"name":/   { n = $0; sub(/.*"name": *"/, "", n); sub(/".*/, "", n); sz = ""; dg = "" }
    /"size":/   { sz = $0; gsub(/[^0-9]/, "", sz) }
    /"digest":/ { dg = $0; sub(/.*"digest": *"/, "", dg); sub(/".*/, "", dg) }
    /"browser_download_url":/ {
        u = $0; sub(/.*"browser_download_url": *"/, "", u); sub(/".*/, "", u)
        if (index(n, pre) == 1 && n ~ /\.bin$/) { print n " " sz " " dg " " u; exit }
    }')
[ -n "$asset" ] || fail "no firmware for this goggle in the latest release"
set -- $asset
file=$1; size=$2; digest=$3; url=$4
# the digest field is only there on recent releases: "sha256:HEX" or nothing (then the 3rd field is the address)
case "$digest" in http*) url=$digest; digest="" ;; esac

# only plain names go on the card
case "$file" in *[!A-Za-z0-9._-]* | .*) fail "bad file name" ;; esac

# the version in the name: PREFIX RX - VA - YY.MM.NN - suffix
rversion=$(echo "${file%.bin}" | cut -d- -f4)
lversion=$(cut -d- -f1 "$VERSION_FILE" 2>/dev/null)
[ -n "$rversion" ] && [ -n "$lversion" ] || fail "cannot read the versions"

newer() { # $1 newer than $2: YY.MM.NN compared as numbers
    a1=${1%%.*}; r=${1#*.}; a2=${r%%.*}; a3=${r#*.}
    b1=${2%%.*}; r=${2#*.}; b2=${r%%.*}; b3=${r#*.}
    for v in "$a1" "$a2" "$a3" "$b1" "$b2" "$b3"; do
        case "$v" in '' | *[!0-9]*) return 1 ;; esac
    done
    [ "$a1" -gt "$b1" ] && return 0; [ "$a1" -lt "$b1" ] && return 1
    [ "$a2" -gt "$b2" ] && return 0; [ "$a2" -lt "$b2" ] && return 1
    [ "$a3" -gt "$b3" ]
}

if ! newer "$rversion" "$lversion"; then
    say "uptodate|$lversion|$rversion"
    rm -rf "$LOCK"
    exit 0
fi

case "$size" in '' | *[!0-9]*) fail "no size for the firmware" ;; esac
if [ "$MODE" != "download" ]; then
    say "available|$rversion|$file|$size"
    rm -rf "$LOCK"
    exit 0
fi

[ -d "$DEST" ] || fail "no SD card"
free_kb=$(df -k "$DEST" 2>/dev/null | awk 'NR>1 {v=$4} END {print v}')
if [ -n "$free_kb" ] && [ "$free_kb" -lt $((size / 1024 + 4096)) ]; then
    fail "not enough room on the SD card"
fi

part="$DEST/.$file.part"
rm -f "$part"
say "downloading|0|$file"
fetch_args=""
[ "$tls" = "not verified" ] && fetch_args="-k"
# no overall time limit for the file itself: a slow link is fine
"$CURL" -sL $fetch_args -o "$part" "$url" &
cpid=$!
while kill -0 "$cpid" 2>/dev/null; do
    got=$(fsize "$part")
    say "downloading|$((got * 100 / size))|$file"
    sleep 1
done
wait "$cpid" || { rm -f "$part"; fail "download failed"; }

got=$(fsize "$part")
[ "$got" -eq "$size" ] || { rm -f "$part"; fail "download cut ($got of $size bytes)"; }

checks="size"
case "$digest" in
sha256:*)
    want=${digest#sha256:}
    have=$(sha256sum "$part" 2>/dev/null | cut -d' ' -f1)
    if [ -n "$have" ]; then
        [ "$have" = "$want" ] || { rm -f "$part"; fail "checksum does not match"; }
        checks="size, sha256"
    fi ;;
esac
tar -tf "$part" 2>/dev/null | grep -q 'hdzgoggle_app_ota' || { rm -f "$part"; fail "not a goggle firmware"; }
[ "$tls" = "not verified" ] && checks="$checks, TLS not verified"

mv -f "$part" "$DEST/$file" || { rm -f "$part"; fail "cannot write to the SD card"; }
sync
say "ready|$file|$checks"
rm -rf "$LOCK"
