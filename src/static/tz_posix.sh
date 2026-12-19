#!/bin/bash

# Print "<zone> <POSIX TZ>" for every zone in a zoneinfo directory.
#
# The libc of the stock firmware only understands POSIX TZ strings, and the
# zone files of the firmware are years out of date, so the rules are taken
# from the tzdata of the build host: the footer of TZif files version 2+.

ZONEINFO=${1:-/usr/share/zoneinfo}

if [ ! -f "$ZONEINFO/UTC" ]; then
    echo "No tzdata in $ZONEINFO" >&2
    exit 1
fi

if [ -f "$ZONEINFO/tzdata.zi" ]; then
    head -n 1 "$ZONEINFO/tzdata.zi"
elif [ -f "$ZONEINFO/+VERSION" ]; then
    echo "# version $(cat "$ZONEINFO/+VERSION")"
fi

cd "$ZONEINFO"
find -L . -type f ! -path './posix/*' ! -path './right/*' | sed 's|^\./||' | LC_ALL=C sort |
while read -r ZONE; do
    case "$(head -c 5 "$ZONE")" in
        TZif[2-9]) ;;
        *) continue ;;
    esac
    RULE=$(tail -n 1 "$ZONE")
    case "$RULE" in
        ""|*[!A-Za-z0-9,.:/+\<\>-]*) continue ;;
    esac
    echo "$ZONE $RULE"
done
