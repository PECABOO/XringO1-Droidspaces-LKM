#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Shared helpers for the anti-brick KernelSU modules.
#
# Every device path is written as "$ROOT/..." so the whole boot flow can be
# replayed on a PC against a mock tree (DS_ROOT=/path/to/mock).  On a device
# DS_ROOT is empty and the paths are absolute.
#
# This file must never load kernel code: only service.sh and the explicit
# ds-userns-on CLI are allowed to talk to the KernelSU loader.

ROOT=${DS_ROOT:-}
MODDIR=${MODDIR:-${0%/*}}
GUARD_DIR=${DS_GUARD_DIR:-$ROOT/data/adb/ds_guard/userns}
STATE_DIR=${DS_STATE_DIR:-$ROOT/dev/.xring_o1_droidspaces/userns}
LOG=$MODDIR/load.log

ds_ksud() {
    if [ -n "${DS_KSUD:-}" ]; then
        printf '%s\n' "$DS_KSUD"
        return 0
    fi
    for candidate in "$ROOT/data/adb/ksud" "$ROOT/data/adb/ksu/bin/ksud"; do
        if [ -x "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

# Locate the Droidspaces CLI.  DS_DROIDSPACES overrides the search, which is
# what the PC-side simulation and the unit tests use.
ds_droidspaces() {
    if [ -n "${DS_DROIDSPACES:-}" ]; then
        printf '%s\n' "$DS_DROIDSPACES"
        return 0
    fi
    for candidate in "$ROOT/data/local/Droidspaces/bin/droidspaces" \
        "$ROOT/usr/bin/droidspaces" "$ROOT/usr/local/bin/droidspaces"; do
        if [ -x "$candidate" ]; then
            printf '%s\n' "$candidate"
            return 0
        fi
    done
    return 1
}

ds_now() {
    date '+%Y-%m-%d %H:%M:%S' 2>/dev/null || printf 'unknown-time'
}

ds_log() {
    printf '[%s] %s\n' "$(ds_now)" "$*" >>"$LOG" 2>/dev/null
}

ds_say() {
    printf '%s\n' "$*"
    ds_log "$*"
}

# Publish the human readable state in status.txt (and the module description
# when ksud is available).  Never fatal.
ds_status() {
    _ds_msg=$1
    printf '%s\n' "$_ds_msg" >"$MODDIR/status.txt" 2>/dev/null
    _ds_ksud=$(ds_ksud 2>/dev/null) || _ds_ksud=
    if [ -n "$_ds_ksud" ]; then
        "$_ds_ksud" module config set --temp override.description "$_ds_msg" \
            >/dev/null 2>&1 || true
    fi
}

# Publish the L1 activation state: which of the five payloads are resident.
# Used by ds-userns-on after a successful activation and by service.sh when it
# finds the payload already resident after a soft restart, so status.txt never
# falls back to a less informative line once L1 is live.
ds_status_active() {
    _ds_res=
    _ds_miss=
    _ds_n=0
    for _ds_m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do
        if ds_is_loaded "$_ds_m"; then
            _ds_res="$_ds_res $_ds_m"
            _ds_n=$((_ds_n + 1))
        else
            _ds_miss="$_ds_miss $_ds_m"
        fi
    done
    ds_status "[已激活] L1 USER_NS 已激活（${_ds_n}/5 模块驻留：${_ds_res# }）。${_ds_miss:+未驻留：${_ds_miss# }。}ds_devtmpfs 为 [permanent]，仅重启可卸载。"
}

# Publish the L0 standby state: the payload passed the L0 preflight and stays
# resident with activate=0 (no hook installed, rmmod-safe) so that
# ds-userns-on can promote it in place instead of scanning KallRecon again.
ds_status_standby() {
    ds_status '[待命] L0 预检通过，USER_NS 载荷以 activate=0 驻留待命（未安装任何 hook，可直接 rmmod）。执行 ds-userns-on 可原地晋升为 L1（无需二次 KallRecon 扫描）。'
}

# ---------------------------------------------------------------------------
# In-place L0 -> L1 promotion of droidspaces_ns
#
# A payload loaded with activate=0 userns_device_test=1 stays resident in
# "standby": every hook entry is already resolved and validated in memory and
# not a single byte has been patched.  Its module parameter
# /sys/module/droidspaces_ns/parameters/activate (0600, root only) reports
#
#   standby   L0 preflight passed, nothing patched, rmmod-safe, promotable
#   active    L1 hooks installed, module pinned for the life of the kernel
#   failed    a promotion was attempted and rolled back; rmmod-safe
#   N / Y     legacy payload whose parameter is a plain read-only bool
#
# ds_ns_promote_write() is the only kernel-interface primitive.  The PC
# simulation in test-antibrick.sh replaces it with a mock that flips the
# mock state; everything else here is real code under test.
# ---------------------------------------------------------------------------

ds_ns_state() {
    _ds_state=$(tr -d ' \t\r\n' <"$ROOT/sys/module/droidspaces_ns/parameters/activate" 2>/dev/null)
    printf '%s\n' "${_ds_state:-unknown}"
}

ds_ns_promote_write() {
    printf '1\n' >"$ROOT/sys/module/droidspaces_ns/parameters/activate" 2>/dev/null
}

# Refcount of a resident module.  /proc/modules prints "name SIZE [users,]
# REFCOUNT|- Live 0xADDR": the size is field 2 and the refcount follows the
# optional user list, printed as "-" when zero.  A promoted payload is
# pinned by the kernel and therefore reports >= 1.
ds_module_refcount() {
    awk -v _m="$1" '$1 == _m {
        for (i = 3; i < NF; i++) {
            if ($i == "-") { print 0; exit }
            if ($i ~ /^[0-9]+$/) { print $i; exit }
        }
        print 0; exit
    }' "$ROOT/proc/modules" 2>/dev/null
}

# Unload the standby payload.  The kernel refuses (and this returns 1) when
# the module is pinned, so an active payload is never removed by mistake.
ds_ns_rmmod() {
    rmmod droidspaces_ns >>"$LOG" 2>&1 || ds_log 'rmmod droidspaces_ns reported an error'
    ! ds_is_loaded droidspaces_ns
}

ds_sha256() {
    sha256sum "$1" 2>/dev/null | awk '{print $1}'
}

# ds_check_payload <file> <expected-sha256>
ds_check_payload() {
    _ds_actual=$(ds_sha256 "$1")
    [ -n "$_ds_actual" ] && [ "$_ds_actual" = "$2" ]
}

ds_is_loaded() {
    grep -q "^$1 " "$ROOT/proc/modules" 2>/dev/null
}

ds_boot_completed() {
    if [ -n "$ROOT" ]; then
        [ "$(cat "$ROOT/dev/.ds_boot_completed" 2>/dev/null)" = 1 ]
    else
        [ "$(getprop sys.boot_completed 2>/dev/null)" = 1 ]
    fi
}

# Wait for sys.boot_completed=1.  DS_BOOT_TIMEOUT bounds the wait in seconds.
ds_wait_boot_completed() {
    _ds_timeout=${DS_BOOT_TIMEOUT:-180}
    _ds_i=0
    while [ "$_ds_i" -lt "$_ds_timeout" ]; do
        if ds_boot_completed; then
            return 0
        fi
        sleep 1
        _ds_i=$((_ds_i + 1))
    done
    return 1
}

# ---------------------------------------------------------------------------
# Guard bookkeeping
#
# armed_seq is bumped immediately before a load is attempted, ok_seq only
# after the payload is verified resident.  armed_seq > ok_seq therefore means
# "the last boot died inside a load", which post-fs-data.sh turns into a
# permanent disable for that install.
# ---------------------------------------------------------------------------

ds_guard_write() {
    _ds_tmp="$GUARD_DIR/.$1.tmp.$$"
    printf '%s\n' "$2" >"$_ds_tmp" && sync && mv -f "$_ds_tmp" "$GUARD_DIR/$1" && sync
}

ds_guard_init() {
    mkdir -p "$GUARD_DIR" 2>/dev/null || return 1
    chmod 0700 "$GUARD_DIR" 2>/dev/null
    [ -f "$GUARD_DIR/armed_seq" ] || ds_guard_write armed_seq 0 || return 1
    [ -f "$GUARD_DIR/ok_seq" ] || ds_guard_write ok_seq 0 || return 1
    return 0
}

ds_guard_get() {
    _ds_v=$(cat "$GUARD_DIR/$1" 2>/dev/null)
    case "$_ds_v" in
    '' | *[!0-9]*) _ds_v=0 ;;
    esac
    printf '%s\n' "$_ds_v"
}

ds_guard_bump() {
    ds_guard_init || return 1
    _ds_v=$(ds_guard_get "$1")
    _ds_v=$((_ds_v + 1))
    ds_guard_write "$1" "$_ds_v"
}

# Returns 0 when the sentinel tripped (and the module is now disabled),
# 1 when the previous boot ended cleanly.
ds_breaker_check() {
    ds_guard_init || return 1
    _ds_armed=$(ds_guard_get armed_seq)
    _ds_ok=$(ds_guard_get ok_seq)
    if [ "$_ds_armed" -le "$_ds_ok" ]; then
        return 1
    fi
    {
        printf 'TRIP at %s (breaker tripped)\n' "$(ds_now)"
        printf 'armed_seq=%s ok_seq=%s\n' "$_ds_armed" "$_ds_ok"
        printf 'The previous boot armed a kernel module load that never\n'
        printf 'completed.  This install is disabled until an operator runs\n'
        printf '"ds-guard reset" from a root shell.\n'
    } >>"$GUARD_DIR/breaker.log" 2>/dev/null
    : >"$MODDIR/disable"
    sync
    ds_status '[已熔断] 上次开机在加载内核模块时中断；本模块已自动禁用，需手动 ds-guard reset。'
    return 0
}

# ---------------------------------------------------------------------------
# Lock with stale-PID reclaim
# ---------------------------------------------------------------------------

ds_lock_acquire() {
    mkdir -p "$STATE_DIR" 2>/dev/null || return 1
    chmod 0700 "$STATE_DIR" 2>/dev/null
    _ds_try=0
    while [ "$_ds_try" -lt 3 ]; do
        if mkdir "$STATE_DIR/lock" 2>/dev/null; then
            printf '%s\n' "$$" >"$STATE_DIR/lock/pid"
            return 0
        fi
        _ds_holder=$(cat "$STATE_DIR/lock/pid" 2>/dev/null)
        if [ -n "$_ds_holder" ] && kill -0 "$_ds_holder" 2>/dev/null; then
            ds_log "lock held by live pid $_ds_holder"
            return 1
        fi
        ds_log "reclaiming stale lock (holder=${_ds_holder:-none})"
        rm -rf "$STATE_DIR/lock"
        _ds_try=$((_ds_try + 1))
    done
    return 1
}

ds_lock_release() {
    rm -rf "$STATE_DIR/lock" 2>/dev/null
}

# ---------------------------------------------------------------------------
# Post-load watchdog
# ---------------------------------------------------------------------------

ds_stop_containers() {
    _ds_bin=$(ds_droidspaces 2>/dev/null) || return 0
    # v7.3.0: a bare `stop` stops every running container; `--all` is not a
    # valid option there.  Try both spellings so the watchdog keeps working
    # across Droidspaces releases.
    DS_NO_PROXY=1 "$_ds_bin" stop >/dev/null 2>&1 && return 0
    DS_NO_PROXY=1 "$_ds_bin" stop --all >/dev/null 2>&1 || true
}

# Scan incremental dmesg with a multi-line sliding context window so ARM64
# Oops/BUG/kCFI/pernet/rstat/ftun traces spanning multiple lines are caught.
ds_dmesg_watch() {
    _ds_deadline=$(( $(date +%s 2>/dev/null || echo 0) + ${DS_WATCH_SECONDS:-600} ))
    _ds_base=$(dmesg 2>/dev/null | wc -l | awk '{print $1}')
    case "$_ds_base" in
    '' | *[!0-9]*) _ds_base=0 ;;
    esac
    while :; do
        _ds_now_ts=$(date +%s 2>/dev/null || echo 0)
        [ "$_ds_now_ts" -ge "$_ds_deadline" ] && return 0
        _ds_total=$(dmesg 2>/dev/null | wc -l | awk '{print $1}')
        case "$_ds_total" in
        '' | *[!0-9]*) _ds_total=0 ;;
        esac
        [ "$_ds_total" -lt "$_ds_base" ] && _ds_base=0
        _ds_hit=$(dmesg 2>/dev/null | awk -v base="$_ds_base" -v win=25 \
            -v err_re='BUG:|Oops|general protection fault|Unable to handle kernel|WARNING: CPU|refcount_t|use-after-free|slab corruption|CFI failure|Kernel panic' \
            -v mod_re='droid_lkm|droidspaces|ds_userns|ds_devtmpfs|ds_macvlan|ds_xt_addrtype|ds_ip6table_nat|css_rstat_flush|ftun|pernet' '
            NR <= base { next }
            {
                lines[NR] = $0
                if ($0 ~ err_re) err_seen = NR
                if ($0 ~ mod_re) mod_seen = NR
                if (err_seen && mod_seen && (NR - err_seen) <= win && (NR - mod_seen) <= win) {
                    start = (err_seen < mod_seen ? err_seen : mod_seen) - 2
                    if (start <= base) start = base + 1
                    for (i = start; i <= NR; i++) {
                        if (i in lines) print lines[i]
                    }
                    exit 0
                }
                old = NR - (win + 5)
                if (old in lines) delete lines[old]
            }
        ')
        if [ -n "$_ds_hit" ]; then
            printf '%s\n' "$_ds_hit" >>"$GUARD_DIR/dmesg.log" 2>/dev/null
            : >"$MODDIR/disable"
            sync
            ds_stop_containers
            ds_status '[已熔断] 加载后内核日志出现异常；模块已自动禁用并停止容器。'
            return 1
        fi
        sleep 15
    done
}
