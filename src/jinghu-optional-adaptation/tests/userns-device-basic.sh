#!/system/bin/sh
set -eu

test "$(id -u)" -eq 2000
/system/bin/unshare -U -r /system/bin/sh -c '
    set -eu
    test "$(id -u)" -eq 0
    test "$(id -g)" -eq 0
    readlink /proc/self/ns/user
    test "$(cat /proc/self/uid_map)" = "         0       2000          1"
    test "$(cat /proc/self/gid_map)" = "         0       2000          1"
    test ! -r /data/local/tmp/droidspaces-userns-o1/host-secret
    echo UNPRIVILEGED_USERNS_MAP_AND_DAC_PASS
'
