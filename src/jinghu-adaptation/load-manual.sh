#!/system/bin/sh
# Manual load only. This is deliberately not a KernelSU boot script.
set -eu
test "$(id -u)" = 0 || { echo 'Run this script through su.' >&2; exit 1; }
test "$(getprop ro.product.device)" = jinghu || { echo 'This build was tested only on jinghu.' >&2; exit 1; }
test "$(uname -r)" = '6.18.21-android17-5-g284297031c53-abogki553682993-4k' || { echo 'Kernel release differs from the tested target.' >&2; exit 1; }
if grep -q '^droid_lkm ' /proc/modules; then
    echo 'droid_lkm is already loaded. No action taken.'
    exit 0
fi
module_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
expected=8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e
actual=$(sha256sum "$module_dir/droid_lkm.ko")
test "${actual%% *}" = "$expected" || { echo 'Module hash mismatch.' >&2; exit 1; }
echo 'Loading the tested module. Its proc namespace hook holds a reference until reboot.'
insmod "$module_dir/droid_lkm.ko" syscall_entry=1 route=2
cat /proc/droid_lkm/features | tail -17
