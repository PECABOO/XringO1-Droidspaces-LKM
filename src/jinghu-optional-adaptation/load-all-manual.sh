#!/system/bin/sh
# Manual loading only, never install this as a KernelSU boot service.
set -eu
test "$(id -u)" = 0 || { echo 'Run through su.' >&2; exit 1; }
# No product/device gate: the kernel release and the BTF digest below are the
# only identifiers that decide whether these payloads may be loaded.
test "$(uname -r)" = '6.18.21-android17-5-g284297031c53-abogki553682993-4k' || { echo 'Wrong kernel release.' >&2; exit 1; }
btf=$(sha256sum /sys/kernel/btf/vmlinux)
test "${btf%% *}" = 12d583a3afc87e1929df179977c8f8e6de8789afd521acdf99fafcad6c93b79d || { echo 'Kernel BTF differs from the tested device.' >&2; exit 1; }
base=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if test -d "$base/artifacts"; then payload="$base/artifacts"; else payload="$base"; fi
check_hash() {
    actual=$(sha256sum "$payload/$1")
    test "${actual%% *}" = "$2" || { echo "Hash mismatch: $1" >&2; exit 1; }
}
check_hash droid_lkm.ko 8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e
check_hash ds_ip6table_nat.ko bce12832bdad01c20443b924527de71673a4606d935e512b36dbe1f20b120279
check_hash ds_devtmpfs.ko db51aec1d59e26d6b0850d70e063282c7089abaeecbef955782a0ea071f00e13
KSUD=/data/adb/ksud
test -x "$KSUD" || KSUD=/data/adb/ksu/bin/ksud
test -x "$KSUD" || { echo 'ksud not found; a KernelSU root shell is required.' >&2; exit 1; }
if ! grep -q '^droid_lkm ' /proc/modules; then
    "$KSUD" insmod "$payload/droid_lkm.ko" syscall_entry=1 route=2
fi
if ! grep -q '^ds_ip6table_nat ' /proc/modules; then
    "$KSUD" insmod "$payload/ds_ip6table_nat.ko"
fi
if ! grep -q '^ds_devtmpfs ' /proc/modules; then
    "$KSUD" insmod "$payload/ds_devtmpfs.ko" device_test=1 watch_devices=1
fi
test "$(cat /sys/module/ds_devtmpfs/parameters/ready)" = Y
test "$(cat /sys/module/ds_devtmpfs/parameters/errors)" = 0
echo 'PID/IPC, IPv6 NAT and devtmpfs are loaded. PID/IPC and devtmpfs remain until reboot.'
echo 'Refresh the Droidspaces home page to update its cached capabilities.'
DS_NO_PROXY=1 /data/local/Droidspaces/bin/droidspaces --json check
