#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# post-fs-data stage: crash sentinel only.
#
# This script never loads kernel code.  Its single job is to notice that the
# previous boot armed a load and never confirmed it, and to disable the module
# before anything else can run.  All loading happens in service.sh, after
# sys.boot_completed, behind the same sentinel.

MODDIR=${0%/*}
. "$MODDIR/common.sh"

ds_guard_init || exit 0

if [ -x "$MODDIR/bin/ds-ftun-guard" ]; then
    sh "$MODDIR/bin/ds-ftun-guard" --unload --root "$ROOT" >>"$LOG" 2>&1 || true
fi

if ds_breaker_check; then
    ds_log 'post-fs-data: breaker tripped, module disabled for this install'
    exit 0
fi

ds_status '[待加载] 本次开机尚未加载；等待 service 阶段在 boot_completed 之后执行。'
exit 0
