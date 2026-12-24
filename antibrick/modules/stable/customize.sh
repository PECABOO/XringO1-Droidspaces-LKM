#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Installer for the stable anti-brick module.
#
# The installer verifies everything it can and then stops.  It never loads a
# kernel module: the first load happens in service.sh after boot_completed,
# behind the crash sentinel.  That is the whole point of the anti-brick build.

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
check_hash kernel/droid_lkm.ko 320604dbb7d34a7ab91ff297572f502463d9081ab42de1aef61dd57252a12ae0
check_hash kernel/ds_ip6table_nat.ko d6fb3d512cfe111f5af916551a87f7ccb3f538e7ce6791bc7edc2f392a5b47bf
check_hash kernel/ds_devtmpfs.ko d0dec51ba05aabe96ee1dc59ce9065426a528ac18e0ea83b806721d44967df0c
check_hash kernel/ds_macvlan.ko 7a88b8a47190b6a5dcb3931f55eba34dd1d251e73c63b42a7a42d266bd7c3f8c

# KernelSU's busybox unzip does not restore the exec bit stored in the archive,
# so the payload arrives as 0644.  Make it executable before probing it;
# set_perm below still applies the final ownership and mode.
chmod 0755 "$MODPATH/bin/ds-preflight" 2>/dev/null
[ -x "$MODPATH/bin/ds-preflight" ] || abort '! 缺少 ds-preflight。'
chmod 0755 "$MODPATH/bin/ds-guard" "$MODPATH/bin/ds-fix-container-systemd" "$MODPATH/bin/ds-ftun-guard" 2>/dev/null

set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/bin/ds-preflight" 0 0 0755
set_perm "$MODPATH/bin/ds-guard" 0 0 0755
set_perm "$MODPATH/bin/ds-fix-container-systemd" 0 0 0755
set_perm "$MODPATH/bin/ds-ftun-guard" 0 0 0755
set_perm "$MODPATH/customize.sh" 0 0 0755
set_perm "$MODPATH/post-fs-data.sh" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755
set_perm "$MODPATH/common.sh" 0 0 0755

ui_print '- 作者：ayyy7128 & PECABOO'
ui_print "- 内核检查通过：$(uname -r)"
# Gate 7 (single backend) is skipped at install time on purpose.
#
# An over-the-top upgrade starts from exactly the state gate 7 rejects: the
# previous stable release is still resident, so /proc/modules lists droid_lkm
# and the gate fails closed with DS_E_BACKEND (exit 16).  The operator then has
# to restart the device before the ZIP installs at all - a pointless detour:
# the installer never loads anything, and the mutual-exclusion decision belongs
# to the boot that actually loads.
#
# The boot-time gate is NOT weakened: service.sh still calls ds-preflight
# without --no-backend-check, right before the first load, so a competing
# backend (native PID namespaces, droidspaces_ns, a foreign pid namespace) is
# still refused there.  See the stable-upgrade cases in test-antibrick.sh.
ui_print '- 正在执行安装前预检（不会加载任何内核模块）……'
if "$MODPATH/bin/ds-preflight" --root "${DS_ROOT:-}" --no-backend-check --no-symbol-check \
    --payload "$MODPATH/kernel/droid_lkm.ko" \
    --payload-sha256 320604dbb7d34a7ab91ff297572f502463d9081ab42de1aef61dd57252a12ae0 \
    >"$MODPATH/preflight.log" 2>&1; then
    ui_print '- 预检通过：安装期闸门全部放行（后端互斥由开机 service.sh 把关）。'
else
    preflight_rc=$?
    ui_print "! 预检未通过（退出码 $preflight_rc），详见模块目录 preflight.log。"
    ui_print '! 为避免黑砖，安装已中止；请先修复预检报告的问题。'
    abort '! ds-preflight 拒绝安装。'
fi
ui_print '- 本次安装不会立即加载；开机 boot_completed 之后由 service.sh 加载。'
ui_print '- 旧版 droid_lkm 仍在运行时可直接覆盖刷入，无需先重启；后端互斥由开机预检判定。'
ui_print '- 若加载过程中断，下次开机 post-fs-data 会自动熔断并禁用本模块。'
ui_print '- 容器 systemd 233/RUNTIME_DIRECTORY 修复（全新 Ubuntu 26.04 等 systemd 259 容器）：bin/ds-fix-container-systemd <容器名>（--revert 撤销）。'
ui_print '- 恢复方式：root shell 执行 bin/ds-guard reset 或删除模块目录下的 disable。'
