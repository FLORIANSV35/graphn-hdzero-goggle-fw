#!/bin/sh
# Safe eject of the SD card: stop the recorder, flush, unmount.
# The result (0 = unmounted, 1 = busy/failed) is written to /tmp/eject.result.

rm -f /tmp/eject.result

source /mnt/app/app/record/record-env.sh
/mnt/app/app/record/gogglecmd -rec quit
/mnt/app/app/record/gogglecmd -sds quit
# Wait for the old recorder and sdstat to exit (they keep files open on the card).
n=0
while pidof record >/dev/null || pidof sdstat >/dev/null; do
    [ "$n" -lt 15 ] || break
    sleep 1
    n=$((n + 1))
done

sync

RESULT=1
n=0
while [ "$n" -lt 5 ]; do
    if umount /mnt/extsd; then
        RESULT=0
        break
    fi
    sleep 1
    n=$((n + 1))
done
echo "umount result: $RESULT"

# The recorder and sdstat are restarted either way: without a card they idle,
# and with a card inserted again they are ready for the next recording.
/mnt/app/app/record/record &
/mnt/app/app/record/sdstat &

sync
echo $RESULT > /tmp/eject.result
