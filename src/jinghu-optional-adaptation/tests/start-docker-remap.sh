#!/bin/busybox sh
set -eu
mkdir -p /var/lib/docker-remap /run/docker-remap
/bin/busybox nohup /usr/bin/dockerd \
	--host=unix:///run/docker-remap.sock \
	--data-root=/var/lib/docker-remap \
	--exec-root=/run/docker-remap \
	--pidfile=/run/dockerd-remap.pid \
	--storage-driver=fuse-overlayfs \
	--iptables=false --bridge=none \
	--userns-remap=default --log-level=debug \
	>/var/log/dockerd-remap.log 2>&1 </dev/null &
echo DOCKER_USERNS_REMAP_STARTED
