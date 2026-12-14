#!/bin/sh
PATH=/bin:/sbin:/usr/bin:/usr/sbin
export PATH
/bin/busybox printf 'container host secret\n' > /root/host-secret
/bin/busybox chown 0:0 /root/host-secret
/bin/busybox chmod 0600 /root/host-secret
/bin/busybox mkdir -p /run/droidspaces/mnt
/bin/busybox id > /root/container-init-id.log 2>&1
/usr/bin/userns-device-unprivileged /root/host-secret \
	--mount=/run/droidspaces/mnt --nested --fork --exec \
	> /root/droidspaces-userns-probe.log 2>&1
probe_status=$?
printf '%s\n' "$probe_status" > /root/droidspaces-userns-probe.status
if [ "$probe_status" -eq 0 ]; then
	printf 'ALPINE_CONTAINER_USERNS_PASS\n' > /root/droidspaces-userns-result
else
	printf 'ALPINE_CONTAINER_USERNS_FAIL %s\n' "$probe_status" > /root/droidspaces-userns-result
fi
/bin/busybox su -s /bin/sh sandbox -c \
	'/usr/bin/bwrap --unshare-user --uid 0 --gid 0 --unshare-pid --ro-bind /bin /bin --ro-bind /lib /lib --ro-bind /usr /usr --ro-bind /etc /etc --proc /proc --dev /dev --tmpfs /tmp -- /bin/busybox id' \
	> /root/droidspaces-bwrap.log 2>&1
bwrap_status=$?
printf '%s\n' "$bwrap_status" > /root/droidspaces-bwrap.status
if [ "$bwrap_status" -eq 0 ]; then
	printf 'ALPINE_BWRAP_USERNS_PASS\n' > /root/droidspaces-bwrap-result
else
	printf 'ALPINE_BWRAP_USERNS_FAIL %s\n' "$bwrap_status" > /root/droidspaces-bwrap-result
fi
exec /bin/busybox sh -c 'while :; do sleep 3600; done'
