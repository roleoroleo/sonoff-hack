#!/bin/sh

SONOFF_HACK_PREFIX="/mnt/mmc/sonoff-hack"
MODEL_SUFFIX=$(cat /mnt/mmc/sonoff-hack/model)

#LOG_FILE="/mnt/mmc/wd.log"
LOG_FILE="/dev/null"

# Every fork costs ~0.2 s of CPU on a busy camera, so the loop below uses only
# shell builtins, except for the RTSP probe.
CHECK_INTERVAL=10
PROBE_EVERY=3
PROBE_FAILURES_MAX=2
WAIT_FIFO=/tmp/wd.fifo

RTSPD_FAILURES=0
# The probe is trusted only after its first success: timeout and nc options
# depend on the busybox version
PROBE_WORKS=0
LOOPS=0
AVENCODE_PID=
RTSPD_PID=

get_config()
{
    grep -w "^$1" $SONOFF_HACK_PREFIX/etc/system.conf | cut -d "=" -f2
}

log()
{
    echo "$(date +'%Y-%m-%d %H:%M:%S') - $1" >> $LOG_FILE
}

# $1 = process name, $2 = name of the variable caching its pid
is_running()
{
    local pid comm
    eval pid=\$$2
    if [ -n "$pid" ] && read -r comm 2> /dev/null < /proc/$pid/comm && [ "$comm" = "$1" ]; then
        return 0
    fi
    pid=
    local d
    for d in /proc/[0-9]*; do
        read -r comm 2> /dev/null < $d/comm || continue
        if [ "$comm" = "$1" ]; then
            pid=${d#/proc/}
            break
        fi
    done
    eval $2=\$pid
    [ -n "$pid" ]
}

check_avencode()
{
    if ! is_running avencode AVENCODE_PID; then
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
    if is_running rtspd RTSPD_PID; then
        if [ $((LOOPS % PROBE_EVERY)) -ne 0 ]; then
            return
        elif rtspd_answers; then
            PROBE_WORKS=1
            RTSPD_FAILURES=0
            return
        elif [ $PROBE_WORKS -eq 0 ]; then
            return
        fi
    fi

    RTSPD_FAILURES=$((RTSPD_FAILURES + 1))
    log "rtspd is not answering ($RTSPD_FAILURES)"
    if [ $RTSPD_FAILURES -ge $PROBE_FAILURES_MAX ]; then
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

[ -p $WAIT_FIFO ] || { rm -f $WAIT_FIFO; mkfifo $WAIT_FIFO; }

log "Starting RTSP watchdog..."

while true
do
    check_avencode
    check_rtspd
    LOOPS=$((LOOPS + 1))
    # Nothing ever writes to the fifo: read -t is a sleep without a fork
    read -t $CHECK_INTERVAL _ <> $WAIT_FIFO
done
