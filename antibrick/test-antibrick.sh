#!/bin/bash
# PC-side end-to-end simulation of the anti-brick boot flow.
#
# The whole module is replayed against a mock device tree: no real /proc, /sys
# or /data is touched, no kernel module is loaded, and the device is never restarted.
# The sequence is the one that matters for brick safety:
#
#   1. normal boot            -> sentinel armed then confirmed, payloads load
#   2. crash during load      -> armed_seq > ok_seq, nothing confirmed
#   3. next post-fs-data      -> breaker trips, disable file created
#   4. ds-guard reset         -> disable removed, counters cleared
#   5. soft restart           -> payload already resident, idempotent skip
#   6. userns L0 preflight    -> activate=0 load then immediate unload
#   7. userns L1 activation   -> five payloads, status.txt refreshed, no stub
#   6d. userns L0 standby      -> activate=0 stays resident; ds-userns-on
#                               promotes it in place (no second insmod);
#                               kernel rejection / legacy / failed fall back
#   6e. T54-1/T54-3 opt-in     -> ds-userns-on keeps ds_fuse_child_passthrough=0
#                               and ds_userns_overlayfs=0 by default; flags /
#                               env vars pass 1; standby reloads on opt-in
#
# SPDX-License-Identifier: GPL-2.0-only
set -u

HERE=$(cd -- "$(dirname -- "$0")" && pwd)
ROOT=$HERE
# Repository root (this script lives in <repo>/antibrick/): the patches/
# directory and dist/ archives hang off the repository root, not off
# antibrick/, so every reference below must go through $REPO.
REPO=$(cd -- "$ROOT/.." && pwd)
HOST_PREFLIGHT=$ROOT/ds-preflight/build/ds-preflight-host
mkdir -p "$ROOT/.work"
WORK=$(mktemp -d "$ROOT/.work/antibrick.XXXXXX") || exit 1
trap 'rm -rf "$WORK"' EXIT

PASS=0
FAIL=0
SKIP=0
CASE=

ok() { PASS=$((PASS + 1)); }
bad() {
    FAIL=$((FAIL + 1))
    printf 'FAIL [%s] %s\n' "$CASE" "$*" >&2
}
# skip <reason>: the checked artefact (dist/ archive, pristine external LKM
# source tree, prebuilt payload) does not exist in a fresh clone.  Counted as
# SKIP, never as FAIL, and never changes the exit code.
skip() {
    SKIP=$((SKIP + 1))
    printf 'SKIP [%s] %s\n' "$CASE" "$*" >&2
}
check() {
    local desc=$1
    shift
    if "$@"; then ok; else bad "$desc"; fi
}
expect_eq() {
    if [ "$1" = "$2" ]; then ok; else bad "got '$1', want '$2'"; fi
}

[ -x "$HOST_PREFLIGHT" ] || {
    echo "missing $HOST_PREFLIGHT (run make -C ds-preflight host)" >&2
    exit 1
}

# ---------------------------------------------------------------------------
# Mock device tree
# ---------------------------------------------------------------------------
MOCK=$WORK/root
REL=6.18.21-android17-5-g284297031c53-abogki553682993-4k

new_mock() {
    rm -rf "$MOCK"
    mkdir -p "$MOCK/proc/sys/kernel" "$MOCK/proc/self/ns" "$MOCK/sys/kernel/btf" \
        "$MOCK/sys/fs/selinux" "$MOCK/sys/module" "$MOCK/dev" "$MOCK/data/adb" \
        "$MOCK/data/adb/modules/xring_o1_droidspaces" "$MOCK/bin" "$MOCK/data/local"
    printf '%s\n' "$REL" >"$MOCK/proc/sys/kernel/osrelease"
    printf 'mock-btf\n' >"$MOCK/sys/kernel/btf/vmlinux"
    printf '1\n' >"$MOCK/sys/fs/selinux/enforce"
    printf '0\n' >"$MOCK/proc/sys/kernel/panic_on_warn"
    printf '0\n' >"$MOCK/proc/sys/kernel/panic_on_oops"
    : >"$MOCK/proc/modules"
    ln -sf 'pid:[4026531836]' "$MOCK/proc/self/ns/pid"
    printf '1\n' >"$MOCK/dev/.ds_boot_completed"
    awk '{ printf "ffff8000%08x T %s\n", NR, $3 }' \
        "$ROOT/ds-preflight/src/import-symbols.txt" >"$MOCK/proc/kallsyms"

    # Fake KernelSU loader: records the module exactly like the real one does.
    cat >"$MOCK/data/adb/ksud" <<'KSUD'
#!/bin/sh
if [ "$1" = "module" ]; then
    exit 0
fi
if [ "$1" != "insmod" ]; then
    exit 0
fi
if [ "${DS_FAKE_KSUD_FAIL:-0}" = 1 ]; then
    exit 1
fi
ko=$2
name=$(basename "$ko" .ko)
# The loader uses the module's internal name, not the file name.
case "$name" in
droidspaces-ns-o1-fuse-pidref-v35-current) name=droidspaces_ns ;;
ds_xt_addrtype-kallrecon-g284-diag) name=ds_xt_addrtype ;;
esac
# The T55 payload exposes /sys/module/droidspaces_ns/parameters/activate:
#   insmod activate=1            -> active, pinned by the kernel (refcount 1)
#   insmod activate=0 (default)  -> standby (hook-free, refcount 0)
#   DS_FAKE_NS_LEGACY=1          -> older payload: plain bool param "N"
#   DS_FAKE_NS_STATE=<word>      -> force the reported state
ref=0
state=
if [ "$name" = droidspaces_ns ]; then
    case " $* " in
    *" activate=1 "*) state=active; ref=1 ;;
    *) if [ "${DS_FAKE_NS_LEGACY:-0}" = 1 ]; then state=N; else state=standby; fi ;;
    esac
state=${DS_FAKE_NS_STATE:-$state}
fi
# Real layout: "name SIZE [users,] REFCOUNT|- Live 0xADDR" (size in field 2).
printf '%s 1234 %s Live 0x0\n' "$name" "$( [ "$ref" -ge 1 ] && echo "$ref" || echo '-' )" >>"$DS_MOCK_ROOT/proc/modules"
mkdir -p "$DS_MOCK_ROOT/sys/module/$name"
if [ -n "$state" ]; then
    mkdir -p "$DS_MOCK_ROOT/sys/module/$name/parameters"
    printf '%s\n' "$state" >"$DS_MOCK_ROOT/sys/module/$name/parameters/activate"
fi
exit 0
KSUD
    chmod +x "$MOCK/data/adb/ksud"

    cat >"$MOCK/bin/rmmod" <<'RMMOD'
#!/bin/sh
name=$1
# Like the kernel, refuse to unload a pinned module (refcount >= 1).
ref=$(awk -v n="$name" '$1 == n { for (i = 3; i < NF; i++) { if ($i == "-") { print 0; exit } if ($i ~ /^[0-9]+$/) { print $i; exit } } print 0 }' \
    "$DS_MOCK_ROOT/proc/modules" 2>/dev/null)
if [ "${ref:-0}" -ge 1 ] 2>/dev/null; then
    echo "rmmod: $name: refcount $ref, module is pinned" >&2
    exit 1
fi
grep -v "^$name " "$DS_MOCK_ROOT/proc/modules" >"$DS_MOCK_ROOT/proc/modules.new" 2>/dev/null
mv "$DS_MOCK_ROOT/proc/modules.new" "$DS_MOCK_ROOT/proc/modules"
rm -rf "$DS_MOCK_ROOT/sys/module/$name"
exit 0
RMMOD
    chmod +x "$MOCK/bin/rmmod"

    cat >"$MOCK/bin/dmesg" <<'DMESG'
#!/bin/sh
cat "$DS_MOCK_ROOT/dmesg.txt" 2>/dev/null
exit 0
DMESG
    chmod +x "$MOCK/bin/dmesg"
    : >"$MOCK/dmesg.txt"

    # Fake Droidspaces CLI: only `check` is exercised by action.sh.  Two hits
    # and one miss so the summary arithmetic is actually tested.
    mkdir -p "$MOCK/data/local/Droidspaces/bin"
    cat >"$MOCK/data/local/Droidspaces/bin/droidspaces" <<'DSCLI'
#!/bin/sh
case "$1" in
check)
    printf '  [✓] Root privileges\n'
    printf '  [✓] PID namespace\n'
    printf '  [✗] Macvlan support\n'
    printf '  [✓] All required features found!\n'
    ;;
-n)
    # Never execute anything for real in the PC simulation: the "run inside
    # the container" path is exercised on the device, not here.
    exit 1
    ;;
esac
exit 0
DSCLI
    chmod +x "$MOCK/data/local/Droidspaces/bin/droidspaces"
}

# stage_module <stable|userns>: copy the module into the mock and swap in the
# host build of ds-preflight so the arm64 binary is never executed here.
stage_module() {
    local which=$1
    MOD=$WORK/mod-$which
    rm -rf "$MOD"
    cp -a "$ROOT/modules/$which" "$MOD"
    cp "$HOST_PREFLIGHT" "$MOD/bin/ds-preflight"
    chmod +x "$MOD/bin/ds-preflight"
    # Pin the mock BTF digest so gate 2 exercises the real comparison path
    # instead of the built-in digest of the accepted g284 device.
    mkdir -p "$MOD/etc"
    {
        printf 'btf_sha256.%s=%s\n' "$REL" "$(sha256sum "$MOCK/sys/kernel/btf/vmlinux" | awk '{print $1}')"
        printf 'data_dir=/data\nmin_free_mib=64\npidns_init_inode=4026531836\n'
    } >"$MOD/etc/preflight.conf"

    # Fresh clones carry no prebuilt .ko payloads (binaries never enter git).
    # When a payload is missing, synthesize a dummy one in the STAGED copy only
    # -- the source tree is never touched -- and rewrite the staged hash
    # references (kernel/SHA256SUMS plus the pinned hashes in service.sh /
    # customize.sh / ds-userns-on), so the SHA-256 gate and the whole load
    # path below it are exercised for real instead of being skipped.
    local _sums=$MOD/kernel/SHA256SUMS _name _ko _want _new _f
    while read -r _want _name; do
        [ -n "$_name" ] || continue
        _ko=$MOD/kernel/$_name
        [ -f "$_ko" ] && continue
        printf 'dummy antibrick test payload: %s\n' "$_name" >"$_ko"
        _new=$(sha256sum "$_ko" | awk '{print $1}')
        local _targets=("$MOD/kernel/SHA256SUMS" "$MOD"/*.sh)
        for _f in "$MOD"/bin/ds-guard "$MOD"/bin/ds-userns-on; do
            [ -f "$_f" ] && _targets+=("$_f")
        done
        sed -i "s/$_want/$_new/g" "${_targets[@]}"
    done <"$_sums"

    # T55: ds_ns_promote_write() is the only kernel-interface primitive of
    # the in-place promotion.  The PC simulation replaces it with a mock
    # that flips the mock state the way the real sysfs callback would.
    #   accept (default)  promotion succeeds: state=active, module pinned
    #   reject            the kernel callback refuses: state=failed, error
    #   noop              the write is accepted but nothing happens (a
    #                     payload without the callback): ds-userns-on must
    #                     detect this from the state/refcount and refuse
    if [ -n "${DS_MOCK_PROMOTE:-}" ]; then
        cat >>"$MOD/common.sh" <<'PROMOTE'
# --- PC simulation stand-in for the kernel sysfs callback ---
ds_ns_promote_write() {
    printf '1\n' >"$ROOT/sys/module/droidspaces_ns/parameters/activate" 2>/dev/null || return 1
    case "${DS_MOCK_PROMOTE:-}" in
    reject)
        printf 'failed\n' >"$ROOT/sys/module/droidspaces_ns/parameters/activate"
        return 1
        ;;
    noop)
        return 0
        ;;
    esac
    printf 'active\n' >"$ROOT/sys/module/droidspaces_ns/parameters/activate"
    sed -i 's/^\(droidspaces_ns [0-9][0-9]* \)- /\11 /' "$ROOT/proc/modules"
}
PROMOTE
    fi
}

run_script() { # run_script <script> [args...]
    local script=$1
    shift
    DS_ROOT=$MOCK \
        DS_GUARD_DIR=$MOCK/data/adb/ds_guard \
        DS_STATE_DIR=$MOCK/dev/.xring_o1_droidspaces \
        DS_KSUD=$MOCK/data/adb/ksud \
        DS_BOOT_TIMEOUT=5 \
        DS_LOAD_GRACE=0 \
        DS_WATCH_SECONDS=0 \
        DS_MOCK_ROOT=$MOCK \
        DS_ALLOW_NONROOT=1 \
        PATH="$MOCK/bin:$PATH" \
        sh "$script" "$@"
}

seq_of() { cat "$MOCK/data/adb/ds_guard/$1" 2>/dev/null || echo missing; }

# ---------------------------------------------------------------------------
# 1. normal boot
# ---------------------------------------------------------------------------
CASE=normal-boot
new_mock
stage_module stable
run_script "$MOD/post-fs-data.sh" >"$WORK/1.out" 2>&1
expect_eq "$?" 0
check "disable must not exist after a clean post-fs-data" test ! -f "$MOD/disable"
run_script "$MOD/service.sh" >"$WORK/2.out" 2>&1
rc=$?
expect_eq "$rc" 0
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1
check "droid_lkm resident" grep -q '^droid_lkm ' "$MOCK/proc/modules"
check "ds_macvlan resident" grep -q '^ds_macvlan ' "$MOCK/proc/modules"
check "no disable file" test ! -f "$MOD/disable"

# ---------------------------------------------------------------------------
# 2. crash during the load: armed but never confirmed
# ---------------------------------------------------------------------------
CASE=crash-during-load
new_mock
stage_module stable
DS_FAKE_KSUD_FAIL=1 run_script "$MOD/service.sh" >"$WORK/3.out" 2>&1
rc=$?
check "loader failure must be reported" test "$rc" -ne 0
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 0
check "sentinel is armed and unconfirmed" test "$(seq_of armed_seq)" -gt "$(seq_of ok_seq)"
check "no disable yet (service cannot decide)" test ! -f "$MOD/disable"

# ---------------------------------------------------------------------------
# 3. next boot: post-fs-data trips the breaker
# ---------------------------------------------------------------------------
CASE=breaker-trips
run_script "$MOD/post-fs-data.sh" >"$WORK/4.out" 2>&1
expect_eq "$?" 0
check "disable file created" test -f "$MOD/disable"
check "breaker.log written" test -s "$MOCK/data/adb/ds_guard/breaker.log"
check "breaker.log names the counters" grep -q 'armed_seq=1 ok_seq=0' \
    "$MOCK/data/adb/ds_guard/breaker.log"
check "status mentions breaker" grep -q '熔断' "$MOD/status.txt"

CASE=breaker-blocks-service
run_script "$MOD/service.sh" >"$WORK/5.out" 2>&1
expect_eq "$?" 0
expect_eq "$(seq_of armed_seq)" 1
check "nothing was loaded while disabled" test ! -s "$MOCK/proc/modules"

# ---------------------------------------------------------------------------
# 4. ds-guard reset restores the install
# ---------------------------------------------------------------------------
CASE=guard-status
run_script "$MOD/bin/ds-guard" status >"$WORK/6.out" 2>&1
expect_eq "$?" 0
check "status shows disable present" grep -q 'disable:   present' "$WORK/6.out"
check "status shows armed_seq" grep -q 'armed_seq: 1' "$WORK/6.out"

CASE=guard-reset
run_script "$MOD/bin/ds-guard" reset >"$WORK/7.out" 2>&1
expect_eq "$?" 0
check "disable removed" test ! -f "$MOD/disable"
check "breaker.log removed" test ! -f "$MOCK/data/adb/ds_guard/breaker.log"
expect_eq "$(seq_of armed_seq)" 0
expect_eq "$(seq_of ok_seq)" 0

CASE=guard-usage
run_script "$MOD/bin/ds-guard" nonsense >"$WORK/8.out" 2>&1
expect_eq "$?" 2

# ---------------------------------------------------------------------------
# 5. recovery boot, then a soft restart with the payload already resident
# ---------------------------------------------------------------------------
CASE=recovery-boot
new_mock
stage_module stable
run_script "$MOD/service.sh" >"$WORK/9.out" 2>&1
expect_eq "$?" 0
expect_eq "$(seq_of ok_seq)" 1

CASE=soft-restart-idempotent
mkdir -p "$MOCK/sys/module/droid_lkm"
: >"$MOCK/proc/modules"
run_script "$MOD/service.sh" >"$WORK/10.out" 2>&1
expect_eq "$?" 0
check "idempotent skip logged" grep -q 'idempotent skip' "$MOD/load.log"
check "nothing reloaded" test ! -s "$MOCK/proc/modules"
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1

# ---------------------------------------------------------------------------
# 6. USER_NS tier: L0 preflight loads with activate=0 and unloads at once
# ---------------------------------------------------------------------------
CASE=userns-l0-preflight
new_mock
stage_module userns
run_script "$MOD/service.sh" >"$WORK/11.out" 2>&1
expect_eq "$?" 0
check "L0 load used activate=0" grep -q 'activate=0 userns_device_test=1' "$MOD/load.log"
check "L0 load pins T54-1/T54-3 defaults to 0" grep -q 'ds_fuse_child_passthrough=0 ds_userns_overlayfs=0' "$MOD/load.log"
check "payload unloaded again" test ! -s "$MOCK/proc/modules"
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1

CASE=userns-mode-off
printf 'off\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/12.out" 2>&1
expect_eq "$?" 0
check "mode=off skips everything" grep -q 'mode=off' "$MOD/load.log"

CASE=userns-on-requires-stable-disabled
new_mock
stage_module userns
run_script "$MOD/bin/ds-userns-on" >"$WORK/13.out" 2>&1
rc=$?
check "refuses when the stable module is installed and enabled" test "$rc" -ne 0
check "explains the single backend rule" grep -q 'installed and enabled' "$WORK/13.out"

CASE=userns-on-allows-absent-stable
new_mock
stage_module userns
rm -rf "$MOCK/data/adb/modules/xring_o1_droidspaces"
run_script "$MOD/bin/ds-userns-on" >"$WORK/13b.out" 2>&1
expect_eq "$?" 0
check "activates with no stable module installed" grep -q '^droidspaces_ns ' "$MOCK/proc/modules"

CASE=userns-on-activates-all-five
new_mock
stage_module userns
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
run_script "$MOD/bin/ds-userns-on" >"$WORK/14.out" 2>&1
expect_eq "$?" 0
for m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do
    check "$m resident" grep -q "^$m " "$MOCK/proc/modules"
done
check "activation used activate=1" grep -q 'activate=1 userns_device_test=1' "$MOD/load.log"
check "default activation keeps ds_userns_idmap_binds=1" grep -q 'ds_userns_idmap_binds=1' "$MOD/load.log"
check "default activation pins ds_fuse_child_passthrough=0" grep -q 'ds_fuse_child_passthrough=0' "$MOD/load.log"
check "default activation pins ds_userns_overlayfs=0" grep -q 'ds_userns_overlayfs=0' "$MOD/load.log"
check "default activation enables neither opt-in" bash -c "! grep -qE 'ds_fuse_child_passthrough=1|ds_userns_overlayfs=1' '$MOD/load.log'"
check "devtmpfs loaded with watch_devices=1" grep -q 'ds_devtmpfs.ko watch_devices=1' "$MOD/load.log"
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1

CASE=userns-on-refreshes-status
check "status.txt says activated" grep -q '\[已激活\]' "$MOD/status.txt"
check "status.txt counts 5/5" grep -q '5/5' "$MOD/status.txt"
check "status.txt no longer says preflight-only" bash -c "! grep -q '预检通过' '$MOD/status.txt'"
check "status.txt marks devtmpfs permanent" grep -q 'permanent' "$MOD/status.txt"

CASE=userns-on-load-order
order=$(grep -oE 'kernel/[a-z0-9._-]+\.ko' "$MOD/load.log" | sed 's|kernel/||' | awk '!seen[$0]++' | tr '\n' ' ')
expect_eq "$order" \
    "droidspaces-ns-o1-fuse-pidref-v35-current.ko ds_xt_addrtype-kallrecon-g284-diag.ko ds_ip6table_nat.ko ds_devtmpfs.ko ds_macvlan.ko "

CASE=userns-soft-restart-idempotent
# A soft restart keeps the activated payload (pinned, reports "active").
printf 'droidspaces_ns 1234 1 - Live 0x0\n' >"$MOCK/proc/modules"
rm -rf "$MOCK/sys/module"
mkdir -p "$MOCK/sys/module/droidspaces_ns/parameters"
printf 'active\n' >"$MOCK/sys/module/droidspaces_ns/parameters/activate"
before_insmod=$(grep -c 'insmod' "$MOD/load.log" 2>/dev/null || true)
run_script "$MOD/service.sh" >"$WORK/15.out" 2>&1
expect_eq "$?" 0
check "idempotent skip logged" bash -c "grep -q 'already active' '$MOD/load.log' && grep -q 'idempotent skip' '$MOD/load.log'"
expect_eq "$(grep -c 'insmod' "$MOD/load.log" 2>/dev/null || true)" "$before_insmod"
check "the pinned payload is still resident" grep -q '^droidspaces_ns ' "$MOCK/proc/modules"
check "status.txt stays activated after a soft restart" grep -q '\[已激活\]' "$MOD/status.txt"

CASE=userns-sepolicy-boundary
check "sepolicy.rule ships" test -f "$MOD/sepolicy.rule"
check "no active allow rule by default" bash -c "! grep -qE '^[[:space:]]*allow ' '$MOD/sepolicy.rule'"
check "opt-in rule is documented" grep -q 'allow shell self:user_namespace create' "$MOD/sepolicy.rule"

CASE=userns-payload-set
expect_eq "$(ls "$MOD/kernel"/*.ko | wc -l | tr -d ' ')" 5
check "kernel/SHA256SUMS covers five payloads" test "$(grep -c . "$MOD/kernel/SHA256SUMS")" -eq 5

# ---------------------------------------------------------------------------
# 6d. T55: L0 standby + in-place L0 -> L1 promotion
#
# mode=standby keeps the hook-free activate=0 payload resident after the L0
# preflight.  ds-userns-on then writes 1 to the sysfs parameter instead of
# running rmmod + insmod activate=1 (which would repeat the 15 s KallRecon
# scan).  The sentinel brackets the promotion exactly like a load: armed
# before the write, confirmed only after the kernel reports "active" and a
# pinned module.  Every other resident state (failed / legacy) falls back to
# the traditional path.
# ---------------------------------------------------------------------------
ns_state() { tr -d ' \t\r\n' <"$MOCK/sys/module/droidspaces_ns/parameters/activate" 2>/dev/null; echo; }
ns_ref() { awk '$1=="droidspaces_ns"{for(i=3;i<NF;i++){if($i=="-"){print 0;exit}if($i~/^[0-9]+$/){print $i;exit}}print 0}' "$MOCK/proc/modules"; }

CASE=userns-standby-boot
new_mock
DS_MOCK_PROMOTE=accept stage_module userns
printf 'standby\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/25.out" 2>&1
expect_eq "$?" 0
check "standby payload stays resident" grep -q '^droidspaces_ns ' "$MOCK/proc/modules"
check "nothing else was loaded" test "$(wc -l <"$MOCK/proc/modules")" -eq 1
expect_eq "$(ns_state)" standby
expect_eq "$(ns_ref)" 0
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1
check "L0 load used activate=0" grep -q 'activate=0 userns_device_test=1' "$MOD/load.log"
check "standby logged" grep -q 'L0 standby active, payload stays resident' "$MOD/load.log"
check "status.txt says standby" grep -q '\[待命\]' "$MOD/status.txt"
check "status.txt does not claim activation" bash -c "! grep -q '已激活' '$MOD/status.txt'"
check "no disable file" test ! -f "$MOD/disable"

CASE=userns-standby-soft-restart
run_script "$MOD/service.sh" >"$WORK/26.out" 2>&1
expect_eq "$?" 0
check "standby skip logged" grep -q 'already in L0 standby, idempotent skip' "$MOD/load.log"
expect_eq "$(ns_state)" standby
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1
check "status.txt still standby" grep -q '\[待命\]' "$MOD/status.txt"

CASE=userns-on-promotes-in-place
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
before_insmod=$(grep -c 'insmod ' "$MOD/load.log" 2>/dev/null || true)
run_script "$MOD/bin/ds-userns-on" >"$WORK/27.out" 2>&1
expect_eq "$?" 0
check "promotion logged" grep -q 'promoting the standby USER_NS payload in place' "$WORK/27.out"
check "kernel reports active" test "$(ns_state)" = active
check "promoted payload is pinned (refcount 1)" test "$(ns_ref)" = 1
for m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do
    check "$m resident" grep -q "^$m " "$MOCK/proc/modules"
done
# The four companions are insmod'ed; the USER_NS core is NOT re-insmod'ed.
expect_eq "$(grep -c 'insmod ' "$MOD/load.log" 2>/dev/null || true)" "$((before_insmod + 4))"
check "USER_NS core was not insmod'ed again" \
    bash -c "! tail -n 20 '$MOD/load.log' | grep -q 'insmod .*droidspaces-ns'"
check "no activate=1 insmod this run" \
    bash -c "! tail -n 20 '$MOD/load.log' | grep -q 'activate=1 userns_device_test=1'"
expect_eq "$(seq_of armed_seq)" 2
expect_eq "$(seq_of ok_seq)" 2
check "status.txt says activated" grep -q '\[已激活\]' "$MOD/status.txt"
check "status.txt counts 5/5" grep -q '5/5' "$MOD/status.txt"

CASE=userns-on-promote-kernel-rejects
new_mock
DS_MOCK_PROMOTE=reject stage_module userns
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
printf 'standby\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/28.out" 2>&1
expect_eq "$?" 0
expect_eq "$(ns_state)" standby
DS_MOCK_PROMOTE=reject run_script "$MOD/bin/ds-userns-on" >"$WORK/29.out" 2>&1; rc=$?
check "activation fails when the kernel refuses" test "$rc" -ne 0
check "the refusal is reported" grep -q 'writing activate=1 was refused; sentinel stays armed' "$WORK/29.out"
expect_eq "$(ns_state)" failed
check "no companion payload was loaded after the refusal" test "$(wc -l <"$MOCK/proc/modules")" -eq 1
check "sentinel stays armed (armed > ok)" test "$(seq_of armed_seq)" -gt "$(seq_of ok_seq)"
check "status.txt does not claim activation" bash -c "! grep -q '已激活' '$MOD/status.txt'"
check "no disable file (service cannot decide)" test ! -f "$MOD/disable"

CASE=userns-on-promote-noop-detected
new_mock
DS_MOCK_PROMOTE=noop stage_module userns
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
printf 'standby\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/30.out" 2>&1
expect_eq "$?" 0
DS_MOCK_PROMOTE=noop run_script "$MOD/bin/ds-userns-on" >"$WORK/31.out" 2>&1; rc=$?
check "a write that changes nothing is not mistaken for success" test "$rc" -ne 0
check "the no-op is reported" grep -q 'did not take effect' "$WORK/31.out"
check "no companion payload was loaded" test "$(wc -l <"$MOCK/proc/modules")" -eq 1
check "sentinel stays armed (armed > ok)" test "$(seq_of armed_seq)" -gt "$(seq_of ok_seq)"

CASE=userns-standby-legacy-payload-unloads
# An older payload reports a plain bool; mode=standby cannot keep it, so
# service.sh must fall back to the L0 unload instead of pretending.
new_mock
DS_FAKE_NS_LEGACY=1 stage_module userns
printf 'standby\n' >"$MOD/mode"
DS_FAKE_NS_LEGACY=1 run_script "$MOD/service.sh" >"$WORK/32.out" 2>&1
expect_eq "$?" 0
check "legacy payload was unloaded" test ! -s "$MOCK/proc/modules"
check "fallback logged" grep -q 'mode=standby but the payload reports state=N' "$MOD/load.log"
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1

CASE=userns-on-legacy-fallback
# Legacy L0 payload resident: not promotable, hook-free -> unload, then the
# traditional insmod activate=1 path.
new_mock
DS_MOCK_PROMOTE=accept stage_module userns
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
printf 'droidspaces_ns 1234 0 - Live 0x0\n' >"$MOCK/proc/modules"
mkdir -p "$MOCK/sys/module/droidspaces_ns/parameters"
printf 'N\n' >"$MOCK/sys/module/droidspaces_ns/parameters/activate"
run_script "$MOD/bin/ds-userns-on" >"$WORK/33.out" 2>&1
expect_eq "$?" 0
check "legacy payload was unloaded first" grep -q 'not promotable (state=N)' "$WORK/33.out"
check "traditional activate=1 path taken" grep -q 'insmod .*droidspaces-ns.*activate=1 userns_device_test=1' "$MOD/load.log"
for m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do
    check "$m resident" grep -q "^$m " "$MOCK/proc/modules"
done
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1
check "status.txt says activated" grep -q '\[已激活\]' "$MOD/status.txt"

CASE=userns-on-failed-fallback
new_mock
DS_MOCK_PROMOTE=accept stage_module userns
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
printf 'droidspaces_ns 1234 0 - Live 0x0\n' >"$MOCK/proc/modules"
mkdir -p "$MOCK/sys/module/droidspaces_ns/parameters"
printf 'failed\n' >"$MOCK/sys/module/droidspaces_ns/parameters/activate"
run_script "$MOD/bin/ds-userns-on" >"$WORK/34.out" 2>&1
expect_eq "$?" 0
check "failed payload was unloaded first" grep -q 'not promotable (state=failed)' "$WORK/34.out"
check "traditional activate=1 path taken" grep -q 'activate=1 userns_device_test=1' "$MOD/load.log"
expect_eq "$(ns_state)" active
expect_eq "$(seq_of armed_seq)" 1
expect_eq "$(seq_of ok_seq)" 1

CASE=userns-on-already-active
new_mock
DS_MOCK_PROMOTE=accept stage_module userns
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
printf 'droidspaces_ns 1234 1 - Live 0x0\n' >"$MOCK/proc/modules"
mkdir -p "$MOCK/sys/module/droidspaces_ns/parameters"
printf 'active\n' >"$MOCK/sys/module/droidspaces_ns/parameters/activate"
run_script "$MOD/bin/ds-userns-on" >"$WORK/35.out" 2>&1; rc=$?
check "refuses when already active" test "$rc" -ne 0
check "explains the state" grep -q 'already resident and active' "$WORK/35.out"
check "the pinned payload was not touched" test "$(ns_state)" = active
check "nothing was loaded" test "$(wc -l <"$MOCK/proc/modules")" -eq 1
check "the sentinel was never armed" bash -c "[ ! -f '$MOCK/data/adb/ds_guard/armed_seq' ] || [ \"\$(cat '$MOCK/data/adb/ds_guard/armed_seq')\" = 0 ]"
check "no loader call was made" bash -c "! grep -q 'insmod ' '$MOD/load.log'"

CASE=userns-l0-mode-cleans-standby-leftover
# mode=l0 after a standby boot: the leftover hook-free payload is unloaded
# and the normal L0 flow (load, unload, confirm) runs.
new_mock
DS_MOCK_PROMOTE=accept stage_module userns
printf 'standby\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/36.out" 2>&1
expect_eq "$?" 0
printf 'l0\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/37.out" 2>&1
expect_eq "$?" 0
check "leftover unload logged" grep -q 'leftover L0 standby payload in mode=l0; unloading it' "$MOD/load.log"
check "nothing resident afterwards" test ! -s "$MOCK/proc/modules"
expect_eq "$(seq_of armed_seq)" 2
expect_eq "$(seq_of ok_seq)" 2
check "status.txt reports the L0 result" grep -q '\[预检通过\]' "$MOD/status.txt"

CASE=userns-mode-off-ignores-standby-leftover
new_mock
DS_MOCK_PROMOTE=accept stage_module userns
printf 'standby\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/38.out" 2>&1
expect_eq "$?" 0
printf 'off\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/39.out" 2>&1
expect_eq "$?" 0
check "mode=off still skips everything" grep -q 'mode=off' "$MOD/load.log"
check "the standby payload is left alone under mode=off" grep -q '^droidspaces_ns ' "$MOCK/proc/modules"

CASE=userns-promote-static
check "service.sh accepts mode=standby" grep -q 'l0 | off | standby)' "$ROOT/modules/userns/service.sh"
check "service.sh keeps rmmod for pure L0" grep -q '^rmmod droidspaces_ns' "$ROOT/modules/userns/service.sh"
check "common.sh defines ds_ns_state()" grep -q '^ds_ns_state()' "$ROOT/modules/userns/common.sh"
check "common.sh defines ds_ns_promote_write()" grep -q '^ds_ns_promote_write()' "$ROOT/modules/userns/common.sh"
check "only common.sh writes the sysfs parameter" bash -c \
    "! grep -rqE '>+\s*\"?\$ROOT/sys/module/droidspaces_ns/parameters/activate' '$ROOT/modules/userns/bin' '$ROOT/modules/userns/service.sh' '$ROOT/modules/userns/action.sh' '$ROOT/modules/userns/customize.sh'"
check "the shipped mode default stays l0" test "$(cat "$ROOT/modules/userns/mode")" = l0
check "customize.sh still ships mode=l0" \
    grep -qF "printf 'l0\\n' >\"\$MODPATH/mode\"" "$ROOT/modules/userns/customize.sh"

# ---------------------------------------------------------------------------
# 6e. v1.3.2: T54-1/T54-3 built-in opt-in module parameters (default off)
#
# ds_fuse_child_passthrough and ds_userns_overlayfs are bool module
# parameters (0444) defaulting to false via BSS zero-initialization.  Default
# activation must keep both at 0 and ds_userns_idmap_binds at 1; operators
# can opt in with --fuse-passthrough / --overlayfs or the DS_* env vars.
# ---------------------------------------------------------------------------
CASE=t54-optin-source-defaults
T54_SRC=$REPO/src/Droidspaces-LKM
check "T54-1 ds_fuse_child_passthrough is a default-false bool" \
    grep -q '^bool ds_fuse_child_passthrough;' "$T54_SRC/src/userns/live-fuse-request.c"
check "T54-1 module_param is bool 0444" \
    grep -q '^module_param(ds_fuse_child_passthrough, bool, 0444);' \
        "$T54_SRC/src/userns/live-fuse-request.c"
check "T54-1 strips FUSE_PASSTHROUGH only when disabled" \
    grep -q 'if (!READ_ONCE(ds_fuse_child_passthrough))' \
        "$T54_SRC/src/userns/live-fuse-request.c"
check "T54-1 child backing_open fails closed when disabled" \
    grep -q '!READ_ONCE(ds_fuse_child_passthrough)' \
        "$T54_SRC/src/userns/live-fuse-request.c"
check "T54-3 ds_userns_overlayfs is a default-false bool" \
    grep -q '^bool ds_userns_overlayfs;$' "$T54_SRC/src/userns/live-overlayfs.c"
check "T54-3 module_param is bool 0444" \
    grep -q '^module_param(ds_userns_overlayfs, bool, 0444);$' \
        "$T54_SRC/src/userns/live-overlayfs.c"
check "T54-3 live-overlayfs.o is in the Makefile" \
    grep -q 'src/userns/live-overlayfs.o' "$T54_SRC/Makefile"
check "T54-3 overlayfs-original.S is in the Makefile" \
    grep -q 'src/userns/overlayfs-original.o' "$T54_SRC/Makefile"
check "T54-3 ovl_fill_super hook is registered" \
    grep -q 'HOOK_ORIGINAL("ovl_fill_super", ds_userns_ovl_fill_super' \
        "$T54_SRC/src/port618/hooks.c"
check "T54-3 child-userns mount gate calls overlayfs check" \
    grep -q 'ds_userns_overlayfs_check_mount(current_user_ns())' \
        "$T54_SRC/src/userns/live-fs-context.c"
check "T54-3 fails closed when disabled" \
    grep -q 'if (!READ_ONCE(ds_userns_overlayfs))' \
        "$T54_SRC/src/userns/live-overlayfs.c"

CASE=t54-optin-help-and-bad-args
new_mock
stage_module userns
rm -rf "$MOCK/data/adb/modules/xring_o1_droidspaces"
run_script "$MOD/bin/ds-userns-on" --help >"$WORK/t54_help.out" 2>&1
expect_eq "$?" 0
check "--help prints usage" grep -q 'Usage: ds-userns-on' "$WORK/t54_help.out"
check "--help documents both opt-in flags" \
    bash -c "grep -q -- '--fuse-passthrough' '$WORK/t54_help.out' && grep -q -- '--overlayfs' '$WORK/t54_help.out'"
check "--help loads nothing" test ! -s "$MOCK/proc/modules"
check "--help leaves the sentinel untouched" \
    bash -c "[ ! -f '$MOCK/data/adb/ds_guard/armed_seq' ] || [ \"\$(cat '$MOCK/data/adb/ds_guard/armed_seq')\" = 0 ]"
run_script "$MOD/bin/ds-userns-on" --not-a-flag >"$WORK/t54_badflag.out" 2>&1
rc=$?
check "unknown flag is rejected" test "$rc" -ne 0
check "unknown flag names the argument" grep -q 'unknown argument: --not-a-flag' "$WORK/t54_badflag.out"
check "unknown flag loads nothing" test ! -s "$MOCK/proc/modules"
check "unknown flag leaves the sentinel untouched" \
    bash -c "[ ! -f '$MOCK/data/adb/ds_guard/armed_seq' ] || [ \"\$(cat '$MOCK/data/adb/ds_guard/armed_seq')\" = 0 ]"
DS_FUSE_PASSTHROUGH=perhaps run_script "$MOD/bin/ds-userns-on" >"$WORK/t54_badenv.out" 2>&1
rc=$?
check "invalid DS_FUSE_PASSTHROUGH is rejected" test "$rc" -ne 0
check "invalid env error names the variable" \
    grep -q 'invalid DS_FUSE_PASSTHROUGH value' "$WORK/t54_badenv.out"
check "invalid env loads nothing" test ! -s "$MOCK/proc/modules"

CASE=t54-optin-flags
new_mock
stage_module userns
rm -rf "$MOCK/data/adb/modules/xring_o1_droidspaces"
run_script "$MOD/bin/ds-userns-on" --fuse-passthrough --overlayfs >"$WORK/t54_flags.out" 2>&1
expect_eq "$?" 0
check "both flags pass ds_fuse_child_passthrough=1" \
    grep -q 'ds_fuse_child_passthrough=1' "$MOD/load.log"
check "both flags pass ds_userns_overlayfs=1" \
    grep -q 'ds_userns_overlayfs=1' "$MOD/load.log"
check "both flags keep ds_userns_idmap_binds=1" \
    grep -q 'ds_userns_idmap_binds=1' "$MOD/load.log"
for m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do
    check "$m resident with opt-in flags" grep -q "^$m " "$MOCK/proc/modules"
done

CASE=t54-optin-single-flag
new_mock
stage_module userns
rm -rf "$MOCK/data/adb/modules/xring_o1_droidspaces"
run_script "$MOD/bin/ds-userns-on" --overlayfs >"$WORK/t54_oneflag.out" 2>&1
expect_eq "$?" 0
check "--overlayfs alone sets ds_userns_overlayfs=1" \
    grep -q 'ds_userns_overlayfs=1' "$MOD/load.log"
check "--overlayfs alone keeps ds_fuse_child_passthrough=0" \
    grep -q 'ds_fuse_child_passthrough=0' "$MOD/load.log"

CASE=t54-optin-env
new_mock
stage_module userns
rm -rf "$MOCK/data/adb/modules/xring_o1_droidspaces"
DS_FUSE_PASSTHROUGH=1 DS_USERNS_OVERLAYFS=1 run_script "$MOD/bin/ds-userns-on" \
    >"$WORK/t54_env.out" 2>&1
expect_eq "$?" 0
check "env opt-in sets ds_fuse_child_passthrough=1" \
    grep -q 'ds_fuse_child_passthrough=1' "$MOD/load.log"
check "env opt-in sets ds_userns_overlayfs=1" \
    grep -q 'ds_userns_overlayfs=1' "$MOD/load.log"
check "env opt-in keeps ds_userns_idmap_binds=1" \
    grep -q 'ds_userns_idmap_binds=1' "$MOD/load.log"

CASE=t54-optin-standby-reloads
new_mock
DS_MOCK_PROMOTE=accept stage_module userns
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
printf 'standby\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/t54_standby_boot.out" 2>&1
expect_eq "$?" 0
check "standby payload stays resident" grep -q '^droidspaces_ns ' "$MOCK/proc/modules"
check "standby state before opt-in" test "$(ns_state)" = standby
run_script "$MOD/bin/ds-userns-on" --fuse-passthrough \
    >"$WORK/t54_standby_on.out" 2>&1
expect_eq "$?" 0
check "standby opt-in reload is logged" \
    grep -q 'unloading the hook-free standby payload before activate=1' "$WORK/t54_standby_on.out"
check "standby opt-in reloaded with activate=1 and the requested params" \
    grep -q 'insmod .*droidspaces-ns.*activate=1 userns_device_test=1 ds_userns_idmap_binds=1 ds_fuse_child_passthrough=1 ds_userns_overlayfs=0' "$MOD/load.log"
check "reloaded payload reports active" test "$(ns_state)" = active
check "reloaded payload is pinned" test "$(ns_ref)" = 1
for m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do
    check "$m resident after standby opt-in reload" grep -q "^$m " "$MOCK/proc/modules"
done
expect_eq "$(seq_of armed_seq)" 2
expect_eq "$(seq_of ok_seq)" 2
check "status.txt says activated after standby opt-in" grep -q '\[已激活\]' "$MOD/status.txt"

# ---------------------------------------------------------------------------
# 6b. action.sh: the KernelSU "运行" button, all three states
# ---------------------------------------------------------------------------
CASE=action-breaker-state
new_mock
stage_module userns
mkdir -p "$MOCK/data/adb/ds_guard"
printf '7\n' >"$MOCK/data/adb/ds_guard/armed_seq"
printf '6\n' >"$MOCK/data/adb/ds_guard/ok_seq"
printf 'TRIP at 2026-12-08 09:00:00 (breaker tripped)\narmed_seq=7 ok_seq=6\n' \
    >"$MOCK/data/adb/ds_guard/breaker.log"
: >"$MOD/disable"
run_script "$MOD/action.sh" >"$WORK/16.out" 2>&1
rc=$?
check "action.sh exits non-zero while tripped" test "$rc" -ne 0
check "action.sh says 已熔断" grep -q '已熔断' "$WORK/16.out"
check "action.sh prints the counters" grep -q 'armed_seq=7  ok_seq=6' "$WORK/16.out"
check "action.sh prints the breaker.log summary" grep -q 'TRIP at' "$WORK/16.out"
check "action.sh prints the recovery command" grep -q 'ds-guard reset' "$WORK/16.out"
check "action.sh loaded nothing while tripped" test ! -s "$MOCK/proc/modules"
check "action.sh never called the loader" bash -c "! grep -q 'insmod' '$MOD/load.log' 2>/dev/null"

CASE=action-manually-disabled
new_mock
stage_module userns
mkdir -p "$MOCK/data/adb/ds_guard"
printf '3\n' >"$MOCK/data/adb/ds_guard/armed_seq"
printf '3\n' >"$MOCK/data/adb/ds_guard/ok_seq"
: >"$MOD/disable"
run_script "$MOD/action.sh" >"$WORK/16b.out" 2>&1
rc=$?
check "action.sh refuses a manually disabled module" test "$rc" -ne 0
check "action.sh explains the manual disable" grep -q '已被禁用' "$WORK/16b.out"
check "action.sh loaded nothing while disabled" test ! -s "$MOCK/proc/modules"

CASE=action-inactive-activates
new_mock
stage_module userns
rm -rf "$MOCK/data/adb/modules/xring_o1_droidspaces"
run_script "$MOD/action.sh" >"$WORK/17.out" 2>&1
expect_eq "$?" 0
check "action.sh reports 未激活 first" grep -q '未激活' "$WORK/17.out"
for m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do
    check "$m resident after action.sh" grep -q "^$m " "$MOCK/proc/modules"
done
check "action.sh printed the check summary" grep -q '2/3 通过' "$WORK/17.out"
check "action.sh listed the missing feature" grep -q 'Macvlan support' "$WORK/17.out"
check "status.txt says activated" grep -q '\[已激活\]' "$MOD/status.txt"

CASE=action-standby-promotes
# "运行" with a standby payload: action.sh must not call it active; it
# delegates to ds-userns-on, which promotes in place and loads the rest.
new_mock
DS_MOCK_PROMOTE=accept stage_module userns
printf 'disabled\n' >"$MOCK/data/adb/modules/xring_o1_droidspaces/disable"
printf 'standby\n' >"$MOD/mode"
run_script "$MOD/service.sh" >"$WORK/17s.out" 2>&1
expect_eq "$?" 0
run_script "$MOD/action.sh" >"$WORK/17p.out" 2>&1
expect_eq "$?" 0
check "action.sh reports L0 standby first" grep -q 'L0 待命' "$WORK/17p.out"
check "action.sh says it promotes in place" grep -q '原地晋升' "$WORK/17p.out"
check "action.sh never called the USER_NS loader" bash -c "! grep -q 'insmod .*droidspaces-ns' '$MOD/load.log'"
for m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do
    check "$m resident after action.sh" grep -q "^$m " "$MOCK/proc/modules"
done
check "the promoted payload is pinned" test "$(ns_ref)" = 1
check "action.sh printed the check summary" grep -q '2/3 通过' "$WORK/17p.out"
check "status.txt says activated" grep -q '\[已激活\]' "$MOD/status.txt"
expect_eq "$(seq_of armed_seq)" 2
expect_eq "$(seq_of ok_seq)" 2

CASE=action-active-state
before_mods=$(wc -l <"$MOCK/proc/modules")
before_insmod=$(grep -c 'insmod' "$MOD/load.log" 2>/dev/null || true)
run_script "$MOD/action.sh" >"$WORK/18.out" 2>&1
expect_eq "$?" 0
check "action.sh reports 已激活" grep -q '已激活' "$WORK/18.out"
check "action.sh prints 5/5 residency" grep -q '驻留：5/5' "$WORK/18.out"
check "action.sh prints armed_seq/ok_seq" grep -q 'armed_seq=' "$WORK/18.out"
check "action.sh prints status.txt" grep -q 'status.txt：\[已激活\]' "$WORK/18.out"
expect_eq "$(wc -l <"$MOCK/proc/modules")" "$before_mods"
expect_eq "$(grep -c 'insmod' "$MOD/load.log" 2>/dev/null || true)" "$before_insmod"

CASE=action-fail-before-arm
new_mock
stage_module userns
rm -rf "$MOCK/data/adb/modules/xring_o1_droidspaces"
# Corrupt one staged payload so ds-userns-on dies inside the SHA-256 gate,
# i.e. BEFORE the sentinel is ever armed.
printf 'corrupted payload\n' >"$MOD/kernel/ds_macvlan.ko"
run_script "$MOD/action.sh" >"$WORK/24b.out" 2>&1
rc=$?
check "activation fails on the hash gate" test "$rc" -ne 0
check "action.sh says the sentinel was NOT armed" grep -q '哨兵未 arm' "$WORK/24b.out"
check "armed_seq stays 0 on a pre-arm failure" test "$(seq_of armed_seq)" = 0
check "no disable file (breaker must not trip on a pre-arm failure)" test ! -f "$MOD/disable"
check "no misleading armed message" bash -c "! grep -q '哨兵保持 armed' '$WORK/24b.out'"

CASE=action-fail-after-arm
new_mock
stage_module userns
rm -rf "$MOCK/data/adb/modules/xring_o1_droidspaces"
# The fake loader refuses every insmod, so ds-userns-on arms the sentinel and
# then dies on the mandatory core payload.
DS_FAKE_KSUD_FAIL=1 run_script "$MOD/action.sh" >"$WORK/24c.out" 2>&1
rc=$?
check "activation fails after arming" test "$rc" -ne 0
check "action.sh says the sentinel stays armed" grep -q '哨兵保持 armed' "$WORK/24c.out"
check "armed_seq > ok_seq after a post-arm failure" \
    test "$(seq_of armed_seq)" -gt "$(seq_of ok_seq)"
check "no misleading not-armed message" bash -c "! grep -q '哨兵未 arm' '$WORK/24c.out'"

# ---------------------------------------------------------------------------
# 6c. ds-fix-container-systemd: idempotent apply and one-shot revert
# ---------------------------------------------------------------------------
CASE=ds-fix-container-systemd-apply
new_mock
stage_module userns
CTR=$MOCK/mnt/Droidspaces/testctr
mkdir -p "$CTR/usr/lib/systemd/system" "$CTR/etc/systemd/system"
cat >"$CTR/usr/lib/systemd/system/alpha.service" <<'UNIT'
[Service]
RuntimeDirectory=alpha
StateDirectory=alpha
UNIT
cat >"$CTR/usr/lib/systemd/system/beta.service" <<'UNIT'
[Service]
CacheDirectory=beta
UNIT
cat >"$CTR/usr/lib/systemd/system/gamma.service" <<'UNIT'
[Service]
ExecStart=/bin/true
UNIT
DS_MNT_ROOT=$MOCK/mnt run_script "$MOD/bin/ds-fix-container-systemd" testctr \
    >"$WORK/19.out" 2>&1
expect_eq "$?" 0
DROP=99-ds-no-exec-directory-idmap.conf
check "alpha drop-in written" test -f "$CTR/etc/systemd/system/alpha.service.d/$DROP"
check "beta drop-in written" test -f "$CTR/etc/systemd/system/beta.service.d/$DROP"
check "gamma (no exec dir) untouched" test ! -d "$CTR/etc/systemd/system/gamma.service.d"
check "drop-in clears RuntimeDirectory=" grep -q '^RuntimeDirectory=$' \
    "$CTR/etc/systemd/system/alpha.service.d/$DROP"
check "drop-in clears StateDirectory=" grep -q '^StateDirectory=$' \
    "$CTR/etc/systemd/system/alpha.service.d/$DROP"
check "tmpfiles created" test -f "$CTR/etc/tmpfiles.d/droidspaces-exec-directories.conf"
check "tmpfiles has /run/alpha" grep -q '^d /run/alpha 0755 root root -$' \
    "$CTR/etc/tmpfiles.d/droidspaces-exec-directories.conf"
check "tmpfiles has /var/lib/alpha" grep -q '^d /var/lib/alpha ' \
    "$CTR/etc/tmpfiles.d/droidspaces-exec-directories.conf"
check "tmpfiles has /var/cache/beta" grep -q '^d /var/cache/beta ' \
    "$CTR/etc/tmpfiles.d/droidspaces-exec-directories.conf"
check "reports two patched units" grep -q 'units patched: 2' "$WORK/19.out"
check "reports three tmpfiles entries" grep -q 'tmpfiles entries: 3' "$WORK/19.out"

CASE=ds-fix-container-systemd-idempotent
sum_before=$(sha256sum "$CTR/etc/tmpfiles.d/droidspaces-exec-directories.conf" | awk '{print $1}')
drops_before=$(find "$CTR/etc/systemd/system" -name "$DROP" | wc -l | tr -d ' ')
DS_MNT_ROOT=$MOCK/mnt run_script "$MOD/bin/ds-fix-container-systemd" testctr \
    >"$WORK/20.out" 2>&1
expect_eq "$?" 0
expect_eq "$(sha256sum "$CTR/etc/tmpfiles.d/droidspaces-exec-directories.conf" | awk '{print $1}')" \
    "$sum_before"
expect_eq "$(find "$CTR/etc/systemd/system" -name "$DROP" | wc -l | tr -d ' ')" "$drops_before"
expect_eq "$drops_before" 2
check "second run still reports two units" grep -q 'units patched: 2' "$WORK/20.out"

CASE=ds-fix-container-systemd-revert
DS_MNT_ROOT=$MOCK/mnt run_script "$MOD/bin/ds-fix-container-systemd" testctr --revert \
    >"$WORK/21.out" 2>&1
expect_eq "$?" 0
check "alpha drop-in removed" test ! -f "$CTR/etc/systemd/system/alpha.service.d/$DROP"
check "beta drop-in removed" test ! -f "$CTR/etc/systemd/system/beta.service.d/$DROP"
check "empty .d directory removed" test ! -d "$CTR/etc/systemd/system/alpha.service.d"
check "tmpfiles removed" test ! -f "$CTR/etc/tmpfiles.d/droidspaces-exec-directories.conf"
check "revert reports two removals" grep -q 'removed 2 drop-in' "$WORK/21.out"
check "unit files themselves are untouched" test -f "$CTR/usr/lib/systemd/system/alpha.service"
DS_MNT_ROOT=$MOCK/mnt run_script "$MOD/bin/ds-fix-container-systemd" testctr --revert \
    >"$WORK/21b.out" 2>&1
expect_eq "$?" 0
check "second revert reports zero removals" grep -q 'removed 0 drop-in' "$WORK/21b.out"

CASE=ds-fix-container-systemd-usage
run_script "$MOD/bin/ds-fix-container-systemd" >"$WORK/22.out" 2>&1
expect_eq "$?" 2
run_script "$MOD/bin/ds-fix-container-systemd" a b >"$WORK/23.out" 2>&1
expect_eq "$?" 2
run_script "$MOD/bin/ds-fix-container-systemd" nosuchctr >"$WORK/24.out" 2>&1
expect_eq "$?" 1

# ---------------------------------------------------------------------------
# 7. static guarantees
# ---------------------------------------------------------------------------
CASE=no-restart-commands
for f in "$ROOT"/modules/*/*.sh "$ROOT"/modules/*/bin/ds-guard \
    "$ROOT"/modules/*/bin/ds-userns-on "$ROOT"/modules/*/bin/ds-fix-container-systemd \
    "$ROOT"/modules/*/webroot/*.html; do
    if grep -Eq '(^|[;&|[:space:]])(reboot|svc power reboot|setprop ctl\.restart)([[:space:]]|$)' "$f"; then
        bad "restart command in $f"
    else
        ok
    fi
done

CASE=post-fs-data-never-loads
for f in "$ROOT"/modules/*/post-fs-data.sh; do
    if grep -q 'insmod' "$f"; then bad "insmod in $f"; else ok; fi
done

CASE=interactive-entry-exec-bits
# The interactive entry points are called directly by operators and by the
# KernelSU "Run" button, so the git index must carry mode 100755 (customize.sh
# chmods them again on device, but a source checkout should be executable too).
check "userns action.sh is executable" test -x "$ROOT/modules/userns/action.sh"
check "userns bin/ds-fix-container-systemd is executable" \
    test -x "$ROOT/modules/userns/bin/ds-fix-container-systemd"
check "userns bin/ds-userns-on is executable" test -x "$ROOT/modules/userns/bin/ds-userns-on"
check "userns bin/ds-guard is executable" test -x "$ROOT/modules/userns/bin/ds-guard"
check "stable bin/ds-guard is executable" test -x "$ROOT/modules/stable/bin/ds-guard"
check "stable bin/ds-fix-container-systemd is executable" \
    test -x "$ROOT/modules/stable/bin/ds-fix-container-systemd"
check "stable and userns ds-fix-container-systemd are byte-identical" \
    cmp -s "$ROOT/modules/stable/bin/ds-fix-container-systemd" \
           "$ROOT/modules/userns/bin/ds-fix-container-systemd"

CASE=stable-ds-fix-container-systemd
new_mock
stage_module stable
SCTR=$MOCK/mnt/Droidspaces/stablectr
mkdir -p "$SCTR/usr/lib/systemd/system" "$SCTR/etc/systemd/system"
cat >"$SCTR/usr/lib/systemd/system/demo.service" <<'UNIT'
[Service]
RuntimeDirectory=demo
UNIT
DS_MNT_ROOT=$MOCK/mnt run_script "$MOD/bin/ds-fix-container-systemd" stablectr \
    >"$WORK/sfix1.out" 2>&1
expect_eq "$?" 0
check "stable fixer wrote drop-in" \
    test -f "$SCTR/etc/systemd/system/demo.service.d/99-ds-no-exec-directory-idmap.conf"
check "stable fixer wrote tmpfiles" \
    grep -q '^d /run/demo 0755 root root -$' \
        "$SCTR/etc/tmpfiles.d/droidspaces-exec-directories.conf"
DS_MNT_ROOT=$MOCK/mnt run_script "$MOD/bin/ds-fix-container-systemd" stablectr --revert \
    >"$WORK/sfix2.out" 2>&1
expect_eq "$?" 0
check "stable fixer --revert removed drop-in" \
    test ! -f "$SCTR/etc/systemd/system/demo.service.d/99-ds-no-exec-directory-idmap.conf"
check "stable fixer --revert removed tmpfiles" \
    test ! -f "$SCTR/etc/tmpfiles.d/droidspaces-exec-directories.conf"

CASE=stable-v130-metadata
SPROP=$ROOT/modules/stable/module.prop
check "stable version=stable-nouserns-v1.3.0" grep -q '^version=stable-nouserns-v1\.3\.0$' "$SPROP"
check "stable versionCode=1300" grep -q '^versionCode=1300$' "$SPROP"
check "stable module.prop documents ds-fix-container-systemd" \
    grep -q 'ds-fix-container-systemd' "$SPROP"
check "stable common.sh defines ds_droidspaces()" \
    grep -q '^ds_droidspaces()' "$ROOT/modules/stable/common.sh"
check "stable customize.sh sets 0755 on ds-guard" \
    grep -q 'set_perm "\$MODPATH/bin/ds-guard" 0 0 0755' "$ROOT/modules/stable/customize.sh"
check "stable customize.sh sets 0755 on ds-fix-container-systemd" \
    grep -q 'set_perm "\$MODPATH/bin/ds-fix-container-systemd" 0 0 0755' \
        "$ROOT/modules/stable/customize.sh"

# ---------------------------------------------------------------------------
# 7b. stable over-the-top upgrade (T7 todo 3)
#
# Flashing stable-nouserns-v1.2.9 over a still-running older droid_lkm used to
# abort the installer: the install-time preflight ran gate 7, saw droid_lkm in
# /proc/modules and failed closed with DS_E_BACKEND (exit 16).  The installer
# now skips gate 7 at install time only.  The boot-time gate in service.sh is
# deliberately untouched and is re-asserted below, end to end.
# ---------------------------------------------------------------------------
CASE=stable-upgrade-install-preflight
new_mock
stage_module stable
# An over-the-top upgrade starts with the previous release still resident.
printf 'droid_lkm 1234567 0 - Live 0x0\n' >"$MOCK/proc/modules"
# customize.sh refuses any kernel outside the whitelist and the host kernel is
# not it, so the installer harness gets a fake uname reporting the mock release.
mkdir -p "$WORK/fakebin"
cat >"$WORK/fakebin/uname" <<FAKEUNAME
#!/bin/sh
case "\$1" in
-r) printf '%s\n' "$REL" ;;
*) printf 'Linux\n' ;;
esac
FAKEUNAME
chmod +x "$WORK/fakebin/uname"
# The shipped installer relies on the built-in BTF table (stable ships no
# etc/preflight.conf), so the STAGED copy gets a recording shim that pins the
# mock BTF digest and captures the real argv.  The source tree is untouched.
cat >"$MOD/bin/ds-preflight" <<'SHIM'
#!/bin/sh
printf '%s\n' "$@" >"$DS_INSTALL_ARGV"
exec "$DS_REAL_PREFLIGHT" --config "$DS_INSTALL_CONFIG" "$@"
SHIM
chmod +x "$MOD/bin/ds-preflight"
{
    printf 'btf_sha256.%s=%s\n' "$REL" \
        "$(sha256sum "$MOCK/sys/kernel/btf/vmlinux" | awk '{print $1}')"
    printf 'data_dir=/data\nmin_free_mib=64\npidns_init_inode=4026531836\n'
} >"$WORK/install-preflight.conf"
cat >"$WORK/ksu-installer.sh" <<'HARNESS'
#!/bin/sh
# Host stand-in for the KernelSU installer environment: $KSU, $MODPATH and the
# four helpers are everything customize.sh may rely on.
KSU=true
MODPATH=$1
ui_print() { printf '%s\n' "$*"; }
abort() { printf 'ABORT %s\n' "$*"; exit 1; }
set_perm() { :; }
set_perm_recursive() { :; }
. "$MODPATH/customize.sh"
HARNESS
DS_ROOT=$MOCK \
    DS_GUARD_DIR=$MOCK/data/adb/ds_guard \
    DS_STATE_DIR=$MOCK/dev/.xring_o1_droidspaces \
    DS_KSUD=$MOCK/data/adb/ksud \
    DS_INSTALL_ARGV=$WORK/install-argv.txt \
    DS_INSTALL_CONFIG=$WORK/install-preflight.conf \
    DS_REAL_PREFLIGHT=$HOST_PREFLIGHT \
    PATH="$WORK/fakebin:$MOCK/bin:$PATH" \
    sh "$WORK/ksu-installer.sh" "$MOD" >"$WORK/upgrade-install.out" 2>&1
expect_eq "$?" 0
check "installer completed instead of aborting" \
    grep -q '预检通过' "$WORK/upgrade-install.out"
check "installer never reached the abort path" \
    bash -c "! grep -q '^ABORT' '$WORK/upgrade-install.out'"
check "install-time preflight passed --no-backend-check" \
    grep -qx -- '--no-backend-check' "$WORK/install-argv.txt"
check "gate 7 is recorded as SKIP in preflight.log" \
    grep -q 'backend *SKIP' "$MOD/preflight.log"
check "the installer still loaded nothing" \
    bash -c "! grep -q 'insmod' '$MOD/load.log' 2>/dev/null"

CASE=stable-upgrade-gate7-regression
# Same mock state, same payload, but without the install-time skip: this is the
# exact command shape that used to abort every upgrade with exit 16.
DROID=$(sha256sum "$MOD/kernel/droid_lkm.ko" | awk '{print $1}')
"$HOST_PREFLIGHT" --root "$MOCK" --config "$WORK/install-preflight.conf" \
    --no-symbol-check --payload "$MOD/kernel/droid_lkm.ko" \
    --payload-sha256 "$DROID" >"$WORK/upgrade-gate7.out" 2>&1
expect_eq "$?" 16
check "gate 7 names the resident backend" \
    grep -q 'droid_lkm is resident' "$WORK/upgrade-gate7.out"
check "the block is DS_E_BACKEND, not a generic failure" \
    grep -q 'BLOCKED (exit 16)' "$WORK/upgrade-gate7.out"

CASE=stable-boot-gate7-retained
new_mock
stage_module stable
# A competing backend is resident at boot: droidspaces_ns plus the native PID
# namespace support it brings.  service.sh must still refuse to load anything.
printf 'droidspaces_ns 1234567 0 - Live 0x0\n' >"$MOCK/proc/modules"
printf 'ffff8000000000ff T pidns_operations\n' >>"$MOCK/proc/kallsyms"
run_script "$MOD/service.sh" >"$WORK/upgrade-boot.out" 2>&1
expect_eq "$?" 0
check "service.sh never passes the install-time skip" \
    bash -c "! grep -q -- '--no-backend-check' '$ROOT/modules/stable/service.sh'"
check "service.sh refused the load with exit 16" \
    grep -q 'ds-preflight refused the load (exit 16)' "$MOD/load.log"
check "service.sh loaded nothing" \
    bash -c "! grep -q 'insmod' '$MOD/load.log'"
check "service.sh published the block in status.txt" \
    grep -q '已拦截' "$MOD/status.txt"
check "the sentinel was never armed" test "$(seq_of armed_seq)" = 0
check "no disable file (the breaker did not fire)" test ! -f "$MOD/disable"

# ---------------------------------------------------------------------------
# 7c. KernelSU static read-only WebUI status panel (T24)
# ---------------------------------------------------------------------------
CASE=webui-static-panel
WEBROOT=$ROOT/modules/userns/webroot
WINDEX=$WEBROOT/index.html
check "webroot/index.html ships" test -f "$WINDEX"
check "webroot is one self-contained page" \
    test "$(find "$WEBROOT" -type f | wc -l | tr -d ' ')" -eq 1
check "valid HTML document" bash -c \
    "grep -qi '<!DOCTYPE html>' '$WINDEX' && grep -q '</html>' '$WINDEX'"
check "no external URL of any kind" \
    bash -c "! grep -qE 'https?://|//cdn' '$WINDEX'"
check "no external script, stylesheet or font" \
    bash -c "! grep -qE '<script[^>]+src=|<link[^>]+href=|@import|url\\(https?:' '$WINDEX'"
check "no network API" \
    bash -c "! grep -qE 'fetch\\(|XMLHttpRequest|WebSocket' '$WINDEX'"
check "no polling timer (nothing runs in the background)" \
    bash -c "! grep -qE 'setInterval\\(|setTimeout\\(' '$WINDEX'"
check "goes through the KernelSU exec bridge" grep -q 'ksu.exec' "$WINDEX"
check "lists all five payload modules" bash -c \
    "for m in droidspaces_ns ds_xt_addrtype ds_ip6table_nat ds_devtmpfs ds_macvlan; do grep -q \"\$m\" '$WINDEX' || exit 1; done"
check "shows the sentinel counters" bash -c \
    "grep -q 'armed_seq' '$WINDEX' && grep -q 'ok_seq' '$WINDEX'"
check "shows status.txt and preflight.log" bash -c \
    "grep -q 'status.txt' '$WINDEX' && grep -q 'preflight.log' '$WINDEX'"
check "read-only: no loader, no sentinel write, no file mutation" bash -c \
    "! grep -qEi 'insmod|rmmod|ksud module|chmod|chown|mkdir|tee ' '$WINDEX'"
check "no restart or kill command" bash -c \
    "! grep -qEi 'reboot|svc power|setprop ctl|pkill|killall' '$WINDEX'"
check "no host path or hand-off name" bash -c \
    "! grep -q -e '/ho""me/h""u' -e 'HA""ND""OFF' '$WINDEX'"

CASE=archives-exist
if [ ! -d "$ROOT/dist" ] || ! ls "$ROOT"/dist/*.zip >/dev/null 2>&1; then
    skip "no dist/ archives in a fresh clone (binaries stay out of git); run package-antibrick.py first for full coverage"
else
    for z in "$ROOT"/dist/*.zip; do
        [ -f "$z" ] && ok || bad "missing $z"
    done
fi

CASE=stable-archive-contents
SZIP=$ROOT/dist/xring-o1-droidspaces-stable-nouserns-v1.3.0-antibrick.zip
if [ -f "$SZIP" ]; then
    ok
    expect_eq "$(unzip -l "$SZIP" | grep -c 'kernel/.*\.ko')" 4
    check "stable archive carries no droidspaces-ns" bash -c "! unzip -l '$SZIP' | grep -q droidspaces-ns"
    check "stable archive carries no ds_xt_addrtype" bash -c "! unzip -l '$SZIP' | grep -q ds_xt_addrtype"
    check "stable archive carries ds-guard" unzip -l "$SZIP" | grep -q 'bin/ds-guard'
    check "stable archive carries ds-fix-container-systemd" unzip -l "$SZIP" | grep -q 'bin/ds-fix-container-systemd'
    check "stable ds-guard stored 0755" bash -c "unzip -Z '$SZIP' bin/ds-guard | grep -q '^-rwxr-xr-x'"
    check "stable ds-fix-container-systemd stored 0755" bash -c \
        "unzip -Z '$SZIP' bin/ds-fix-container-systemd | grep -q '^-rwxr-xr-x'"
    SWORK=$(mktemp -d "$ROOT/.work/stablezip.XXXXXX")
    unzip -q "$SZIP" -d "$SWORK"
    check "stable archive carries version=stable-nouserns-v1.3.0" \
        grep -q '^version=stable-nouserns-v1\.3\.0$' "$SWORK/module.prop"
    check "stable in-zip kernel/SHA256SUMS verifies 4/4" \
        bash -c "cd '$SWORK/kernel' && sha256sum -c SHA256SUMS >/dev/null"
    SSYN=0
    for f in "$SWORK"/*.sh "$SWORK"/bin/ds-guard "$SWORK"/bin/ds-fix-container-systemd; do
        sh -n "$f" || SSYN=1
    done
    check "every script in stable archive passes sh -n" test "$SSYN" -eq 0
    check "stable archive carries no reboot/restart/pkill/killall" \
        bash -c "! grep -rInE '(^|[;&|[:space:]])(reboot|svc power reboot|setprop ctl\\.(restart|boot)|pkill -f|killall)([[:space:]]|\$)' '$SWORK'"
    rm -rf "$SWORK"
else
    skip "missing $SZIP (fresh clone: build it with package-antibrick.py)"
fi

CASE=userns-archive-contents
ZIP=$ROOT/dist/xring-o1-droidspaces-userns-v35-v1.3.2-antibrick.zip
if [ -f "$ZIP" ]; then
    ok
    expect_eq "$(unzip -l "$ZIP" | grep -c 'kernel/.*\.ko')" 5
    check "archive carries sepolicy.rule" unzip -l "$ZIP" | grep -q sepolicy.rule
    check "archive carries no droid_lkm" bash -c "! unzip -l '$ZIP' | grep -q droid_lkm"
    check "archive carries action.sh" unzip -l "$ZIP" | grep -q ' action.sh'
    check "archive carries ds-fix-container-systemd" unzip -l "$ZIP" | grep -q 'ds-fix-container-systemd'
    check "action.sh stored 0755" bash -c "unzip -Z '$ZIP' action.sh | grep -q '^-rwxr-xr-x'"
    check "ds-fix-container-systemd stored 0755" bash -c \
        "unzip -Z '$ZIP' bin/ds-fix-container-systemd | grep -q '^-rwxr-xr-x'"
    check "archive carries the WebUI entry point" \
        bash -c "unzip -l '$ZIP' | grep -q 'webroot/index.html'"
    check "webroot/index.html stored 0644" bash -c \
        "unzip -Z '$ZIP' webroot/index.html | grep -q '^-rw-r--r--'"
    check "archive carries no reboot/restart/pkill/killall (WebUI included)" \
        bash -c "! unzip -p '$ZIP' webroot/index.html | grep -qEi 'reboot|pkill|killall'"
    check "archive ds-userns-on exposes T54 opt-in flags and safe defaults" \
        bash -c "unzip -p '$ZIP' bin/ds-userns-on | grep -q -- '--fuse-passthrough' && unzip -p '$ZIP' bin/ds-userns-on | grep -q -- '--overlayfs' && unzip -p '$ZIP' bin/ds-userns-on | grep -q 'ds_fuse_child_passthrough=0'"
else
    skip "missing $ZIP (fresh clone: build it with package-antibrick.py)"
fi

CASE=privacy-scan
if grep -rIl -e "/ho""me/h""u" -e "HA""ND""OFF" "$ROOT/modules" >/dev/null 2>&1; then
    bad "host path or hand-off name leaked into modules/"
else
    ok
fi

# ---------------------------------------------------------------------------
# 8. v1.3.2 formal release: T54-1/T54-3 built-in opt-in + strict kCFI
# ---------------------------------------------------------------------------
V132_KO_HASH=b3cb1735aa92b1cfe387c90bea7aba1c3194443f0097f56a82fd3c3452e64b9a
V131_KO_HASH=0a95d03a2160ade37a42faf1cba18e6a9bf171378803144e508e266cc3a210e7
V132_ZIP=$ROOT/dist/xring-o1-droidspaces-userns-v35-v1.3.2-antibrick.zip
V132_KO=$ROOT/modules/userns/kernel/droidspaces-ns-o1-fuse-pidref-v35-current.ko

CASE=v132-payload-hash
if [ -f "$V132_KO" ]; then
    check "ns payload on disk carries the audited v1.3.2 digest" \
        bash -c "sha256sum '$V132_KO' | grep -q '^$V132_KO_HASH'"
else
    skip "prebuilt ns payload absent in a fresh clone (binaries stay out of git); staged-copy digest gate is exercised via the dummy payload"
fi
check "kernel/SHA256SUMS pins the v1.3.2 digest" \
    grep -q "$V132_KO_HASH" "$ROOT/modules/userns/kernel/SHA256SUMS"
check "customize.sh verifies the v1.3.2 digest" \
    grep -q "$V132_KO_HASH" "$ROOT/modules/userns/customize.sh"
check "ds-userns-on USERNS_HASH is the v1.3.2 digest" \
    grep -q "USERNS_HASH=$V132_KO_HASH" "$ROOT/modules/userns/bin/ds-userns-on"
check "service.sh USERNS_HASH is the v1.3.2 digest" \
    grep -q "USERNS_HASH=$V132_KO_HASH" "$ROOT/modules/userns/service.sh"
check "no stale v1.3.1 digest left anywhere in modules/userns" \
    bash -c "! grep -rq $V131_KO_HASH '$ROOT/modules/userns'"
check "no stale v1.2.9 digest left anywhere in modules/userns" \
    bash -c "! grep -rq a8b677e4e2669f1ef1dc1d4c5522d97a0c1d89c23d7e8f749680c99df3ecbbce '$ROOT/modules/userns'"
check "no stale v1.2.8 digest left anywhere in modules/userns" \
    bash -c "! grep -rq e891b7797e56ee56852588ca1895b680a4319b00f3c5f58affb1941cb105a73c '$ROOT/modules/userns'"
check "no stale v1.2.7 digest left anywhere in modules/userns" \
    bash -c "! grep -rq c3c9ff0cacec28b54b3565c1eaf390db8a44867bb38eacaa89a7bb5fb12a4e38 '$ROOT/modules/userns'"
check "no stale v1.2.2 digest left anywhere in modules/userns" \
    bash -c "! grep -rq c0e72c08af50d72d0c86601e15fc1aa0d1615c45049d86e06c94844d9684fb30 '$ROOT/modules/userns'"
check "no stale v1.2.4 digest left anywhere in modules/userns" \
    bash -c "! grep -rq 0bcf981e6fac1851cc86543a4603e7fa493d6a5422571f11bf18472a2204b95d '$ROOT/modules/userns'"
check "no stale v1.2.5 digest left anywhere in modules/userns" \
    bash -c "! grep -rq 1dd6bf866a973053dc7f8c4878de2d71b0365c4bfd336b5d516cedd6578a2934 '$ROOT/modules/userns'"

CASE=v126-legacy-zips-preserved
V125_LEGACY=$ROOT/dist/xring-o1-droidspaces-userns-v35-v1.2.5-antibrick.zip
if [ -f "$V125_LEGACY" ]; then
    check "v1.2.5 zip still present with its original digest" \
        bash -c "sha256sum '$V125_LEGACY' | grep -q '^7d95ab5009f131c98287630c09b82f62e2673bff2f899326d31ca41d6e3b356e'"
else
    skip "v1.2.5 archive absent in a fresh clone (dist/ artefacts are Release-only)"
fi
V124_LEGACY=$ROOT/dist/xring-o1-droidspaces-userns-v35-v1.2.4-antibrick.zip
if [ -f "$V124_LEGACY" ]; then
    check "v1.2.4 zip still present with its original digest" \
        bash -c "sha256sum '$V124_LEGACY' | grep -q '^be546927d03984ccc2d582c4df1695024c78cb1c76d491ec1f207d633d873d51'"
else
    skip "v1.2.4 archive absent in a fresh clone (dist/ artefacts are Release-only)"
fi

CASE=v132-module-metadata
PROP=$ROOT/modules/userns/module.prop
check "version=v1.3.2-antibrick" grep -q '^version=v1\.3\.2-antibrick$' "$PROP"
check "module.prop documents the rstat NULL guards" grep -q 'css_rstat_flush' "$PROP"
check "module.prop documents PIDFD_GET_USER_NAMESPACE" grep -q 'PIDFD_GET_USER_NAMESPACE' "$PROP"
check "module.prop documents mode=standby" grep -q 'mode=standby' "$PROP"
check "module.prop documents L0->L1 in-place promotion" grep -q '原地晋升' "$PROP"
check "module.prop documents idmapped_binds" grep -q 'idmapped_binds' "$PROP"
check "module.prop documents ds_fuse_child_passthrough" grep -q 'ds_fuse_child_passthrough' "$PROP"
check "module.prop documents ds_userns_overlayfs" grep -q 'ds_userns_overlayfs' "$PROP"
check "module.prop documents --fuse-passthrough / --overlayfs opt-in" \
    bash -c "grep -q -- '--fuse-passthrough' '$PROP' && grep -q -- '--overlayfs' '$PROP'"
check "versionCode=1320" grep -q '^versionCode=1320$' "$PROP"

CASE=v132-formal-zip
if [ -f "$V132_ZIP" ]; then
    ok
    check "formal zip has a .sha256 sidecar" test -f "$V132_ZIP.sha256"
    check ".sha256 sidecar matches the archive" \
        bash -c "cd '$ROOT/dist' && sha256sum -c '$(basename "$V132_ZIP").sha256' >/dev/null"
    WORK132=$(mktemp -d "$ROOT/.work/v132zip.XXXXXX")
    unzip -q "$V132_ZIP" -d "$WORK132"
    check "formal zip unzips standalone" test -f "$WORK132/module.prop"
    check "formal zip carries the v1.3.2 digest in kernel/SHA256SUMS" \
        grep -q "$V132_KO_HASH" "$WORK132/kernel/SHA256SUMS"
    check "in-zip kernel/SHA256SUMS verifies 5/5" \
        bash -c "cd '$WORK132/kernel' && sha256sum -c SHA256SUMS >/dev/null"
    SYNFAIL=0
    for f in "$WORK132"/*.sh "$WORK132"/bin/ds-guard "$WORK132"/bin/ds-userns-on \
             "$WORK132"/bin/ds-fix-container-systemd; do
        sh -n "$f" || SYNFAIL=1
    done
    check "every script in the formal zip passes sh -n" test "$SYNFAIL" -eq 0
    check "formal zip carries no reboot/restart/pkill/killall" \
        bash -c "! grep -rInE '(^|[;&|[:space:]])(reboot|svc power reboot|setprop ctl\\.(restart|boot)|pkill -f|killall)([[:space:]]|\$)' '$WORK132'"
    check "formal zip docs opt-in flags in ds-userns-on" \
        bash -c "grep -q -- '--fuse-passthrough' '$WORK132/bin/ds-userns-on' && grep -q -- '--overlayfs' '$WORK132/bin/ds-userns-on'"
    rm -rf "$WORK132"
else
    skip "missing $V132_ZIP (fresh clone: build it with package-antibrick.py)"
fi

CASE=v124-legacy-zips-preserved
V122=$ROOT/dist/xring-o1-droidspaces-userns-v35-v1.2.2-antibrick.zip
if [ -f "$V122" ]; then
    check "v1.2.2 zip still present with its original digest" \
        bash -c "sha256sum '$V122' | grep -q '^ea274bf7eb410136dd1f62b25a32a547cba0b6b5f2bf3c727d4216735864be92'"
else
    skip "v1.2.2 archive absent in a fresh clone (dist/ artefacts are Release-only)"
fi
STABLE_ZIP=$ROOT/dist/xring-o1-droidspaces-stable-v1.2.0-antibrick.zip
if [ -f "$STABLE_ZIP" ]; then
    check "stable v1.2.0 zip still present with its original digest" \
        bash -c "sha256sum '$STABLE_ZIP' | grep -q '^3d5abc2a5d339bb307ce5e2fc438d4c35287e14f40989d509e45c5a988ba3e44'"
else
    skip "stable v1.2.0 archive absent in a fresh clone (dist/ artefacts are Release-only)"
fi

CASE=v124-0004-patch
P4=$REPO/patches/0004-port618-typeid-aware-16b-adrp-stub.patch
check "0004 patch exists" test -f "$P4"
check "0004 header documents the typeid root cause" \
    grep -q 'set_lookup' "$P4" && grep -q 'net_ns_get_ownership' "$P4"
check "0004 header documents patch_limit = size - 4" \
    grep -q 'sizeof(u32) ? size - sizeof(u32)' "$P4"
# The pristine LKM source tree lives next to this repo; locate it without
# hard-coding its name so this suite stays self-contained.  A fresh clone
# without that tree skips the apply checks instead of failing.
PARENT=$(cd "$REPO/.." && pwd)
LKM_SRC=$(cd "$PARENT" && ls -d Droidspaces-O1-*-20261208/Droidspaces-LKM 2>/dev/null | head -1)
if [ -z "$LKM_SRC" ]; then
    skip "pristine LKM source tree not found next to the repo; 0004 apply checks skipped"
fi
if [ -n "$LKM_SRC" ]; then
    P4WORK=$(mktemp -d "$ROOT/.work/p4.XXXXXX")
    mkdir -p "$P4WORK/src/port618"
    cp "$PARENT/$LKM_SRC/src/port618/hooks.c" "$P4WORK/src/port618/hooks.c"
    (cd "$P4WORK" && patch --dry-run -p1 -F0 < "$P4" >/dev/null 2>&1)
    check "0004 patch dry-applies -p1 with zero fuzz (-F0)" test $? -eq 0
    (cd "$P4WORK" && patch -p1 -F0 < "$P4" >/dev/null 2>&1)
    check "0004 patch really applies -p1 with zero fuzz (-F0)" test $? -eq 0
    check "patched hooks.c carries patch_limit()" \
        grep -q 'static unsigned long patch_limit' "$P4WORK/src/port618/hooks.c"
    check "patched hooks.c carries build_adrp_stub()" \
        grep -q 'static int build_adrp_stub' "$P4WORK/src/port618/hooks.c"
    check "patched hooks.c keeps the neighbour typeid intact by design" \
        grep -q "size > sizeof(u32) ? size - sizeof(u32) : 0" "$P4WORK/src/port618/hooks.c"
    rm -rf "$P4WORK"
fi

CASE=v125-0005-patch
P5=$REPO/patches/0005-userns-rstat-null-guard.patch
check "0005 patch exists" test -f "$P5"
check "0005 header documents the NULL+0x20 root cause" \
    grep -q 'ldr x10, \[x12, #0x20\]' "$P5"
check "0005 header documents both unguarded call sites" \
    grep -q 'css_rstat_updated_list' "$P5" && grep -q '__css_process_update_tree' "$P5"
check "0005 header documents the CSS_RELEASED release-path exception" \
    grep -q 'css_release_work_fn() sets CSS_RELEASED \*before\*' "$P5"
if [ -z "$LKM_SRC" ]; then
    skip "pristine LKM source tree not found next to the repo; 0005 apply/chain checks skipped"
fi
if [ -n "$LKM_SRC" ]; then
    P5WORK=$(mktemp -d "$ROOT/.work/p5.XXXXXX")
    mkdir -p "$P5WORK/src/port618" "$P5WORK/src/userns"
    cp "$PARENT/$LKM_SRC/src/port618/hooks.c" "$P5WORK/src/port618/hooks.c"
    cp "$PARENT/$LKM_SRC/src/userns/live.h" "$P5WORK/src/userns/live.h"
    cp "$PARENT/$LKM_SRC/src/userns/live-cgroup.c" "$P5WORK/src/userns/live-cgroup.c"
    cp "$PARENT/$LKM_SRC/Makefile" "$P5WORK/Makefile"
    (cd "$P5WORK" && patch --dry-run -p1 -F0 < "$P5" >/dev/null 2>&1)
    check "0005 patch dry-applies -p1 with zero fuzz (-F0)" test $? -eq 0
    (cd "$P5WORK" && patch -p1 -F0 < "$P5" >/dev/null 2>&1)
    check "0005 patch really applies -p1 with zero fuzz (-F0)" test $? -eq 0
    check "patched hooks.c hooks css_rstat_flush and css_rstat_updated" \
        grep -q 'HOOK("css_rstat_flush", ds_css_rstat_flush)' "$P5WORK/src/port618/hooks.c" && \
        grep -q 'HOOK("css_rstat_updated", ds_css_rstat_updated)' "$P5WORK/src/port618/hooks.c"
    check "patched live-cgroup.c removes the tree before put_css_set" \
        bash -c "grep -q 'ns_tree_remove(ns);' '$P5WORK/src/userns/live-cgroup.c' && \
                 sed -n '/void ds_userns_free_cgroup_ns/,/^}/p' '$P5WORK/src/userns/live-cgroup.c' | \
                 grep -q 'ns_tree_remove(ns);' "
    check "patched live-rstat.c carries the walk NULL guard (candidate A)" \
        grep -q 'updated_children_null_link' "$P5WORK/src/userns/live-rstat.c"
    check "patched live-rstat.c carries the backlog owner NULL guard (candidate B)" \
        grep -q 'backlog_owner_null' "$P5WORK/src/userns/live-rstat.c"
    check "patched live-rstat.c carries the CSS_RELEASED interception" \
        grep -q 'CSS_RELEASED' "$P5WORK/src/userns/live-rstat.c"
    check "patched live-rstat.c keeps the flush root NOT skipped when released" \
        grep -q 'css_release_work_fn() sets CSS_RELEASED \*before\* the flush' "$P5WORK/src/userns/live-rstat.c"
    check "patched live-rstat.c uses pr_warn_ratelimited" \
        grep -q 'pr_warn_ratelimited' "$P5WORK/src/userns/live-rstat.c"
    # 0004 then 0005 must chain on the pristine tree
    P5CHAIN=$(mktemp -d "$ROOT/.work/p5chain.XXXXXX")
    mkdir -p "$P5CHAIN/src/port618" "$P5CHAIN/src/userns"
    cp "$PARENT/$LKM_SRC/src/port618/hooks.c" "$P5CHAIN/src/port618/hooks.c"
    cp "$PARENT/$LKM_SRC/src/userns/live.h" "$P5CHAIN/src/userns/live.h"
    cp "$PARENT/$LKM_SRC/src/userns/live-cgroup.c" "$P5CHAIN/src/userns/live-cgroup.c"
    cp "$PARENT/$LKM_SRC/Makefile" "$P5CHAIN/Makefile"
    (cd "$P5CHAIN" && patch -s -p1 -F0 < "$REPO/patches/0004-port618-typeid-aware-16b-adrp-stub.patch" \
        && patch -s -p1 -F0 < "$P5" >/dev/null 2>&1)
    check "0004 then 0005 chain applies cleanly -p1 -F0" test $? -eq 0
    rm -rf "$P5WORK" "$P5CHAIN"
fi

CASE=v126-0006-patch
P6=$REPO/patches/0006-userns-pidfd-get-user-namespace.patch
check "0006 patch exists" test -f "$P6"
check "0006 header documents the 233/RUNTIME_DIRECTORY ENOPKG root cause" \
    grep -q '233/RUNTIME_DIRECTORY' "$P6" && grep -q 'ENOPKG' "$P6"
check "0006 header documents the NULL-safe to_ns_common guard" \
    grep -q 'to_ns_common(NULL)' "$P6"
if [ -z "$LKM_SRC" ]; then
    skip "pristine LKM source tree not found next to the repo; 0006 apply/chain checks skipped"
fi
if [ -n "$LKM_SRC" ]; then
    P6WORK=$(mktemp -d "$ROOT/.work/p6.XXXXXX")
    mkdir -p "$P6WORK/src/port618"
    cp "$PARENT/$LKM_SRC/src/port618/pidfd.c" "$P6WORK/src/port618/pidfd.c"
    (cd "$P6WORK" && patch --dry-run -p1 -F0 < "$P6" >/dev/null 2>&1)
    check "0006 patch dry-applies -p1 with zero fuzz (-F0)" test $? -eq 0
    (cd "$P6WORK" && patch -p1 -F0 < "$P6" >/dev/null 2>&1)
    check "0006 patch really applies -p1 with zero fuzz (-F0)" test $? -eq 0
    check "patched pidfd.c intercepts PIDFD_GET_USER_NAMESPACE under DS_USERNS_LIVE" \
        grep -q 'cmd != PIDFD_GET_USER_NAMESPACE' "$P6WORK/src/port618/pidfd.c"
    check "patched pidfd.c checks user_ns before to_ns_common()" \
        grep -q 'if (user_ns)' "$P6WORK/src/port618/pidfd.c"
    # 0004 -> 0005 -> 0006 must chain cleanly on the pristine tree
    P6CHAIN=$(mktemp -d "$ROOT/.work/p6chain.XXXXXX")
    mkdir -p "$P6CHAIN/src/port618" "$P6CHAIN/src/userns"
    cp "$PARENT/$LKM_SRC/src/port618/hooks.c" "$P6CHAIN/src/port618/hooks.c"
    cp "$PARENT/$LKM_SRC/src/port618/pidfd.c" "$P6CHAIN/src/port618/pidfd.c"
    cp "$PARENT/$LKM_SRC/src/userns/live.h" "$P6CHAIN/src/userns/live.h"
    cp "$PARENT/$LKM_SRC/src/userns/live-cgroup.c" "$P6CHAIN/src/userns/live-cgroup.c"
    cp "$PARENT/$LKM_SRC/Makefile" "$P6CHAIN/Makefile"
    (cd "$P6CHAIN" \
        && patch -s -p1 -F0 < "$REPO/patches/0004-port618-typeid-aware-16b-adrp-stub.patch" \
        && patch -s -p1 -F0 < "$REPO/patches/0005-userns-rstat-null-guard.patch" \
        && patch -s -p1 -F0 < "$P6" >/dev/null 2>&1)
    check "0004 -> 0005 -> 0006 chain applies cleanly -p1 -F0" test $? -eq 0
    rm -rf "$P6WORK" "$P6CHAIN"
fi

printf '\n%d passed, %d skipped, %d failed\n' "$PASS" "$SKIP" "$FAIL"
printf '(skips are expected on a fresh clone: dist/ archives, the pristine LKM\nsource tree and prebuilt payloads are not tracked in git)\n'
[ "$FAIL" -eq 0 ] || exit 1
exit 0
