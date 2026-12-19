#!/bin/sh

SONOFF_HACK_PREFIX="/mnt/mmc/sonoff-hack"

. $SONOFF_HACK_PREFIX/www/cgi-bin/validate.sh

if ! validateQueryString "$QUERY_STRING"; then
    printf "Content-type: application/json\r\n\r\n"
    printf "{\n"
    printf "\"%s\":\"%s\"\\n" "error" "true"
    printf "}"
    exit
fi

BASE64="no"
OUTPUT_FILE="none"

# Parameter expansion instead of cut: every fork costs ~0.2 s on a busy camera.
REST="$QUERY_STRING"
for I in 1 2
do
    PAIR="${REST%%&*}"
    REST="${REST#*&}"
    CONF="${PAIR%%=*}"
    VAL="${PAIR#*=}"
    VAL="${VAL%%=*}"

    if [ "$CONF" == "base64" ] ; then
        if [ "$VAL" == "yes" ] || [ "$VAL" == "no" ] ; then
            BASE64=$VAL
        fi
    elif [ "$CONF" == "file" ] ; then
        OUTPUT_FILE=$VAL
    fi
done

REDIRECT=""
if validateBaseName "$OUTPUT_FILE"; then
    if [ "$OUTPUT_FILE" != "none" ]; then
        OUTPUT_DIR=$(cd "$(dirname "/mnt/mmc/sonoff-hack/www/alarm_record/$OUTPUT_FILE")"; pwd)
        OUTPUT_DIR=$(echo "$OUTPUT_DIR" | cut -c1-37)
        if [ "$OUTPUT_DIR" == "/mnt/mmc/sonoff-hack/www/alarm_record" ]; then
            REDIRECT="yes"
        fi
    fi
fi

if [ "$REDIRECT" == "yes" ] ; then
    if [ "$BASE64" == "no" ] ; then
        snapshot > /mnt/mmc/sonoff-hack/www/alarm_record/$OUTPUT_FILE
    elif [ "$BASE64" == "yes" ] ; then
        snapshot | base64 > /mnt/mmc/sonoff-hack/www/alarm_record/$OUTPUT_FILE
    fi
    printf "Content-type: application/json\r\n\r\n"
    printf "{\n"
    printf "\"%s\":\"%s\"\\n" "error" "false"
    printf "}"
else
    if [ "$BASE64" == "no" ] ; then
        printf "Content-type: image/jpeg\r\n\r\n"
        snapshot
    elif [ "$BASE64" == "yes" ] ; then
        printf "Content-type: image/jpeg;base64\r\n\r\n"
        snapshot | base64
    fi
fi
