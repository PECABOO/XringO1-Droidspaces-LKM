#!/system/bin/sh
umask 077
MODDIR=${0%/*}
KSUD=/data/adb/ksu/bin/ksud
[ -x "$KSUD" ] || KSUD=/data/adb/ksud
LOG="$MODDIR/load.log"
exec >> "$LOG" 2>&1

log() { printf '[玄戒O1 Droidspaces支持] %s %s\n' "$(date '+%F %T' 2>/dev/null)" "$*"; }
fail() { log "失败：$*"; exit 1; }
DROID_HASH=8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e
NAT_HASH=bce12832bdad01c20443b924527de71673a4606d935e512b36dbe1f20b120279
DEVTMPFS_HASH=db51aec1d59e26d6b0850d70e063282c7089abaeecbef955782a0ea071f00e13
MACVLAN_HASH=f9c81d48e75168c27660f786228af8f0f92ae0a29e7425e75d2f796659f606cb
STATE_DIR=/dev/.xring_o1_droidspaces

case "$(uname -r)" in
    6.18.21-android17-5-g284297031c53-abogki553682993-4k|\
    6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k) ;;
    *) fail '内核版本不在支持列表中，已停止加载。' ;;
esac
check_hash() {
    actual=$(sha256sum "$MODDIR/$1" 2>/dev/null | awk '{print $1}')
    test "$actual" = "$2" || fail "$1 哈希不匹配。"
}
check_hash droid_lkm.ko "$DROID_HASH"
check_hash ds_ip6table_nat.ko "$NAT_HASH"
check_hash ds_devtmpfs.ko "$DEVTMPFS_HASH"
check_hash ds_macvlan.ko "$MACVLAN_HASH"
test -x "$KSUD" || fail '未找到 ksud。'
mkdir -p "$STATE_DIR" || fail '无法创建本次开机的加载记录目录。'
chmod 0700 "$STATE_DIR" || fail '无法保护加载记录目录。'
mkdir "$STATE_DIR/lock" 2>/dev/null || fail '另一个加载进程正在运行，请稍后重试。'
trap 'rmdir "$STATE_DIR/lock" 2>/dev/null' 0

is_loaded() { grep -q "^$1 " /proc/modules; }
# Markers live in /dev and disappear on reboot. Never attribute a new on-disk
# payload to an unknown or older module already resident in the kernel.
for entry in "droid_lkm:$DROID_HASH" "ds_ip6table_nat:$NAT_HASH" "ds_devtmpfs:$DEVTMPFS_HASH" "ds_macvlan:$MACVLAN_HASH"; do
    name=${entry%%:*}
    expected=${entry#*:}
    if is_loaded "$name" && test "$(cat "$STATE_DIR/$name.sha256" 2>/dev/null)" != "$expected"; then
        log "$name 已加载旧版或来源未记录；本次仅保存安装文件，重启后自动加载新版。"
        exit 10
    fi
done

load_one() {
    name=$1
    expected=$2
    shift 2
    if is_loaded "$name"; then
        log "$name 同一载荷已加载，跳过。"
        return 0
    fi
    log "开始加载 $name。"
    "$KSUD" insmod "$MODDIR/$name.ko" "$@"
    result=$?
    test "$result" -eq 0 || fail "$name 加载失败，ksud 返回 $result。"
    is_loaded "$name" || fail "$name 未出现在 /proc/modules。"
    printf '%s\n' "$expected" > "$STATE_DIR/$name.sha256" || fail "$name 加载成功，但写入加载记录失败。"
    log "$name 加载成功。"
}

log "内核版本和模块哈希检查通过：$(uname -r)"
load_one droid_lkm "$DROID_HASH" syscall_entry=1 route=2
load_one ds_ip6table_nat "$NAT_HASH"
load_one ds_devtmpfs "$DEVTMPFS_HASH" watch_devices=1
load_one ds_macvlan "$MACVLAN_HASH"
test "$(cat /sys/module/ds_devtmpfs/parameters/ready 2>/dev/null)" = Y || fail 'devtmpfs 未就绪。'
test "$(cat /sys/module/ds_devtmpfs/parameters/errors 2>/dev/null)" = 0 || fail 'devtmpfs 初始化报告错误。'
test "$(cat /sys/module/ds_macvlan/version 2>/dev/null)" = 1.1.0 || fail 'macvlan 模块版本不符。'
log '全部四个模块已加载；PID/IPC 与 devtmpfs 将驻留至重启。'
log '在 Droidspaces 首页下拉刷新内核能力缓存后再启动容器。'
