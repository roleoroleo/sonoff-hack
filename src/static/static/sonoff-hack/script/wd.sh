#!/bin/sh

SONOFF_HACK_PREFIX="/mnt/mmc/sonoff-hack"
MODEL_SUFFIX=$(cat /mnt/mmc/sonoff-hack/model)

#LOG_FILE="/mnt/mmc/wd.log"
LOG_FILE="/dev/null"

RTSPD_FAILURES=0
# The probe is trusted only after its first success: timeout and nc options
# depend on the busybox version
PROBE_WORKS=0

get_config()
{
    grep -w "^$1" $SONOFF_HACK_PREFIX/etc/system.conf | cut -d "=" -f2
}

log()
{
    echo "$(date +'%Y-%m-%d %H:%M:%S') - $1" >> $LOG_FILE
}

is_running()
{
    ps | grep "/mnt/mtd/ipc/app/$1" | grep -v grep > /dev/null
}

check_avencode()
{
    if ! is_running avencode; then
        log "Restarting avencode"
        /mnt/mtd/ipc/app/avencode &
    fi
}

rtspd_answers()
{
    printf "OPTIONS rtsp://127.0.0.1/av_stream/ch0 RTSP/1.0\r\nCSeq: 1\r\n\r\n" | timeout -t 5 nc 127.0.0.1 $RTSP_PORT 2> /dev/null | grep "^RTSP/" > /dev/null
}

check_rtspd()
{
    if [ -f /tmp/privacy ] || [ -f /tmp/rtsp.disabled ]; then
        RTSPD_FAILURES=0
        return
    fi
    if is_running rtspd; then
        if rtspd_answers; then
            PROBE_WORKS=1
            RTSPD_FAILURES=0
            return
        elif [ $PROBE_WORKS -eq 0 ]; then
            return
        fi
    fi

    RTSPD_FAILURES=$((RTSPD_FAILURES + 1))
    log "rtspd is not answering ($RTSPD_FAILURES)"
    if [ $RTSPD_FAILURES -ge 3 ]; then
        log "Restarting rtspd"
        killall -9 rtspd 2> /dev/null
        sleep 1
        /mnt/mtd/ipc/app/rtspd > /dev/null &
        RTSPD_FAILURES=0
    fi
}

case $(get_config RTSP_PORT) in
    ''|*[!0-9]*) RTSP_PORT=554 ;;
    *) RTSP_PORT=$(get_config RTSP_PORT) ;;
esac

log "Starting RTSP watchdog..."

while true
do
    check_avencode
    check_rtspd
    sleep 10
done
