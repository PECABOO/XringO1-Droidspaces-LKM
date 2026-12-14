#!/bin/busybox sh
set -eu

label=${1:-root}
base=/tmp/ds-fuse-overlay-$label
mkdir -p "$base/lower" "$base/upper" "$base/work" "$base/merged"
printf 'lower-layer\n' > "$base/lower/lower.txt"

/usr/bin/fuse-overlayfs -f \
	-o "lowerdir=$base/lower,upperdir=$base/upper,workdir=$base/work" \
	"$base/merged" >"$base/fuse.log" 2>&1 &
fuse_pid=$!
mounted=0
cleanup() {
	if [ "$mounted" = 1 ]; then /bin/busybox umount "$base/merged" 2>/dev/null || true; fi
	kill "$fuse_pid" 2>/dev/null || true
	wait "$fuse_pid" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

i=0
while [ "$i" -lt 50 ]; do
	if /bin/busybox grep -q " $base/merged " /proc/mounts; then
		mounted=1
		break
	fi
	if ! kill -0 "$fuse_pid" 2>/dev/null; then
		cat "$base/fuse.log" >&2
		exit 1
	fi
	/bin/busybox sleep 0.1
	i=$((i + 1))
done
if [ "$mounted" != 1 ]; then
	cat "$base/fuse.log" >&2
	echo 'FUSE mount did not appear in /proc/mounts' >&2
	exit 1
fi

[ "$(cat "$base/merged/lower.txt")" = lower-layer ]
printf 'upper-layer\n' > "$base/merged/upper.txt"
[ "$(cat "$base/upper/upper.txt")" = upper-layer ]
echo "FUSE_OVERLAY_PASS label=$label"
