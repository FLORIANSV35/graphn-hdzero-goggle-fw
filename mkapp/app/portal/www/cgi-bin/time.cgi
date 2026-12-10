#!/bin/sh
# Clock sync: the page sends the phone's local date and time as seconds since
# 1970 (?t=1790000000). Answers {"d": seconds the goggle clock is behind it}.
# Past a few seconds, the time is left in a file for the goggle app, which writes
# it to the clocks (the goggle keeps local time). TIME_REQUEST is for testing.
REQ="${TIME_REQUEST:-/tmp/portal_time}"
t=$(printf '%s' "$QUERY_STRING" | sed -n 's/^t=\([0-9]\{10\}\)\(&.*\)\{0,1\}$/\1/p' | head -n 1)

printf 'Content-Type: application/json\r\nCache-Control: no-store\r\n\r\n'
if [ -z "$t" ] || [ "$t" -lt 1735689600 ] || [ "$t" -ge 2145916800 ]; then
    printf '{"error":1}\n'
    exit 0
fi

d=$((t - $(date +%s)))
if [ "$d" -gt 5 ] || [ "$d" -lt -5 ]; then
    echo "$t" > "$REQ.tmp" && mv -f "$REQ.tmp" "$REQ"
fi
printf '{"d":%d}\n' "$d"
