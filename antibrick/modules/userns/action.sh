#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# action.sh - the KernelSU "运行" (action) button for the USER_NS anti-brick
# tier.
#
# KernelSU runs this file as root with the module directory as the working
# directory when the operator taps "运行" in the module list.  It is the only
# interactive entry point of the module, and it decides between three states in
# this order:
#
#   1. breaker tripped   disable present AND armed_seq > ok_seq
#                        -> print the reason, the breaker.log tail and the
#                           recovery command.  Never loads anything.
#   2. not active        droidspaces_ns absent, or resident in L0 standby
#                        (mode=standby left it loaded with activate=0 and no
#                        hook installed)
#                        -> call bin/ds-userns-on (the only activation path,
#                           which promotes a standby payload in place) and
#                           print a droidspaces check summary.
#   3. active            droidspaces_ns resident
#                        -> print the five-payload residency, the sentinel
#                           counters and status.txt.  Never loads again.
#
# This file is pure mksh/toybox: no bashisms, no arrays, no `local`, no
# `read -d`, and it never restarts the device.

case "$0" in
*/*) MODDIR=${0%/*} ;;
*) MODDIR=$(pwd) ;;
esac
. "$MODDIR/common.sh"

VERSION=$(sed -n 's/^version=//p' "$MODDIR/module.prop" 2>/dev/null)

PAYLOADS='droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan'

hr() {
    printf '%s\n' '------------------------------------------------------------'
}

say() {
    printf '%s\n' "$*"
    ds_log "action: $*"
}

# Print a compact "N/M passed" summary of `droidspaces check` plus the names of
# the missing features.  Never fatal: the check binary may be absent on a
# device where Droidspaces is not installed yet.
check_summary() {
    _bin=$(ds_droidspaces 2>/dev/null) || {
        say 'droidspaces 未找到，跳过能力自检。'
        return 0
    }
    _out=$("$_bin" check 2>&1)
    # `droidspaces check` ends with a "✓ All required features found!" summary
    # line; it is not a feature, so it must not inflate the 35/35 count.
    _ok=$(printf '%s\n' "$_out" | grep '✓' | grep -vc 'All required features' || true)
    _bad=$(printf '%s\n' "$_out" | grep -c '✗' || true)
    _total=$((_ok + _bad))
    say "droidspaces check：${_ok}/${_total} 通过，缺失 ${_bad} 项"
    if [ "$_bad" -gt 0 ]; then
        printf '%s\n' "$_out" | grep '✗' | sed 's/^/  /'
    fi
}

hr
say "玄戒O1 Droidspaces USER_NS 防砖档 ${VERSION:-unknown}"
hr

ds_guard_init >/dev/null 2>&1

armed=$(ds_guard_get armed_seq)
ok=$(ds_guard_get ok_seq)
disabled=0
if [ -f "$MODDIR/disable" ]; then
    disabled=1
fi

# ---------------------------------------------------------------------------
# State 1a: the sentinel tripped.  This is the anti-brick path: the previous
# boot armed a load and never confirmed it, so post-fs-data.sh disabled the
# module.  Loading again here would defeat the whole design.
# ---------------------------------------------------------------------------
if [ "$disabled" = 1 ] && [ "$armed" -gt "$ok" ]; then
    say '状态：已熔断（上次开机在加载内核模块时中断，模块已自动禁用）'
    say "armed_seq=${armed}  ok_seq=${ok}  （armed_seq > ok_seq）"
    say "disable 文件：$MODDIR/disable"
    hr
    say 'breaker.log 摘要：'
    if [ -f "$GUARD_DIR/breaker.log" ]; then
        tail -n 20 "$GUARD_DIR/breaker.log" | sed 's/^/  /'
    else
        say '  （breaker.log 不存在）'
    fi
    hr
    say '本次不会加载任何内核模块。'
    say '确认设备稳定后，在 root shell 里执行：'
    say "  sh $MODDIR/bin/ds-guard reset"
    say '然后再次点击「运行」即可一键激活。'
    exit 1
fi

# ---------------------------------------------------------------------------
# State 1b: disabled by hand (KernelSU toggle) with a clean sentinel.  Not a
# breaker event, but still not a reason to load anything behind the operator's
# back.
# ---------------------------------------------------------------------------
if [ "$disabled" = 1 ]; then
    say '状态：模块已被禁用（disable 存在，但哨兵未熔断）'
    say '这通常是你在 KernelSU 管理器里手动关闭了模块。'
    say '请先在管理器里重新启用模块，或执行：'
    say "  rm -f $MODDIR/disable"
    say '本次不会加载任何内核模块。'
    exit 1
fi

# ---------------------------------------------------------------------------
# State 3: already active.  Print the state, load nothing.  A payload that is
# resident but still in L0 standby is not active: fall through to state 2 so
# ds-userns-on promotes it in place.
# ---------------------------------------------------------------------------
NS_STATE=
if ds_is_loaded droidspaces_ns; then
    NS_STATE=$(ds_ns_state)
fi
if [ -n "$NS_STATE" ] && { [ "$NS_STATE" = active ] || [ "$NS_STATE" = Y ]; }; then
    say '状态：已激活（droidspaces_ns 已驻留）'
    hr
    n=0
    for m in $PAYLOADS; do
        if ds_is_loaded "$m"; then
            printf '  [✓] %-16s 驻留\n' "$m"
            n=$((n + 1))
        else
            printf '  [ ] %-16s 未驻留\n' "$m"
        fi
    done
    hr
    say "驻留：${n}/5"
    say "armed_seq=${armed}  ok_seq=${ok}"
    say "status.txt：$(cat "$MODDIR/status.txt" 2>/dev/null)"
    say '已激活态不会重复加载；需要重新加载请重启设备后再点击「运行」。'
    check_summary
    exit 0
fi

# ---------------------------------------------------------------------------
# State 2: not active.  Delegate to ds-userns-on, which owns every gate
# (root, single backend, eight preflight gates, sentinel, hash checks).
# ---------------------------------------------------------------------------
if [ -n "$NS_STATE" ]; then
    say "状态：L0 待命（droidspaces_ns 已驻留，activate=$NS_STATE，未安装 hook）"
    say '正在调用 bin/ds-userns-on 原地晋升为 L1，并载入其余 4 个模块……'
else
    say '状态：未激活（droidspaces_ns 未驻留）'
    say '正在调用 bin/ds-userns-on 激活 5 个模块……'
fi
hr
# Read the armed counter before and after the call: only an actual increment
# means the kernel payload was armed.  ds-userns-on can fail before arming
# (root check, single-backend rule, payload hash gates, ds-preflight), and in
# that case claiming "the sentinel stays armed" would be a lie that sends the
# operator hunting for a breaker event that can never happen.
armed_before=$(ds_guard_get armed_seq)
sh "$MODDIR/bin/ds-userns-on"
rc=$?
armed_after=$(ds_guard_get armed_seq)
hr

if [ "$rc" -ne 0 ]; then
    say "激活失败（ds-userns-on 退出码 $rc）。"
    if [ "$armed_after" -gt "$armed_before" ]; then
        say '哨兵保持 armed，下次开机会自动熔断以保护设备。'
        say '排查原因后可执行 ds-guard reset 清除哨兵。'
    else
        say '哨兵未 arm（尚未加载内核载荷，下次开机不会触发熔断）。'
        say '失败发生在哈希校验或预检阶段；修复原因后直接重新点击「运行」即可，无需 ds-guard reset。'
    fi
    exit "$rc"
fi

say '激活完成。'
check_summary
say "status.txt：$(cat "$MODDIR/status.txt" 2>/dev/null)"
exit 0
