#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# Uninstall cleanup.  Loaded kernel code is never unloaded here: the payloads
# stay resident until the next boot, which is the only safe teardown for a
# namespace backend.

ROOT=${DS_ROOT:-}
GUARD_DIR=${DS_GUARD_DIR:-$ROOT/data/adb/ds_guard/stable}
STATE_DIR=${DS_STATE_DIR:-$ROOT/dev/.xring_o1_droidspaces/stable}

ui_print '- 正在清理稳定档守护状态目录。'
rm -rf "$GUARD_DIR" 2>/dev/null
rm -rf "$STATE_DIR" 2>/dev/null
rmdir "$ROOT/data/adb/ds_guard" 2>/dev/null || true
rmdir "$ROOT/dev/.xring_o1_droidspaces" 2>/dev/null || true
sync
ui_print '- 已清理 /data/adb/ds_guard/stable 与 /dev/.xring_o1_droidspaces/stable（不影响增强档状态）。'
ui_print '- 已加载的内核模块会驻留到下次开机；本脚本不会尝试卸载内核代码。'
