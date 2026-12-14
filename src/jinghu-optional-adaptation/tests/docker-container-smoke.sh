#!/bin/busybox sh
set -eu
printf 'DOCKER_CONTAINER_START\n'
/bin/busybox id
[ -r /proc/self/status ]
[ -r /proc/1/status ]
mkdir -p /tmp/ds-docker-lifecycle
printf 'docker-layer-write\n' > /tmp/ds-docker-lifecycle/result
[ "$(/bin/busybox cat /tmp/ds-docker-lifecycle/result)" = docker-layer-write ]
printf 'DOCKER_CONTAINER_FUSE_STORAGE_PASS\n'
