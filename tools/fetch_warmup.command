#!/bin/bash
# Copy the ES hours needed to warm up a day's book from the long-term iCloud archive (track A):
# from 16:00 CT the day before (daily halt, pre-open, 17:00 CT reopen) up to 09:00 CT.
# The archive keeps channel 310 in the same .slim.zst record format as tools/fetch_es.py.
# Each source file is downloaded from iCloud, copied, and evicted again so the Mac keeps no
# extra copy in iCloud's cache. Output: data.nosync/warmup/<day>/ES.<HHMM>.slim.zst (UTC hours).
#
#   bash tools/fetch_warmup.command [YYYYMMDD ...]     (default: 20250327)
cd "$(dirname "$0")/.."
SRC="$HOME/Library/Mobile Documents/com~apple~CloudDocs/Market Data Archive/cme_glbx"
DST=data.nosync/warmup
DAYS="$*"
[ -n "$DAYS" ] || DAYS=20250327
[ -d "$SRC" ] || { echo "archive not found: $SRC"; exit 1; }

copy_hour() {   # $1 archive day, $2 HHMM, $3 target day
    local f="$SRC/$1/ES.$2.slim.zst" out="$DST/$3/ES.$1.$2.slim.zst"
    [ -s "$out" ] && { echo "  have $1 $2"; return; }
    if [ ! -e "$f" ]; then
        if [ -e "$SRC/$1/ES.slim.zst" ]; then          # older layout: one file per day
            f="$SRC/$1/ES.slim.zst"; out="$DST/$3/ES.$1.day.slim.zst"
            [ -s "$out" ] && return
        else
            echo "  MISSING $f"; return
        fi
    fi
    brctl download "$f" 2>/dev/null
    for i in $(seq 1 900); do cp "$f" "$out.part" 2>/dev/null && break; sleep 2; done
    mv "$out.part" "$out" && brctl evict "$f" 2>/dev/null
    echo "  $1 $2: $(du -h "$out" | cut -f1)"
}

for DAY in $DAYS; do
    PREV=$(date -j -v-1d -f %Y%m%d "$DAY" +%Y%m%d)
    # US daylight time (from 2025-03-09 to 2025-11-02): 16:00 CT = 21:00 UTC, else 22:00 UTC
    if [ "$DAY" -gt 20250309 ] && [ "$DAY" -lt 20251102 ]; then FIRST=21; else FIRST=22; fi
    mkdir -p "$DST/$DAY"
    echo ">> $DAY: warm-up from $PREV ${FIRST}:00 UTC"
    for h in $(seq $FIRST 23); do copy_hour "$PREV" "$(printf %02d00 $h)" "$DAY"; done
    LAST=$((FIRST - 8))          # up to the hour that contains 09:00 CT
    for h in $(seq 0 $LAST); do copy_hour "$DAY" "$(printf %02d00 $h)" "$DAY"; done
done
echo ">> done: $(du -sh $DST | cut -f1) in $DST"
