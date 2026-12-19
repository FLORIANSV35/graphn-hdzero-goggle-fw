#!/bin/sh
# A fake curl for fw_update.sh: the API address answers with $FAKE_JSON, any other address with $FAKE_FILE.
# FAKE_TLS=1: a certificate error (60) unless -k is given. FAKE_DOWN=1: no connection (6).
out=""; url=""; k=0
while [ $# -gt 0 ]; do
    case "$1" in
    -o) out=$2; shift ;;
    -m) shift ;;
    -*k*) k=1 ;;
    -*) ;;
    *) url=$1 ;;
    esac
    shift
done
echo "$url $k" >> "${FAKE_LOG:-/dev/null}"
[ -n "$FAKE_DOWN" ] && exit 6
if [ -n "$FAKE_TLS" ] && [ $k -eq 0 ]; then exit 60; fi
case "$url" in
*api.github.com*) cp "$FAKE_JSON" "$out" ;;
*) [ -n "$FAKE_SLOW" ] && sleep 2; cp "$FAKE_FILE" "$out" ;;
esac
