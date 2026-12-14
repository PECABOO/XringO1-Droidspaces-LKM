#!/bin/busybox sh
set -eu
echo '=== identity ==='
/bin/busybox id
/bin/busybox grep -E '^(Uid|Gid|CapEff|NoNewPrivs):' /proc/self/status
/bin/busybox cat /proc/self/uid_map
/bin/busybox cat /proc/self/gid_map
/bin/busybox cat /proc/self/setgroups
echo '=== fuse device and helper ==='
/bin/busybox ls -l /dev/fuse /usr/bin/fusermount3 /usr/bin/fuse-overlayfs
echo '=== helper setuid probe ==='
/usr/bin/fusermount3 -V
echo '=== bwrap then overlay (strace) ==='
/usr/bin/strace -f -o /tmp/fuse-rootless.strace \
	-e trace=mount,umount2,openat,ioctl,unshare,setuid,setgid,setresuid,setresgid \
	-e status=failed \
	/usr/bin/bwrap --unshare-user --uid 0 --gid 0 --unshare-pid \
	--cap-add CAP_SYS_ADMIN \
	--ro-bind /bin /bin --ro-bind /sbin /sbin --ro-bind /lib /lib \
	--ro-bind /usr /usr --ro-bind /etc /etc --proc /proc --dev /dev \
	--dev-bind /dev/fuse /dev/fuse \
	--tmpfs /tmp -- /bin/busybox sh -c '
		set -eu
		id
		mkdir -p /tmp/ovl/lower /tmp/ovl/upper /tmp/ovl/work /tmp/ovl/merged
		echo lower > /tmp/ovl/lower/lower
		/usr/bin/fuse-overlayfs -f -o lowerdir=/tmp/ovl/lower,upperdir=/tmp/ovl/upper,workdir=/tmp/ovl/work /tmp/ovl/merged &
		pid=$!
		i=0
		while [ "$i" -lt 50 ] && ! grep -q " /tmp/ovl/merged " /proc/mounts; do sleep .1; i=$((i + 1)); done
		if ! grep -q " /tmp/ovl/merged " /proc/mounts; then kill "$pid" 2>/dev/null || true; wait "$pid" || true; exit 1; fi
		[ "$(cat /tmp/ovl/merged/lower)" = lower ]
		echo upper > /tmp/ovl/merged/upper
		[ "$(cat /tmp/ovl/upper/upper)" = upper ]
		umount /tmp/ovl/merged
		kill "$pid" 2>/dev/null || true
		wait "$pid" || true
		echo FUSE_ROOTLESS_OVERLAY_PASS
	' || { /bin/busybox cat /tmp/fuse-rootless.strace >&2; exit 1; }
