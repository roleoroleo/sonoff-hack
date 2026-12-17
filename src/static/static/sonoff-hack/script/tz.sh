#!/bin/sh

# Set TZ from the timezone configured in the camera database.
#
# The database stores Olson names (e.g. America/Chicago), but the libc used
# by the stock firmware only understands POSIX TZ strings
# (e.g. CST6CDT,M3.2.0,M11.1.0) and silently falls back to UTC otherwise.
# TZif files version 2 and later end with a newline-enclosed POSIX TZ string
# describing the current rules, so take it from the zone file.

# The zone files of the firmware are years out of date: prefer the rules
# taken from current tzdata when sonoff-hack was built.
TZ_POSIX_LIST=${SONOFF_HACK_PREFIX:-/mnt/mmc/sonoff-hack}/share/tz_posix

tz_posix_from_list()
{
    [ -f "$TZ_POSIX_LIST" ] || return 1
    awk -v zone="$1" '$1 == zone { print $2; found = 1; exit } END { exit !found }' "$TZ_POSIX_LIST"
}

tz_posix_from_file()
{
    ZF=$1
    [ -f "$ZF" ] || return 1
    case "$(dd if="$ZF" bs=5 count=1 2>/dev/null)" in
        TZif[2-9]) ;;
        *) return 1 ;;
    esac
    # The footer is the last line; the file ends with a newline
    POSIX_TZ=$(tail -n 1 "$ZF")
    case "$POSIX_TZ" in
        ""|*[!A-Za-z0-9,.:/+\<\>-]*) return 1 ;;
    esac
    echo "$POSIX_TZ"
}

set_tz()
{
    TIMEZONE_N=$(sqlite3 /mnt/mtd/db/ipcsys.db "select c_param_value from t_sys_param where c_param_name='ZoneTimeName';")
    [ -z "$TIMEZONE_N" ] && return

    TIMEZONE_N=$((TIMEZONE_N-1))
    TIMEZONE=$(sqlite3 /mnt/mtd/db/ipcsys.db "select * from t_zonetime_info LIMIT 1 OFFSET $TIMEZONE_N;")
    TZ_NAME=$(echo $TIMEZONE | cut -d"|" -f1)
    [ -z "$TZ_NAME" ] && return

    TZ_VALUE=$(tz_posix_from_list "$TZ_NAME")
    if [ -z "$TZ_VALUE" ]; then
        for TZ_DIR in /share /usr/share/zoneinfo /share/zoneinfo; do
            TZ_VALUE=$(tz_posix_from_file "$TZ_DIR/$TZ_NAME") && break
        done
    fi
    if [ -z "$TZ_VALUE" ]; then
        # Keep the old behaviour if the zone file is unusable
        TZ_VALUE=$TZ_NAME
    fi
    export TZ="$TZ_VALUE"

    # The firmware points /etc/TZ to /tmp/TZ and writes there a fixed
    # offset without DST; processes without TZ in the environment read it.
    if [ "$1" == "write" ] && [ "$TZ_VALUE" != "$TZ_NAME" ] && [ -L /etc/TZ ]; then
        # No readlink on the camera
        TZ_FILE=$(ls -l /etc/TZ | sed -n 's/.* -> //p')
        [ -n "$TZ_FILE" ] && echo "$TZ_VALUE" > "$TZ_FILE"
    fi
}
