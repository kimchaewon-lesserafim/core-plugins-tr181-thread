#!/bin/sh
name="tr181-thread"

pidfile="/var/run/${name}.pid"
envfile="/etc/environment"

case $1 in
    start|boot)
        if [ -s ${pidfile} ]; then
            if [ -d "/proc/$(cat ${pidfile})/fdinfo" ]; then
                echo "${name} is already started"
                exit 0
            fi
            rm ${pidfile}
        fi
        echo 0 > /proc/sys/net/ipv6/conf/default/disable_ipv6
        if [ -f ${envfile} ]; then
            source ${envfile}
            export THREAD_PANID THREAD_EXT_PANID THREAD_NETWORK_NAME THREAD_NETWORK_KEY
        fi
        if [ -f /etc/amx/tr181-thread/extra_init.sh ]; then
           /etc/amx/tr181-thread/extra_init.sh $1
        fi
        ${name} -D
        ;;
    stop|shutdown)
        if [ -f ${pidfile} ]; then
            if [ -d "/proc/$(cat ${pidfile})/fdinfo" ]; then
                kill `cat ${pidfile}`
            fi
            rm ${pidfile}
        fi
        if [ -f /etc/amx/tr181-thread/extra_init.sh ]; then
           /etc/amx/tr181-thread/extra_init.sh $1
        fi
        ;;
    debuginfo)
        if [ -s ${pidfile} ] && [ -d "/proc/$(cat ${pidfile})/fdinfo" ]; then
            ubus-cli "Thread.?"
        else
            echo "${name} is not running"
        fi
        ;;
    restart)
        $0 stop
        $0 start
        ;;
    *)
        echo "Usage : $0 [start|boot|stop|debuginfo]"
        ;;
esac
