#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Installer for the USER_NS + Docker addrtype + non-namespace helpers tier.
#
# The installer verifies the payloads and runs the preflight gates that do not
# depend on the current backend state, then stops.  It never loads a kernel
# module.  The default mode is L0: one boot-time preflight load with
# activate=0 that is unloaded again immediately.  Activation is manual only,
# through ds-userns-on.

[ "$KSU" = true ] || abort '! 请在 KernelSU 管理器中安装。'

MODDIR=$MODPATH
. "$MODDIR/common.sh"

case "$(uname -r)" in
6.18.21-android17-5-g284297031c53-abogki553682993-4k | \
    6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k) ;;
*) abort '! 内核版本不在支持列表中，未安装。' ;;
esac

check_hash() {
    actual=$(ds_sha256 "$MODPATH/$1")
    [ "$actual" = "$2" ] || abort "! $1 校验失败。"
}
check_hash kernel/droidspaces-ns-o1-fuse-pidref-v35-current.ko 4035fd1cb95e974abaffeedc9a6b66c06d53c03a2596a22a918e6c4fe16ad103
check_hash kernel/ds_xt_addrtype-kallrecon-g284-diag.ko 7d14cced4bbaf8eea00834fbed9fc749dcbe159c2abd8ea15af64beb14888e56
check_hash kernel/ds_ip6table_nat.ko bce12832bdad01c20443b924527de71673a4606d935e512b36dbe1f20b120279
check_hash kernel/ds_devtmpfs.ko db51aec1d59e26d6b0850d70e063282c7089abaeecbef955782a0ea071f00e13
check_hash kernel/ds_macvlan.ko f9c81d48e75168c27660f786228af8f0f92ae0a29e7425e75d2f796659f606cb

# KernelSU's busybox unzip does not restore the exec bit stored in the archive,
# so the payload arrives as 0644.  Make it executable before probing it;
# set_perm below still applies the final ownership and mode.
chmod 0755 "$MODPATH/bin/ds-preflight" 2>/dev/null
[ -x "$MODPATH/bin/ds-preflight" ] || abort '! 缺少 ds-preflight。'

# Same for the interactive entry points: KernelSU runs action.sh with `sh`, but
# the operator may also call the helpers directly, so they must be executable.
chmod 0755 "$MODPATH/action.sh" 2>/dev/null
chmod 0755 "$MODPATH/bin/ds-fix-container-systemd" 2>/dev/null
chmod 0755 "$MODPATH/bin/ds-guard" "$MODPATH/bin/ds-userns-on" "$MODPATH/bin/ds-ftun-guard" 2>/dev/null

# mode=l0 is the shipped default; an operator can switch it to off later.
printf 'l0\n' >"$MODPATH/mode"

set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/bin/ds-preflight" 0 0 0755
set_perm "$MODPATH/bin/ds-guard" 0 0 0755
set_perm "$MODPATH/bin/ds-userns-on" 0 0 0755
set_perm "$MODPATH/bin/ds-fix-container-systemd" 0 0 0755
set_perm "$MODPATH/bin/ds-ftun-guard" 0 0 0755
set_perm "$MODPATH/action.sh" 0 0 0755
set_perm "$MODPATH/customize.sh" 0 0 0755
set_perm "$MODPATH/post-fs-data.sh" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755
set_perm "$MODPATH/common.sh" 0 0 0755

ui_print '- 作者：ayyy7128 & PECABOO'
ui_print "- 内核检查通过：$(uname -r)"
ui_print '- 载荷：5 个 .ko（USER_NS v35 + ds_xt_addrtype + ds_ip6table_nat + ds_devtmpfs + ds_macvlan），全部 SHA-256 校验。'
ui_print '- 正在执行安装前预检（不会加载任何内核模块）……'
if "$MODPATH/bin/ds-preflight" --root "${DS_ROOT:-}" --config "$MODPATH/etc/preflight.conf" --no-backend-check \
    --payload "$MODPATH/kernel/droidspaces-ns-o1-fuse-pidref-v35-current.ko" \
    --payload-sha256 4035fd1cb95e974abaffeedc9a6b66c06d53c03a2596a22a918e6c4fe16ad103 \
    >"$MODPATH/preflight.log" 2>&1; then
    ui_print '- 预检通过：安装期闸门全部放行。'
else
    preflight_rc=$?
    ui_print "! 预检未通过（退出码 $preflight_rc），详见模块目录 preflight.log。"
    ui_print '! 为避免黑砖，安装已中止。'
    abort '! ds-preflight 拒绝安装。'
fi
ui_print '- 默认 mode=l0：开机 boot_completed 后做一次 L0 预检（activate=0）并立即卸载。'
ui_print '- 不会自动激活 USER_NS；在 KernelSU 模块列表点「运行」即可一键激活（action.sh）。'
ui_print '- 也可以手动执行 bin/ds-userns-on（会一次载入全部 5 个模块）。'
ui_print '- v1.2.6 已在内核层原生放行 PIDFD_GET_USER_NAMESPACE（根治 systemd 259 233/RUNTIME_DIRECTORY）；bin/ds-fix-container-systemd 保留作回退/旧容器 --revert 工具。'
ui_print '- 激活前：稳定档 xring_o1_droidspaces 若已安装必须禁用（未安装则直接放行）。'
ui_print '- 注意 ds_devtmpfs 为 [permanent]，载入后只能靠重启卸载。'
ui_print '- 熔断后恢复：bin/ds-guard reset（或在 KernelSU 里点「运行」查看熔断原因）。'
