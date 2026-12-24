#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# service stage: the only place in the stable module that loads kernel code.
#
# Order of operations, all of it fail-closed:
#   1. crash sentinel (armed_seq > ok_seq disables the install)
#   2. wait for sys.boot_completed=1 plus a configurable grace period
#   3. idempotent skip when the payload is already resident (soft restart)
#   4. stale-PID aware lock
#   5. payload hashes and ds-preflight
#   6. arm the sentinel, sync, load, verify, confirm, sync
#   7. ten minute dmesg watchdog that only disables and stops containers

MODDIR=${0%/*}
. "$MODDIR/common.sh"

DROID_HASH=8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e
NAT_HASH=bce12832bdad01c20443b924527de71673a4606d935e512b36dbe1f20b120279
DEVTMPFS_HASH=db51aec1d59e26d6b0850d70e063282c7089abaeecbef955782a0ea071f00e13
MACVLAN_HASH=f9c81d48e75168c27660f786228af8f0f92ae0a29e7425e75d2f796659f606cb
PREFLIGHT=$MODDIR/bin/ds-preflight

ds_log "service start: kernel=$(uname -r)"

# Locked-BL temp-root skips post-fs-data.sh; run the idempotent 6-gate ftun.ko
# guard synchronously here before any LKM load or container netns creation.
if [ -x "$MODDIR/bin/ds-ftun-guard" ]; then
    sh "$MODDIR/bin/ds-ftun-guard" --unload --root "$ROOT" >>"$LOG" 2>&1 || true
fi

if ds_breaker_check; then
    ds_log 'service: breaker tripped, nothing will be loaded'
    exit 0
fi

if [ -f "$MODDIR/disable" ]; then
    ds_log 'service: module is disabled'
    exit 0
fi

if ! ds_wait_boot_completed; then
    ds_log 'service: sys.boot_completed never arrived, giving up'
    ds_status '[未加载] 等待 boot_completed 超时；本次开机未加载。'
    exit 0
fi

GRACE=${DS_LOAD_GRACE:-30}
ds_log "boot_completed seen, waiting ${GRACE}s grace"
sleep "$GRACE"

if [ -f "$MODDIR/disable" ]; then
    ds_log 'service: module was disabled during the grace period'
    exit 0
fi

# Soft restart: the payload is already resident, nothing to do and nothing to
# re-arm.  /sys/module/droid_lkm only exists while the module is loaded.
if [ -d "$ROOT/sys/module/droid_lkm" ]; then
    ds_log 'service: droid_lkm already resident, idempotent skip'
    ds_status '[已加载] droid_lkm 已驻留；本次开机跳过重复加载。'
    exit 0
fi

if ! ds_lock_acquire; then
    ds_log 'service: another loader holds the lock, exiting'
    exit 0
fi
trap 'ds_lock_release' 0 1 2 3 15

KSUD=$(ds_ksud) || {
    ds_log 'service: ksud not found'
    ds_status '[加载失败] 找不到 ksud；请检查 KernelSU。'
    exit 0
}

for pair in "droid_lkm.ko:$DROID_HASH" "ds_ip6table_nat.ko:$NAT_HASH" \
    "ds_devtmpfs.ko:$DEVTMPFS_HASH" "ds_macvlan.ko:$MACVLAN_HASH"; do
    if ! ds_check_payload "$MODDIR/kernel/${pair%%:*}" "${pair#*:}"; then
        ds_log "service: payload hash mismatch for ${pair%%:*}"
        ds_status '[加载失败] 载荷 SHA-256 校验失败；请重新安装完整 ZIP。'
        exit 0
    fi
done

if [ -x "$PREFLIGHT" ]; then
    ds_log 'service: running ds-preflight'
    set -- --root "$ROOT" --no-symbol-check --for-backend droid_lkm \
        --payload "$MODDIR/kernel/droid_lkm.ko" \
        --payload-sha256 "$DROID_HASH"
    if [ -f "$MODDIR/etc/preflight.conf" ]; then
        set -- --config "$MODDIR/etc/preflight.conf" "$@"
    fi
    "$PREFLIGHT" "$@" >>"$LOG" 2>&1
    preflight_rc=$?
    if [ "$preflight_rc" -ne 0 ]; then
        ds_log "service: ds-preflight refused the load (exit $preflight_rc)"
        ds_status '[已拦截] ds-preflight 未通过；本次开机未加载任何内核模块。'
        exit 0
    fi
else
    ds_log 'service: ds-preflight missing, refusing to load'
    ds_status '[加载失败] 缺少 ds-preflight；拒绝加载。'
    exit 0
fi

if ds_is_loaded droidspaces_ns; then
    ds_log 'service: droidspaces_ns is resident; refusing to stack droid_lkm (single backend rule)'
    ds_status '[已拦截] droidspaces_ns 已驻留；拒绝叠载 droid_lkm。'
    exit 0
fi

ds_guard_bump armed_seq || {
    ds_log 'service: cannot arm the sentinel, refusing to load'
    exit 0
}
sync

load_one() {
    _ds_name=$1
    _ds_expected=$2
    shift 2
    if ds_is_loaded "$_ds_name"; then
        ds_log "$_ds_name already loaded, skipping"
        return 0
    fi
    ds_log "loading $_ds_name"
    "$KSUD" insmod "$MODDIR/kernel/$_ds_name.ko" "$@" >>"$LOG" 2>&1
    _ds_rc=$?
    if [ "$_ds_rc" -ne 0 ]; then
        ds_log "$_ds_name failed with $_ds_rc"
        return 1
    fi
    if ! ds_is_loaded "$_ds_name"; then
        ds_log "$_ds_name did not appear in /proc/modules"
        return 1
    fi
    printf '%s\n' "$_ds_expected" >"$STATE_DIR/$_ds_name.sha256" 2>/dev/null
    return 0
}

if ! load_one droid_lkm "$DROID_HASH" syscall_entry=1 route=2; then
    ds_status '[加载失败] droid_lkm 未能加载；哨兵保持 armed，下次开机将自动熔断。'
    exit 1
fi
if ! load_one ds_ip6table_nat "$NAT_HASH"; then
    ds_status '[部分加载] IPv6 NAT 未能加载；哨兵保持 armed。'
    exit 1
fi
if ! load_one ds_devtmpfs "$DEVTMPFS_HASH" watch_devices=1; then
    ds_status '[部分加载] devtmpfs 未能加载；哨兵保持 armed。'
    exit 1
fi
if ! load_one ds_macvlan "$MACVLAN_HASH"; then
    ds_status '[部分加载] macvlan 未能加载；哨兵保持 armed。'
    exit 1
fi

ds_guard_bump ok_seq || ds_log 'service: cannot confirm the sentinel'
sync

ds_status '[已加载] PID/IPC、IPv6 NAT、devtmpfs 与 macvlan 已就绪。'
ds_log 'service: all four payloads resident'

ds_dmesg_watch >>"$LOG" 2>&1 &
exit 0
