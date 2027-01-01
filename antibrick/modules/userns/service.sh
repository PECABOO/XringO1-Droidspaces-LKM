#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# service stage for the USER_NS + Docker addrtype tier.
#
# Default behaviour is L0 only: load the USER_NS payload with activate=0 and
# userns_device_test=1 so the kernel side runs its own ABI/FUSE/kprobe
# preflight, then unload it again immediately.  No hook is installed, no
# namespace is created, and nothing stays resident.  Real activation is an
# explicit operator action: ds-userns-on.
#
# mode=standby (opt-in) keeps that L0 payload resident after the preflight
# instead of unloading it.  It still has zero hooks installed and remains
# rmmod-safe, but its symbol table and every validated hook entry stay in
# memory, so ds-userns-on can promote it to L1 by writing 1 to
# /sys/module/droidspaces_ns/parameters/activate: no second 15 s KallRecon
# scan, no rmmod/insmod cycle.  The sentinel rules are unchanged: the L0
# load is armed/confirmed by this script, the promotion is armed/confirmed
# by ds-userns-on.

MODDIR=${0%/*}
. "$MODDIR/common.sh"

USERNS_HASH=b3cb1735aa92b1cfe387c90bea7aba1c3194443f0097f56a82fd3c3452e64b9a
ADDRTYPE_HASH=7d1be40a10ee3b8b4596d573cb8dd298c1bdcb9eee16d5e5f83e55dfa72872e7
PREFLIGHT=$MODDIR/bin/ds-preflight
CONF=$MODDIR/etc/preflight.conf
MODE_FILE=$MODDIR/mode

ds_log "userns service start: kernel=$(uname -r)"

# Locked-BL temp-root skips post-fs-data.sh; run the idempotent 6-gate ftun.ko
# guard synchronously here before any LKM load or container netns creation.
if [ -x "$MODDIR/bin/ds-ftun-guard" ]; then
    sh "$MODDIR/bin/ds-ftun-guard" --unload --root "$ROOT" >>"$LOG" 2>&1 || true
fi

if ds_breaker_check; then
    ds_log 'userns service: breaker tripped, nothing will be loaded'
    exit 0
fi

if [ -f "$MODDIR/disable" ]; then
    ds_log 'userns service: module is disabled'
    exit 0
fi

MODE=l0
if [ -f "$MODE_FILE" ]; then
    MODE=$(cat "$MODE_FILE" 2>/dev/null)
fi
case "$MODE" in
l0 | off | standby) ;;
*)
    ds_log "userns service: unknown mode '$MODE', falling back to l0"
    MODE=l0
    ;;
esac

if [ "$MODE" = off ]; then
    ds_log 'userns service: mode=off, no preflight this boot'
    ds_status '[已禁用] mode=off：本次开机不做任何加载或预检。'
    exit 0
fi

if ! ds_wait_boot_completed; then
    ds_log 'userns service: sys.boot_completed never arrived'
    ds_status '[未预检] 等待 boot_completed 超时。'
    exit 0
fi

GRACE=${DS_LOAD_GRACE:-30}
ds_log "boot_completed seen, waiting ${GRACE}s grace"
sleep "$GRACE"

if [ -f "$MODDIR/disable" ]; then
    ds_log 'userns service: disabled during the grace period'
    exit 0
fi

# Soft restart or a leftover from an earlier load: inspect the kernel-side
# state before deciding.  Only an active payload is left alone; anything
# else is an L0 payload with zero hooks, which the kernel still lets us
# unload (the pinned L1 module refuses rmmod with EBUSY).
if [ -d "$ROOT/sys/module/droidspaces_ns" ]; then
    NS_STATE=$(ds_ns_state)
    case "$NS_STATE" in
    Y | active)
        ds_log "userns service: droidspaces_ns already active (state=$NS_STATE), idempotent skip"
        ds_status_active
        exit 0
        ;;
    standby)
        if [ "$MODE" = standby ]; then
            ds_log 'userns service: droidspaces_ns already in L0 standby, idempotent skip'
            ds_status_standby
            exit 0
        fi
        ds_log 'userns service: leftover L0 standby payload in mode=l0; unloading it'
        ;;
    *)
        ds_log "userns service: resident droidspaces_ns in state=$NS_STATE is not promotable; unloading it"
        ;;
    esac
    if ! ds_ns_rmmod; then
        ds_log 'userns service: resident droidspaces_ns could not be unloaded; leaving everything alone'
        ds_status '[已拦截] 驻留的 droidspaces_ns 无法卸载（可能已激活）。本次开机不做任何加载。'
        exit 1
    fi
fi

if ! ds_lock_acquire; then
    ds_log 'userns service: another loader holds the lock'
    exit 0
fi
trap 'ds_lock_release' 0 1 2 3 15

KSUD=$(ds_ksud) || {
    ds_log 'userns service: ksud not found'
    ds_status '[未预检] 找不到 ksud。'
    exit 0
}

if ! ds_check_payload "$MODDIR/kernel/droidspaces-ns-o1-fuse-pidref-v35-current.ko" "$USERNS_HASH"; then
    ds_log 'userns service: USER_NS payload hash mismatch'
    ds_status '[加载失败] USER_NS 载荷 SHA-256 校验失败。'
    exit 0
fi
if ! ds_check_payload "$MODDIR/kernel/ds_xt_addrtype-kallrecon-g284-diag.ko" "$ADDRTYPE_HASH"; then
    ds_log 'userns service: addrtype payload hash mismatch'
    ds_status '[加载失败] addrtype 载荷 SHA-256 校验失败。'
    exit 0
fi

if [ ! -x "$PREFLIGHT" ]; then
    ds_log 'userns service: ds-preflight missing'
    ds_status '[已拦截] 缺少 ds-preflight，拒绝预检加载。'
    exit 0
fi

"$PREFLIGHT" --root "$ROOT" --config "$CONF" \
    --payload "$MODDIR/kernel/droidspaces-ns-o1-fuse-pidref-v35-current.ko" \
    --payload-sha256 "$USERNS_HASH" >>"$LOG" 2>&1
preflight_rc=$?
if [ "$preflight_rc" -ne 0 ]; then
    ds_log "userns service: ds-preflight refused L0 (exit $preflight_rc)"
    ds_status '[已拦截] ds-preflight 未通过；本次开机未做 L0 预检。'
    exit 0
fi

ds_guard_bump armed_seq || {
    ds_log 'userns service: cannot arm the sentinel'
    exit 0
}
sync

IDMAP_BINDS=${ds_userns_idmap_binds:-1}
# The boot-time L0 preflight always uses the safe opt-in defaults: T54-1 FUSE
# passthrough and T54-3 child-userns overlayfs stay off (0) with zero runtime
# overhead.  ds-userns-on passes 1 explicitly when the operator opts in at
# activation time (in mode=standby it unloads this hook-free L0 payload first).
ds_log "userns service: loading USER_NS payload with activate=0 userns_device_test=1 ds_userns_idmap_binds=${IDMAP_BINDS} ds_fuse_child_passthrough=0 ds_userns_overlayfs=0"
"$KSUD" insmod "$MODDIR/kernel/droidspaces-ns-o1-fuse-pidref-v35-current.ko" \
    activate=0 userns_device_test=1 "ds_userns_idmap_binds=${IDMAP_BINDS}" \
    ds_fuse_child_passthrough=0 ds_userns_overlayfs=0 >>"$LOG" 2>&1
load_rc=$?

if [ "$load_rc" -ne 0 ] || ! ds_is_loaded droidspaces_ns; then
    ds_log "userns service: L0 preflight load failed (rc=$load_rc)"
    ds_status '[加载失败] L0 预检加载失败；哨兵保持 armed，下次开机将自动熔断。'
    exit 1
fi

ds_log 'userns service: L0 preflight load succeeded, unloading'

if [ "$MODE" = standby ]; then
    NS_STATE=$(ds_ns_state)
    if [ "$NS_STATE" = standby ]; then
        ds_guard_bump ok_seq || ds_log 'userns service: cannot confirm the sentinel'
        sync
        ds_status_standby
        ds_log 'userns service: L0 standby active, payload stays resident for in-place promotion'
        exit 0
    fi
    ds_log "userns service: mode=standby but the payload reports state=$NS_STATE; falling back to the L0 unload"
fi

rmmod droidspaces_ns >>"$LOG" 2>&1 || ds_log 'userns service: rmmod reported an error'

if ds_is_loaded droidspaces_ns; then
    ds_log 'userns service: module still resident after rmmod; leaving the sentinel armed'
    ds_status '[已拦截] L0 预检后模块未能卸载；保持 armed，下次开机熔断。'
    exit 1
fi

ds_guard_bump ok_seq || ds_log 'userns service: cannot confirm the sentinel'
sync

ds_status '[预检通过] 本次开机 L0 预检通过并已卸载；需要激活请手动执行 ds-userns-on。'
ds_log 'userns service: L0 preflight complete, nothing resident'
exit 0
