#!/bin/busybox sh
set -eu

rounds=${1:-20}
i=0
while [ "$i" -lt "$rounds" ]; do
	/usr/bin/bwrap --unshare-user --uid 0 --gid 0 --unshare-pid \
		--cap-add CAP_SYS_ADMIN --die-with-parent \
		--ro-bind /bin /bin --ro-bind /sbin /sbin --ro-bind /lib /lib \
		--ro-bind /usr /usr --ro-bind /etc /etc --proc /proc --dev /dev \
		--dev-bind /dev/fuse /dev/fuse --tmpfs /tmp \
		-- /bin/busybox sh -ec '
			base=/tmp/fuse-rootless
			mkdir -p "$base/lower" "$base/upper" "$base/work" "$base/merged"
			echo lower > "$base/lower/lower.txt"
			/usr/bin/fuse-overlayfs -f -o "lowerdir=$base/lower,upperdir=$base/upper,workdir=$base/work" "$base/merged" >"$base/fuse.log" 2>&1 &
			fuse_pid=$!
			mounted=0
			cleanup() {
				if [ "$mounted" = 1 ]; then /bin/busybox umount "$base/merged" 2>/dev/null || true; fi
				kill "$fuse_pid" 2>/dev/null || true
				wait "$fuse_pid" 2>/dev/null || true
			}
			trap cleanup EXIT INT TERM
			attempt=0
			while [ "$attempt" -lt 50 ]; do
				if /bin/busybox grep -q " $base/merged " /proc/mounts; then mounted=1; break; fi
				if ! kill -0 "$fuse_pid" 2>/dev/null; then cat "$base/fuse.log" >&2; exit 1; fi
				/bin/busybox sleep 0.1
				attempt=$((attempt + 1))
			done
			[ "$mounted" = 1 ] || { cat "$base/fuse.log" >&2; exit 1; }
			[ "$(cat "$base/merged/lower.txt")" = lower ]
			echo upper > "$base/merged/upper.txt"
			[ "$(cat "$base/upper/upper.txt")" = upper ]
			/bin/busybox umount "$base/merged"
			mounted=0
			kill "$fuse_pid" 2>/dev/null || true
			wait "$fuse_pid" 2>/dev/null || true
			trap - EXIT INT TERM
		'
	i=$((i + 1))
done
echo "FUSE_ROOTLESS_OVERLAY_STRESS_PASS rounds=$rounds"
