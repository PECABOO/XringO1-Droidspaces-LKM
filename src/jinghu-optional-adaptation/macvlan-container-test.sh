#!/system/bin/sh
# Run this script through `unshare -n`; every link stays out of Android's netns.
set -eu
DROID=/data/local/Droidspaces/bin/droidspaces
ROOT=/data/local/tmp/ds-macvlan-root
TEST=/data/local/tmp/ds-macvlan-test
PEER_LOG=/data/local/tmp/ds-macvlan-peer.log
name=
peer=
cleanup() {
    if [ -n "$name" ]; then "$DROID" --name="$name" stop || true; fi
    if [ -n "$peer" ]; then kill "$peer" 2>/dev/null || true; wait "$peer" 2>/dev/null || true; fi
    ip link del dsclilower 2>/dev/null || true
}
trap cleanup 0
make_parent() {
    ip link add dsclilower type veth peer name dsclipeer
    ip link set dsclilower up
    ip link set dsclipeer up
    ip addr add 198.18.10.10/24 dev dsclipeer
    ip -6 addr add fd7d:4453:10::10/64 dev dsclipeer nodad
}
roundtrip() {
    # Alpine's BusyBox ip does not accept iproute2's nodad token.
    "$DROID" --name="$name" run -- /bin/sh -ec '
        ip addr add 198.18.10.11/24 dev eth0
        ip -6 addr add fd7d:4453:10::11/64 dev eth0
    '
    sleep 2
    "$TEST" --udp-server > "$PEER_LOG" 2>&1 &
    peer=$!
    "$DROID" --name="$name" run -- /usr/local/bin/ds-macvlan-test --udp-client
    wait "$peer"
    peer=
    cat "$PEER_LOG"
}
test -x "$ROOT/usr/local/bin/ds-macvlan-test"
make_parent
for mode in bridge private vepa passthru; do
    name=ds-macvlan-cli-$mode
    "$DROID" --name="$name" --rootfs="$ROOT" --net=macvlan \
        --macvlan-parent=dsclilower --macvlan-mode="$mode" start
    roundtrip
    if [ "$mode" = bridge ]; then
        ip link del dsclilower
        if "$DROID" --name="$name" run -- /sbin/ip link show eth0; then
            echo MACVLAN_PARENT_REMOVAL_FAILED
            exit 1
        fi
        make_parent
        restored=0
        for attempt in 1 2 3 4 5 6 7 8; do
            if "$DROID" --name="$name" run -- /sbin/ip link show eth0; then restored=1; break; fi
            sleep 1
        done
        test "$restored" = 1
        roundtrip
        echo MACVLAN_MONITOR_HOTPLUG=PASS
    fi
    "$DROID" --name="$name" stop
    name=
    echo "MACVLAN_CONTAINER_MODE_PASS=$mode"
done
"$DROID" show --json
echo MACVLAN_DROIDSPACES_CLI=PASS
