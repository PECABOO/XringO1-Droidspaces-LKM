#!/bin/busybox sh
set -eu

rounds=${1:-20}
i=0
while [ "$i" -lt "$rounds" ]; do
	output=$(/usr/bin/bwrap \
		--unshare-user --uid 0 --gid 0 --unshare-pid \
		--ro-bind /bin /bin --ro-bind /lib /lib \
		--ro-bind /usr /usr --ro-bind /etc /etc \
		--proc /proc --dev /dev --tmpfs /tmp \
		-- /bin/busybox id)
	case "$output" in
		*"uid=0(root) gid=0(root)"*) ;;
		*) echo "round $i: unexpected bwrap output: $output" >&2; exit 1 ;;
	esac
	i=$((i + 1))
done
echo "ALPINE_BWRAP_STRESS_PASS rounds=$rounds"
