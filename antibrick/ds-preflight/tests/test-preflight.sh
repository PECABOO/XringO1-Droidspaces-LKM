#!/bin/bash
# Host (x86_64) unit tests for ds-preflight.
#
# Every gate is exercised twice: once with a mock /proc + /sys tree that must
# pass, and once per failure mode that must be blocked with the documented
# exit code.  The suite runs entirely inside the repository work directory and
# never touches the real /proc, /sys or /data.
#
# SPDX-License-Identifier: GPL-2.0-only
set -u

HERE=$(cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(cd -- "$HERE/.." && pwd)
BIN=${DS_PREFLIGHT_HOST:-$ROOT/build/ds-preflight-host}
SYMS=$ROOT/src/import-symbols.txt
REL_G284=6.18.21-android17-5-g284297031c53-abogki553682993-4k
REL_G1D099=6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k
REL_BOGUS=6.18.21-android17-5-gdeadbeefdead-abogki000000000-4k

PASS=0
FAIL=0
SKIP=0
CASE=

mkdir -p "$ROOT/../.work"
WORK=$(mktemp -d "$ROOT/../.work/preflight-tests.XXXXXX") || exit 1
trap 'rm -rf "$WORK"' EXIT

ok() { PASS=$((PASS + 1)); }
bad() {
    FAIL=$((FAIL + 1))
    printf 'FAIL [%s] %s\n' "$CASE" "$*" >&2
}
skip() {
    SKIP=$((SKIP + 1))
    printf 'SKIP [%s] %s\n' "$CASE" "$*" >&2
}

# run <expected-exit> <args...>; captures stdout/stderr in $OUT
run() {
    local want=$1
    shift
    OUT=$("$BIN" "$@" 2>&1)
    RC=$?
    if [ "$RC" -ne "$want" ]; then
        bad "exit $RC, want $want :: $* :: $OUT"
        return 1
    fi
    ok
    return 0
}

contains() {
    case "$OUT" in
    *"$1"*) ok ;;
    *) bad "output lacks '$1' :: $OUT" ;;
    esac
}

lacks() {
    case "$OUT" in
    *"$1"*) bad "output unexpectedly contains '$1' :: $OUT" ;;
    *) ok ;;
    esac
}

# --------------------------------------------------------------------------
# Mock root builder
# --------------------------------------------------------------------------

# new_root <name> [release]
new_root() {
    local name=$1
    local rel=${2:-$REL_G284}
    local dir=$WORK/$name

    mkdir -p "$dir/proc/sys/kernel" "$dir/proc/self/ns" \
        "$dir/sys/kernel/btf" "$dir/sys/fs/selinux" "$dir/data"
    printf '%s\n' "$rel" >"$dir/proc/sys/kernel/osrelease"
    printf 'mock-btf-for-%s\n' "$rel" >"$dir/sys/kernel/btf/vmlinux"
    printf '1\n' >"$dir/sys/fs/selinux/enforce"
    printf '0\n' >"$dir/proc/sys/kernel/panic_on_warn"
    printf '0\n' >"$dir/proc/sys/kernel/panic_on_oops"
    : >"$dir/proc/modules"
    ln -sf 'pid:[4026531836]' "$dir/proc/self/ns/pid"
    ln -sf 'ipc:[4026531839]' "$dir/proc/self/ns/ipc"
    awk '{ printf "ffff8000%08x T %s\n", NR, $3 }' "$SYMS" \
        >"$dir/proc/kallsyms"
    printf 'ffff800000000001 T module_layout\n' >>"$dir/proc/kallsyms"
    printf 'mock payload\n' >"$dir/payload.ko"
    printf '%s\n' "$dir"
}

# config_for <root> <release>: writes a config pinning the mock BTF digest
config_for() {
    local dir=$1 rel=$2 cfg=$1/preflight.conf
    local sha
    sha=$(sha256sum "$dir/sys/kernel/btf/vmlinux" | awk '{print $1}')
    {
        printf 'btf_sha256.%s=%s\n' "$rel" "$sha"
        printf 'data_dir=/data\n'
    } >"$cfg"
    printf '%s\n' "$cfg"
}

base_args() {
    local dir=$1 cfg=$2
    printf '%s\n' --root "$dir" --config "$cfg"
}

# --------------------------------------------------------------------------
# 0. sanity
# --------------------------------------------------------------------------
CASE=sanity
[ -x "$BIN" ] || { echo "missing host binary $BIN (run make host)" >&2; exit 1; }
[ -r "$SYMS" ] || { echo "missing $SYMS" >&2; exit 1; }
"$BIN" --help >/dev/null 2>&1 && ok || bad "--help failed"

# --------------------------------------------------------------------------
# 1. gate 1 - release whitelist
# --------------------------------------------------------------------------
CASE=gate1-pass-g284
R=$(new_root g1a)
C=$(config_for "$R" "$REL_G284")
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check
contains "release"
contains "OK"

CASE=gate1-pass-g1d099
R=$(new_root g1b "$REL_G1D099")
C=$(config_for "$R" "$REL_G1D099")
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check

CASE=gate1-fail-unknown
R=$(new_root g1c "$REL_BOGUS")
C=$(config_for "$R" "$REL_BOGUS")
# shellcheck disable=SC2046
run 10 $(base_args "$R" "$C") --no-symbol-check
contains "not whitelisted"

CASE=gate1-pass-extended
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check --allow-release "$REL_BOGUS"

CASE=gate1-fail-uname-override
R=$(new_root g1d)
C=$(config_for "$R" "$REL_G284")
# shellcheck disable=SC2046
run 10 $(base_args "$R" "$C") --release "$REL_BOGUS" --no-symbol-check

# --------------------------------------------------------------------------
# 2. gate 2 - BTF digest
# --------------------------------------------------------------------------
CASE=gate2-pass
R=$(new_root g2a)
C=$(config_for "$R" "$REL_G284")
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check

CASE=gate2-fail-mismatch
printf 'tampered\n' >"$R/sys/kernel/btf/vmlinux"
# shellcheck disable=SC2046
run 11 $(base_args "$R" "$C") --no-symbol-check
contains "mismatch"

CASE=gate2-fail-missing
rm -f "$R/sys/kernel/btf/vmlinux"
# shellcheck disable=SC2046
run 11 $(base_args "$R" "$C") --no-symbol-check

CASE=gate2-fail-no-record
R=$(new_root g2b "$REL_G1D099")
C=$(config_for "$R" "$REL_G284")   # digest recorded for another release only
# shellcheck disable=SC2046
run 11 $(base_args "$R" "$C") --no-symbol-check
contains "no recorded BTF digest"

CASE=gate2-skip
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check --no-btf-check
contains "SKIP"

# --------------------------------------------------------------------------
# 3. gate 3 - 731 imported symbols
# --------------------------------------------------------------------------
CASE=gate3-pass-all-731
R=$(new_root g3a)
C=$(config_for "$R" "$REL_G284")
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C")
contains "731/731 present"

CASE=gate3-fail-one-missing
grep -v ' T zap_other_threads$' "$R/proc/kallsyms" >"$R/proc/kallsyms.new"
mv "$R/proc/kallsyms.new" "$R/proc/kallsyms"
# shellcheck disable=SC2046
run 12 $(base_args "$R" "$C")
contains "1/731 missing"
contains "zap_other_threads"

CASE=gate3-fail-kallsyms-absent
mv "$R/proc/kallsyms" "$R/proc/kallsyms.hidden"
# shellcheck disable=SC2046
run 12 $(base_args "$R" "$C")
contains "cannot read"
mv "$R/proc/kallsyms.hidden" "$R/proc/kallsyms"

CASE=gate3-external-list
R=$(new_root g3b)
C=$(config_for "$R" "$REL_G284")
printf 'ffff800000000001 T module_layout\n' >"$WORK/two.txt"
printf 'ffff800000000002 T zap_other_threads\n' >>"$WORK/two.txt"
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --symbols "$WORK/two.txt"
contains "2/2 present"

CASE=gate3-skip
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check
contains "SKIP"

# --------------------------------------------------------------------------
# 4. gate 4 - SELinux
# --------------------------------------------------------------------------
CASE=gate4-pass-enforcing
R=$(new_root g4a)
C=$(config_for "$R" "$REL_G284")
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check
contains "Enforcing"

CASE=gate4-pass-permissive
printf '0\n' >"$R/sys/fs/selinux/enforce"
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check
contains "Permissive"

CASE=gate4-fail-disabled
rm -rf "$R/sys/fs/selinux"
# shellcheck disable=SC2046
run 13 $(base_args "$R" "$C") --no-symbol-check
contains "SELinux disabled"

CASE=gate4-fail-unreadable
mkdir -p "$R/sys/fs/selinux"
# shellcheck disable=SC2046
run 13 $(base_args "$R" "$C") --no-symbol-check

# --------------------------------------------------------------------------
# 5. gate 5 - panic_on_warn
# --------------------------------------------------------------------------
CASE=gate5-fail-panic-on-warn
R=$(new_root g5a)
C=$(config_for "$R" "$REL_G284")
printf '1\n' >"$R/proc/sys/kernel/panic_on_warn"
# shellcheck disable=SC2046
run 14 $(base_args "$R" "$C") --no-symbol-check
contains "panic_on_warn=1"

CASE=gate5-fail-unreadable
rm -f "$R/proc/sys/kernel/panic_on_warn"
# shellcheck disable=SC2046
run 14 $(base_args "$R" "$C") --no-symbol-check

CASE=gate5-pass-zero
printf '0\n' >"$R/proc/sys/kernel/panic_on_warn"
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check

# --------------------------------------------------------------------------
# 6. gate 6 - panic_on_oops downgrade
# --------------------------------------------------------------------------
CASE=gate6-downgrade
printf '1\n' >"$R/proc/sys/kernel/panic_on_oops"
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check
contains "DOWNGRADE_L0_ONLY"
contains "L0_ONLY"

CASE=gate6-require-l1
# shellcheck disable=SC2046
run 15 $(base_args "$R" "$C") --no-symbol-check --require-l1

CASE=gate6-strict
# shellcheck disable=SC2046
run 15 $(base_args "$R" "$C") --no-symbol-check --strict-panic-on-oops

CASE=gate6-pass-zero
printf '0\n' >"$R/proc/sys/kernel/panic_on_oops"
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check
lacks "DOWNGRADE_L0_ONLY"

# --------------------------------------------------------------------------
# 7. gate 7 - single backend
# --------------------------------------------------------------------------
CASE=gate7-fail-droid-lkm
R=$(new_root g7a)
C=$(config_for "$R" "$REL_G284")
printf 'droid_lkm 1234567 0 - Live 0x0\n' >"$R/proc/modules"
# shellcheck disable=SC2046
run 16 $(base_args "$R" "$C") --no-symbol-check
contains "droid_lkm is resident"

CASE=gate7-pass-idempotent
printf 'droidspaces_ns 1234567 0 - Live 0x0\n' >"$R/proc/modules"
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check
contains "idempotent"

CASE=gate7-pass-idempotent-explicit-userns
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check --for-backend droidspaces_ns
contains "idempotent"

CASE=gate7-fail-droidspaces-ns-for-stable
# shellcheck disable=SC2046
run 16 $(base_args "$R" "$C") --no-symbol-check --for-backend droid_lkm
contains "droidspaces_ns is resident"

CASE=gate7-fail-droidspaces-ns-inferred-payload
printf 'dummy droid_lkm payload\n' >"$WORK/droid_lkm.ko"
DROID_SHA=$(sha256sum "$WORK/droid_lkm.ko" | awk '{print $1}')
# shellcheck disable=SC2046
run 16 $(base_args "$R" "$C") --no-symbol-check \
    --payload "$WORK/droid_lkm.ko" --payload-sha256 "$DROID_SHA"
contains "droidspaces_ns is resident"

CASE=usage-bad-for-backend
run 2 --for-backend bogus

CASE=gate7-fail-foreign-pidns
: >"$R/proc/modules"
ln -sf 'pid:[4026532245]' "$R/proc/self/ns/pid"
# shellcheck disable=SC2046
run 16 $(base_args "$R" "$C") --no-symbol-check
contains "initial namespace"

CASE=gate7-fail-native-pidns
ln -sf 'pid:[4026531836]' "$R/proc/self/ns/pid"
printf 'ffff8000000000ff T pidns_operations\n' >>"$R/proc/kallsyms"
# shellcheck disable=SC2046
run 16 $(base_args "$R" "$C") --no-symbol-check
contains "pidns_operations"

CASE=gate7-fail-no-ns-link
rm -f "$R/proc/self/ns/pid"
# shellcheck disable=SC2046
run 16 $(base_args "$R" "$C") --no-symbol-check

CASE=gate7-skip-install-time
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check --no-backend-check
contains "SKIP"

# --------------------------------------------------------------------------
# 8. gate 8 - payload digest and free space
# --------------------------------------------------------------------------
CASE=gate8-pass
R=$(new_root g8a)
C=$(config_for "$R" "$REL_G284")
SHA=$(sha256sum "$R/payload.ko" | awk '{print $1}')
# shellcheck disable=SC2046
run 0 $(base_args "$R" "$C") --no-symbol-check \
    --payload "$R/payload.ko" --payload-sha256 "$SHA"
contains "verified"

CASE=gate8-fail-digest
# shellcheck disable=SC2046
run 17 $(base_args "$R" "$C") --no-symbol-check \
    --payload "$R/payload.ko" \
    --payload-sha256 0000000000000000000000000000000000000000000000000000000000000000
contains "mismatch"

CASE=gate8-fail-missing-payload
# shellcheck disable=SC2046
run 17 $(base_args "$R" "$C") --no-symbol-check \
    --payload "$R/absent.ko" --payload-sha256 "$SHA"

CASE=gate8-fail-space
# The threshold must be derived from the filesystem that actually hosts the
# mock root.  A fixed absolute value (the old 999999999) only forces a FAIL on
# filesystems that report less free space than that value, so on a large volume
# - or a mount that fabricates a huge f_bavail (some overlay / network / FUSE
# filesystems) - gate 8 legitimately passed and this case wrongly exited 0.
# df -Pm floors f_bavail * f_frsize to MiB, so +2 always lands above the real
# free space and the gate must fail with DS_E_SPACE (18) on any filesystem.
SPACE_MIB=$(df -Pm "$R/data" | awk 'NR==2{print $4}')
# shellcheck disable=SC2046
run 18 $(base_args "$R" "$C") --no-symbol-check --min-free-mib $((SPACE_MIB + 2))
contains "free"

CASE=gate8-fail-no-data
rm -rf "$R/data"
# shellcheck disable=SC2046
run 18 $(base_args "$R" "$C") --no-symbol-check

# --------------------------------------------------------------------------
# 9. reporting, ordering, config
# --------------------------------------------------------------------------
CASE=report-all-gates
R=$(new_root g9a)
C=$(config_for "$R" "$REL_G284")
printf '1\n' >"$R/proc/sys/kernel/panic_on_warn"
# shellcheck disable=SC2046
run 14 $(base_args "$R" "$C") --no-symbol-check --all
contains "[1/8]"
contains "[8/8]"
contains "BLOCKED"

CASE=report-first-failure-wins
# gate 1 fails, gate 5 also fails: exit code must be gate 1's
# shellcheck disable=SC2046
run 10 $(base_args "$R" "$C") --no-symbol-check --all --release "$REL_BOGUS"

CASE=report-json
printf '0\n' >"$R/proc/sys/kernel/panic_on_warn"
# shellcheck disable=SC2046
"$BIN" $(base_args "$R" "$C") --no-symbol-check --json >"$WORK/out.json" 2>&1
RC=$?
[ "$RC" -eq 0 ] && ok || bad "json exit $RC"
python3 - "$WORK/out.json" <<'PY' && ok || bad "json not parseable"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["exit"] == 0, d
assert len(d["gates"]) == 8, d
assert [g["gate"] for g in d["gates"]] == list(range(1, 9)), d
assert all(g["status"] in ("OK", "SKIP", "WARN", "FAIL") for g in d["gates"]), d
PY

CASE=report-json-blocked
# shellcheck disable=SC2046
"$BIN" $(base_args "$R" "$C") --no-symbol-check --json --release "$REL_BOGUS" \
    >"$WORK/out2.json" 2>&1
python3 - "$WORK/out2.json" <<'PY' && ok || bad "blocked json wrong"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["exit"] == 10, d
assert d["gates"][0]["status"] == "FAIL", d
PY

CASE=usage-unknown-option
run 2 --definitely-not-an-option

CASE=usage-missing-value
run 2 --root

# --------------------------------------------------------------------------
# 10. regression: statvfs "unknown free space" must fail closed (exit 18)
#
# Some sandboxed / FUSE / network filesystems report their free-block count as
# unknown (f_bavail filled with ~0, read back as a negative count).  A naive
# (u64)f_bavail * f_frsize overflows and the gate used to misread that as
# petabytes of free space, so gate 8 wrongly PASSED.  Reproduced here with an
# LD_PRELOAD statvfs shim; skipped when no compiler or preload is available.
# --------------------------------------------------------------------------
CASE=gate8-fail-unknown-free-space
SHIM=$WORK/shim-statvfs.so
cat >"$WORK/shim-statvfs.c" <<'EOF'
#define _GNU_SOURCE
#include <sys/statvfs.h>
#include <dlfcn.h>
#include <stdlib.h>
int statvfs(const char *path, struct statvfs *buf)
{
    int (*real)(const char *, struct statvfs *) = dlsym(RTLD_NEXT, "statvfs");
    int rc = real(path, buf);
    if (rc == 0)
        buf->f_bavail = (fsblkcnt_t)-1; /* "unknown", as FUSE layers report */
    return rc;
}
EOF
# Thresholds are always derived from the real filesystem hosting the mock root;
# a fixed constant would reintroduce exactly the bug this case pins down.
SPACE_MIB=$(df -Pm "$R/data" | awk 'NR==2{print $4}')
if cc -O2 -fPIC -shared -o "$SHIM" "$WORK/shim-statvfs.c" -ldl 2>/dev/null; then
    # shellcheck disable=SC2046
    OUT=$(LD_PRELOAD="$SHIM" "$BIN" $(base_args "$R" "$C") --no-symbol-check \
        --min-free-mib $((SPACE_MIB + 2)) 2>&1)
    RC=$?
    if [ "$RC" -eq 18 ] && printf '%s' "$OUT" | grep -q 'not trustworthy'; then
        ok
    else
        bad "exit $RC, want 18 (fail closed on unknown free space) :: $OUT"
    fi
    # Sanity: with the shim gone the same threshold still fails with 18, but
    # for the plain "not enough free space" reason.  LD_PRELOAD is cleared
    # explicitly: the suite itself may have been started under a preload.
    # shellcheck disable=SC2046
    OUT=$(env -u LD_PRELOAD "$BIN" $(base_args "$R" "$C") --no-symbol-check \
        --min-free-mib $((SPACE_MIB + 2)) 2>&1)
    RC=$?
    if [ "$RC" -eq 18 ] && printf '%s' "$OUT" | grep -q 'has .* MiB free, need'; then
        ok
    else
        bad "exit $RC, want 18 without the shim :: $OUT"
    fi
else
    skip "cc or LD_PRELOAD unavailable; overflow regression not exercised here"
fi

# --------------------------------------------------------------------------
# 11. regression: an explicit CLI option must beat the config file no matter
# where --config appears on the command line.
#
# The parser used to call load_config() inline, so `--min-free-mib X --config
# FILE` let the config's min_free_mib=64 silently undo the operator's (or the
# test's) explicit threshold.  That order-dependent clobbering is what let the
# old gate8-fail-space case pass on large filesystems.
# --------------------------------------------------------------------------
CASE=cli-overrides-config-any-order
SPACE_MIB=$(df -Pm "$R/data" | awk 'NR==2{print $4}')
BIG=$((SPACE_MIB + 2))
# shellcheck disable=SC2046
OUT=$("$BIN" --root "$R" --min-free-mib "$BIG" --config "$C" --no-symbol-check 2>&1)
RC=$?
[ "$RC" -eq 18 ] && ok || bad "CLI before --config: exit $RC, want 18 :: $OUT"
# shellcheck disable=SC2046
OUT=$("$BIN" --root "$R" --config "$C" --min-free-mib "$BIG" --no-symbol-check 2>&1)
RC=$?
[ "$RC" -eq 18 ] && ok || bad "CLI after --config: exit $RC, want 18 :: $OUT"
# The config value must still apply when the CLI stays silent.
# shellcheck disable=SC2046
OUT=$("$BIN" --root "$R" --config "$C" --no-symbol-check 2>&1)
RC=$?
[ "$RC" -eq 0 ] && ok || bad "config-only threshold: exit $RC, want 0 :: $OUT"

# --------------------------------------------------------------------------
printf '\n%d passed, %d skipped, %d failed\n' "$PASS" "$SKIP" "$FAIL"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
