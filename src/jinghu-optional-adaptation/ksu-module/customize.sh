#!/system/bin/sh
[ "$KSU" = true ] || abort '! 请在 KernelSU 管理器中安装。'

case "$(uname -r)" in
    6.18.21-android17-5-g284297031c53-abogki553682993-4k|\
    6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k) ;;
    *) abort '! 内核版本不在支持列表中，未安装。' ;;
esac
check_hash() {
    actual=$(sha256sum "$MODPATH/$1" 2>/dev/null | awk '{print $1}')
    [ "$actual" = "$2" ] || abort "! $1 校验失败。"
}
check_hash droid_lkm.ko 8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e
check_hash ds_ip6table_nat.ko bce12832bdad01c20443b924527de71673a4606d935e512b36dbe1f20b120279
check_hash ds_devtmpfs.ko db51aec1d59e26d6b0850d70e063282c7089abaeecbef955782a0ea071f00e13
check_hash ds_macvlan.ko f9c81d48e75168c27660f786228af8f0f92ae0a29e7425e75d2f796659f606cb

[ -x /data/adb/ksu/bin/ksud ] || [ -x /data/adb/ksud ] || abort '! 未找到 KernelSU ksud。'
set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/customize.sh" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755
ui_print '- 作者：@ayyy7128'
ui_print "- 内核检查通过：$(uname -r)"
ui_print '- 不校验机型和设备树；仅匹配两条完整内核串。'
ui_print '- 正在立即加载内核模块；以后开机也会自动加载。'
if /system/bin/sh "$MODPATH/service.sh" --install; then
    ui_print '- 四个内核模块均已就绪；现在打开 Droidspaces 下拉刷新即可，无需重启。'
else
    load_result=$?
    if [ "$load_result" -eq 10 ]; then
        ui_print '- 本次开机已有旧版或来源未记录的模块驻留，已保存新版文件。'
        ui_print '- 请重启一次切换新版，之后刷新 Droidspaces。'
    else
        ui_print "! 即时加载未通过（返回 $load_result）；安装文件已保留，请查看 load.log。"
        ui_print '! 若已有部分模块加载，请重启后重试并保留日志。'
    fi
fi
ui_print '- PID/IPC 与 devtmpfs 模块成功加载后驻留至重启。'
