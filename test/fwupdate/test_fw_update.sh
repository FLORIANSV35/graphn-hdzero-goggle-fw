#!/bin/sh
# Off-device test of mkapp/app/script/fw_update.sh with a fake curl.
cd "$(dirname "$0")" || exit 1
HERE=$PWD
SCRIPT=$HERE/../../mkapp/app/script/fw_update.sh
T=${TMPDIR:-/tmp}/hdz_fwu.$$
mkdir -p "$T/sd" "$T/mk"
fails=0; n=0
ok()  { n=$((n+1)); }
bad() { n=$((n+1)); fails=$((fails+1)); echo "FAIL: $1"; }
check() { if [ "$2" = "$3" ]; then ok; else bad "$1: got [$2] want [$3]"; fi; }

# a firmware archive: an app tar inside a tar
echo app > "$T/mk/hdzgoggle_app_ota-1.tar"; ( cd "$T/mk" && tar -cf "$T/fw.bin" hdzgoggle_app_ota-1.tar )
FSIZE=$(wc -c < "$T/fw.bin" | tr -d ' ')
FSHA=$(shasum -a 256 "$T/fw.bin" | cut -d' ' -f1)
echo notatar > "$T/bad.bin"; BSIZE=$(wc -c < "$T/bad.bin" | tr -d ' ')

json() { # name size digest-line
    cat > "$T/rel.json" <<J
{
  "tag_name": "graphn-v26.12.20",
  "assets": [
    {
      "name": "HDZERO_GOGGLE-77-206-26.12.20-graphn.bin",
      "size": $FSIZE,
      "browser_download_url": "https://github.com/x/y/releases/download/t/HDZERO_GOGGLE-77-206-26.12.20-graphn.bin"
    },
    {
      "name": "$1",
      "size": $2,
$3      "browser_download_url": "https://github.com/x/y/releases/download/t/$1"
    }
  ]
}
J
}

run() { # extra env assignments are exported by the caller
    rm -rf "$T/lock"; : > "$T/log"
    FW_CURL="$HERE/fake_curl.sh" FW_DEST="$T/sd" FW_STATUS="$T/status" FW_WORK="$T/work" FW_LOCK="$T/lock" \
    FW_VERSION_FILE="$T/version" FW_PLATFORM_FILE="$T/platform" FAKE_JSON="$T/rel.json" FAKE_FILE="${FAKE_FILE:-$T/fw.bin}" FAKE_LOG="$T/log" \
    sh "$SCRIPT" "${MODE:-download}"
    cat "$T/status" 2>/dev/null
}

echo HDZGOGGLE2 > "$T/platform"; echo "26.12.18-graphn" > "$T/version"
NAME=HDZERO_GOGGLE2-77-191-26.12.20-graphn.bin

json $NAME $FSIZE "      \"digest\": \"sha256:$FSHA\",
"
check "newer, digest" "$(run)" "ready|$NAME|size, sha256"
[ -f "$T/sd/$NAME" ] && ok || bad "file saved"
check "same bytes" "$(cmp "$T/sd/$NAME" "$T/fw.bin" && echo same)" "same"
[ -z "$(ls -A "$T/sd" | grep '^\.')" ] && ok || bad "no .part left"
rm -f "$T/sd/$NAME"

json $NAME $FSIZE ""
check "check mode only looks" "$(MODE=check run)" "available|26.12.20|$NAME|$FSIZE"
[ ! -f "$T/sd/$NAME" ] && ok || bad "check mode downloads nothing"
check "check mode, same version" "$(echo 26.12.20-graphn > $T/version; MODE=check run; echo 26.12.18-graphn > $T/version)" "uptodate|26.12.20|26.12.20"
check "newer, no digest" "$(run)" "ready|$NAME|size"
rm -f "$T/sd/$NAME"

json $NAME $FSIZE "      \"digest\": \"sha256:0000\",
"
check "digest mismatch" "$(run)" "error|checksum does not match"
[ ! -f "$T/sd/$NAME" ] && ok || bad "mismatch: nothing kept"

json $NAME 12345 ""
check "size mismatch" "$(run)" "error|download cut ($FSIZE of 12345 bytes)"

FAKE_FILE=$T/bad.bin; export FAKE_FILE
json $NAME $BSIZE ""
check "not a firmware" "$(run)" "error|not a goggle firmware"
unset FAKE_FILE

json $NAME $FSIZE ""
echo "26.12.20-graphn" > "$T/version"
check "same version" "$(run)" "uptodate|26.12.20|26.12.20"
echo "26.12.20-graphn-test3" > "$T/version"
check "same version, test build" "$(run)" "uptodate|26.12.20|26.12.20"
echo "27.01.01-graphn" > "$T/version"
check "local newer" "$(run)" "uptodate|27.01.01|26.12.20"
echo "26.9.99-graphn" > "$T/version"
check "numeric compare (9 < 12)" "$(run | cut -d'|' -f1)" "ready"
rm -f "$T/sd/$NAME"
echo "26.12.18-graphn" > "$T/version"

json $NAME $FSIZE "      \"digest\": \"sha256:$FSHA\",
"
tr -d '\n' < "$T/rel.json" | sed 's/  *//g' > "$T/min.json" && mv "$T/min.json" "$T/rel.json"
check "JSON on one line" "$(run)" "ready|$NAME|size, sha256"
rm -f "$T/sd"/*
echo HDZBOXPRO > "$T/platform"
check "no asset for this device" "$(run)" "error|no firmware for this goggle in the latest release"
echo HDZGOGGLE > "$T/platform"
json HDZERO_GOGGLE-77-206-26.12.20-graphn.bin $FSIZE ""
check "G1 does not take the G2 file" "$(run | cut -d'|' -f1-2)" "ready|HDZERO_GOGGLE-77-206-26.12.20-graphn.bin"
rm -f "$T/sd"/*
echo HDZGOGGLE2 > "$T/platform"
json $NAME $FSIZE ""
check "G2 does not take the G1 file" "$(run | cut -d'|' -f2)" "$NAME"
rm -f "$T/sd"/*

echo xyz > "$T/platform"
check "unknown device" "$(run)" "error|unknown device"
echo HDZGOGGLE2 > "$T/platform"

FAKE_TLS=1; export FAKE_TLS
check "tls fallback" "$(run)" "ready|$NAME|size, TLS not verified"
[ "$(grep -c ' 1$' "$T/log")" -ge 1 ] && ok || bad "retried with -k"
unset FAKE_TLS; rm -f "$T/sd"/*

FAKE_DOWN=1; export FAKE_DOWN
check "no connection" "$(run)" "error|no connection to GitHub"
unset FAKE_DOWN

json 'bad name.bin' $FSIZE ""
sed -i.bak 's/bad name.bin/HDZERO_GOGGLE2-1-2-26.12.20-graphn.bin/' "$T/rel.json"
sed -i.bak 's/HDZERO_GOGGLE2-1-2-26.12.20-graphn.bin",$/HDZERO_GOGGLE2-1-2-26.12.20-graphn$(x).bin",/' "$T/rel.json"
check "bad file name" "$(run | cut -d'|' -f1)" "error"

echo "26.12.18-graphn" > "$T/version"
json $NAME $FSIZE ""
mkdir "$T/lock"
FW_CURL="$HERE/fake_curl.sh" FW_DEST="$T/sd" FW_STATUS="$T/status2" FW_WORK="$T/work" FW_LOCK="$T/lock" FW_VERSION_FILE="$T/version" FW_PLATFORM_FILE="$T/platform" FAKE_JSON="$T/rel.json" FAKE_FILE="$T/fw.bin" sh "$SCRIPT"
[ ! -f "$T/status2" ] && ok || bad "a run in progress is left alone"

rm -rf "$T"
if [ $fails -eq 0 ]; then echo "fw_update: $n ok"; else echo "fw_update: $fails of $n FAILED"; exit 1; fi
