#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Uninstall cleanup for the USER_NS tier.  Loaded kernel code is never
# unloaded here; the payloads stay resident until the next boot.
#
# Note on ds_devtmpfs: it is built with [permanent], i.e. it cannot be removed
# with rmmod at all.  Uninstalling this module therefore does NOT free it; only
# a full restart does.  Nothing else in the tier is permanent.

ROOT=${DS_ROOT:-}
GUARD_DIR=${DS_GUARD_DIR:-$ROOT/data/adb/ds_guard/userns}
STATE_DIR=${DS_STATE_DIR:-$ROOT/dev/.xring_o1_droidspaces/userns}

ui_print '- 正在清理增强档守护状态目录。'
rm -rf "$GUARD_DIR" 2>/dev/null
rm -rf "$STATE_DIR" 2>/dev/null
rmdir "$ROOT/data/adb/ds_guard" 2>/dev/null || true
rmdir "$ROOT/dev/.xring_o1_droidspaces" 2>/dev/null || true
sync
ui_print '- 已清理 /data/adb/ds_guard/userns 与 /dev/.xring_o1_droidspaces/userns（不影响稳定档状态）。'
ui_print '- 已加载的 USER_NS / addrtype / ip6table_nat / macvlan 代码会驻留到下次开机。'
ui_print '- ds_devtmpfs 为 [permanent]：rmmod 无法卸载，只能靠重启释放。'
ui_print '- 本脚本不会尝试卸载内核代码。'
