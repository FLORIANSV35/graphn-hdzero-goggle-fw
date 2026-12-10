#!/bin/sh
# The portal's clock CGI: what it answers and when it asks for the clock to be set.
set -e
CGI="$(dirname "$0")/../../mkapp/app/portal/www/cgi-bin/time.cgi"
REQ=/tmp/test_time_cgi.req
rm -f "$REQ"

ask() { QUERY_STRING="$1" TIME_REQUEST="$REQ" sh "$CGI" | tail -1; }

now=$(date +%s)
case "$(ask "t=$now&123")" in '{"d":'[0-2]'}'|'{"d":-'[0-2]'}') ;; *) echo "close time"; exit 1 ;; esac
[ ! -e "$REQ" ] || { echo "no request expected"; exit 1; }

ask "t=$((now + 3600))&123" >/dev/null
[ "$(cat "$REQ")" = "$((now + 3600))" ] || { echo "request expected"; exit 1; }
rm -f "$REQ"

for q in "" "t=" "t=abc" "t=12" "t=0000000001" "t=9999999999" 't=$(reboot)' "x=$now"; do
    [ "$(ask "$q")" = '{"error":1}' ] || { echo "accepted: $q"; exit 1; }
    [ ! -e "$REQ" ] || { echo "request from: $q"; exit 1; }
done
echo "time.cgi: all checks passed"
