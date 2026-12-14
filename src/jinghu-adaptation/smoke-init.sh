#!/bin/sh
trap 'echo DS_SMOKE_STOPPED; exit 0' TERM INT HUP
echo DS_SMOKE_BOOTED
echo "init_pid=$$"
cat /etc/alpine-release
grep '^NSpid:' /proc/self/status
readlink /proc/self/ns/pid
readlink /proc/self/ns/ipc
while :; do
    sleep 1 &
    wait $!
done
