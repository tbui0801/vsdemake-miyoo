#!/bin/sh
# Plays vsdemake. The save (vsdemake.sav) and log.txt stay in this folder.
cd "$(dirname "$0")" || exit 1
chmod +x ./vsdemake 2>/dev/null
GOV=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
OLD=$(cat $GOV 2>/dev/null)
[ -n "$OLD" ] && echo performance > $GOV 2>/dev/null
# Sound goes through the system's audioserver, by way of libpadsp.so
PADSP=
for p in /mnt/SDCARD/miyoo/lib/libpadsp.so /customer/lib/libpadsp.so; do [ -f "$p" ] && PADSP=$p && break; done
# Keep earlier sessions' logs (the last 60 KB) in log-old.txt
if [ -f log.txt ]; then
    { [ -f log-old.txt ] && tail -c 60000 log-old.txt; echo "---- earlier session ----"; cat log.txt; } > log-old.tmp && mv log-old.tmp log-old.txt
fi
# Picture upside down? Add VS_ROTATE=0 before ./vsdemake
LD_PRELOAD=$PADSP ./vsdemake vsdata.vspack > log.txt 2>&1
echo "exit code $?" >> log.txt
[ -n "$OLD" ] && echo "$OLD" > $GOV 2>/dev/null
sync
