#!/bin/sh
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
#
# test-t53-btf-engine.sh - Automated test suite for T53 BTF-driven cross-OTA
# adaptation & multi-BTF dispatcher toolchain.
#
# Environment variables (optional; required only for real-BTF/KO checks):
#   T53_G284_BTF   Path to g284-vmlinux.btf
#   T53_V35_BTF    Path to v35-tested.btf
#   T53_USERNS_KO  Path to droidspaces_ns.ko
#   T53_STABLE_KO  Path to droid_lkm.ko
#   T53_OUT_DIR    Directory for generated snapshot/report/header outputs (default: temp dir)

set -u

TEST_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(CDPATH='' cd -- "$TEST_DIR/../.." && pwd)
SCRIPTS_DIR="$REPO_ROOT/scripts"
AUDIT_PY="$SCRIPTS_DIR/btf-ota-audit.py"
MANIFEST_PY="$SCRIPTS_DIR/multi-btf-manifest.py"
DISPATCH_SH="$SCRIPTS_DIR/multi-btf-dispatcher.sh"

G284_BTF=${T53_G284_BTF:-${G284_BTF:-}}
V35_BTF=${T53_V35_BTF:-${V35_BTF:-}}
USERNS_KO=${T53_USERNS_KO:-${USERNS_KO:-}}
STABLE_KO=${T53_STABLE_KO:-${STABLE_KO:-}}

G284_SHA="12d583a3afc87e1929df179977c8f8e6de8789afd521acdf99fafcad6c93b79d"
G284_UNAME="6.18.21-android17-5-g284297031c53-abogki553682993-4k"
G999_UNAME="6.18.21-android17-5-g999999999999-abogki999999999-4k"

PASS=0
FAIL=0
SKIP=0
WORK=$(mktemp -d "${TMPDIR:-/tmp}/t53-test.XXXXXX")
trap 'rm -rf "$WORK"' EXIT

OUT_DIR=${T53_OUT_DIR:-$WORK}
mkdir -p "$OUT_DIR"

ok() {
    PASS=$((PASS + 1))
    printf '  [PASS] %s\n' "$1"
}

bad() {
    FAIL=$((FAIL + 1))
    printf '  [FAIL] %s\n' "$1"
}

skip() {
    SKIP=$((SKIP + 1))
    printf '  [SKIP] %s\n' "$1"
}

printf '=== T53 BTF Engine Automated Test Suite ===\n'

# 1. Static checks (syntax + lint + forbidden command scan)
printf '\n[1] Static syntax, shellcheck & forbidden-command checks\n'
if python3 -m py_compile "$AUDIT_PY" "$MANIFEST_PY"; then
    ok "py_compile btf-ota-audit.py & multi-btf-manifest.py"
else
    bad "py_compile failed"
fi

if sh -n "$DISPATCH_SH" && sh -n "$0"; then
    ok "sh -n multi-btf-dispatcher.sh & test-t53-btf-engine.sh"
else
    bad "sh -n failed"
fi

if command -v shellcheck >/dev/null 2>&1; then
    if shellcheck -S warning -s sh "$DISPATCH_SH"; then
        ok "shellcheck -S warning -s sh multi-btf-dispatcher.sh (0 warnings)"
    else
        bad "shellcheck warnings on multi-btf-dispatcher.sh"
    fi
else
    skip "shellcheck unavailable"
fi

if grep -Eq '(^|[;&|[:space:]\(])(reboot|svc power reboot|setprop ctl\.restart)([[:space:]]|$)' "$DISPATCH_SH"; then
    bad "multi-btf-dispatcher.sh contains forbidden restart command"
else
    ok "multi-btf-dispatcher.sh free of forbidden restart commands"
fi

# 2. Real g284-vmlinux.btf baseline audit + header generation + self-diff
printf '\n[2] Real g284-vmlinux.btf extraction, self-audit & C header check\n'
SNAP_JSON="$OUT_DIR/g284-baseline-snapshot.json"
HDR_OUT="$OUT_DIR/generated_btf_layout_check.h"
SELF_REPORT="$OUT_DIR/g284-self-audit-report.json"

HAS_G284=0
if [ -n "$G284_BTF" ] && [ -r "$G284_BTF" ]; then
    HAS_G284=1
fi

if [ "$HAS_G284" -eq 1 ]; then
    set -- --baseline "$G284_BTF" --target "$G284_BTF" \
        --dump-snapshot "$SNAP_JSON" \
        --json-out "$SELF_REPORT" \
        --header-out "$HDR_OUT"
    if [ -n "$USERNS_KO" ] && [ -r "$USERNS_KO" ]; then
        set -- "$@" --ko "$USERNS_KO"
    fi
    if [ -n "$STABLE_KO" ] && [ -r "$STABLE_KO" ]; then
        set -- "$@" --ko "$STABLE_KO"
    fi
    if python3 "$AUDIT_PY" "$@"; then
        ok "btf-ota-audit.py real g284 vs g284 PASS"
    else
        bad "btf-ota-audit.py real g284 vs g284 failed"
    fi

    if python3 - "$SELF_REPORT" "$SNAP_JSON" "$G284_SHA" <<'PY'
import json, sys
rep = json.load(open(sys.argv[1]))
snap = json.load(open(sys.argv[2]))
want_sha = sys.argv[3]
assert rep["baseline_sha256"] == want_sha, f"sha mismatch: {rep['baseline_sha256']}"
assert rep["verdict"] == "PASS"
assert rep["summary"]["drift_count"] == 0
# Sanity check core kernel structs exist and have non-zero sizes
for s in ("task_struct", "nsproxy", "user_namespace", "cred", "mount", "net", "ucounts", "pid"):
    assert s in snap["structs"], f"missing {s}"
    assert snap["structs"][s]["size"] > 0, f"zero size for {s}"
assert snap["structs"]["nsproxy"]["size"] == 72
assert snap["structs"]["nsproxy"]["members"]["mnt_ns"]["byte_offset"] == 24
assert snap["structs"]["nsproxy"]["members"]["pid_ns_for_children"]["byte_offset"] == 32
assert snap["structs"]["nsproxy"]["members"]["net_ns"]["byte_offset"] == 40
assert "create_user_ns" not in snap["functions"] or isinstance(snap["functions"]["create_user_ns"]["ret_type"], str)
print(f"    verified g284 sha={want_sha[:16]}... structs={len(snap['structs'])} funcs={len(snap['functions'])} fields={rep['summary']['matched_fields']}")
PY
    then
        ok "g284 snapshot SHA-256 & core struct offsets verified"
    else
        bad "g284 snapshot verification failed"
    fi

    if [ -f "$HDR_OUT" ] && grep -q '_Static_assert(offsetof(struct nsproxy, mnt_ns) == DS_BTF_OFF_NSPROXY_MNT_NS' "$HDR_OUT"; then
        ok "generated_btf_layout_check.h contains _Static_assert offset checks"
    else
        bad "generated_btf_layout_check.h missing expected _Static_assert"
    fi

    if command -v gcc >/dev/null 2>&1; then
        printf '#include "%s"\nint t53_hdr_ok = 1;\n' "$HDR_OUT" >"$WORK/hdr_check.c"
        if gcc -std=c11 -Wall -Wextra -Werror -fsyntax-only "$WORK/hdr_check.c"; then
            ok "generated_btf_layout_check.h compiles cleanly under gcc -std=c11 -Werror"
        else
            bad "generated_btf_layout_check.h failed gcc syntax check"
        fi
    fi
else
    skip "T53_G284_BTF not set or unreadable; skipping real g284 audit"
fi

# 3. Cross-check g284-vmlinux.btf vs v35-tested.btf (shared structs)
printf '\n[3] Real g284-vmlinux.btf vs v35-tested.btf shared-struct cross-check\n'
XCHK_REPORT="$OUT_DIR/g284-vs-v35-crosscheck.json"
if [ "$HAS_G284" -eq 1 ] && [ -n "$V35_BTF" ] && [ -r "$V35_BTF" ]; then
    if python3 "$AUDIT_PY" \
        --baseline "$G284_BTF" \
        --target "$V35_BTF" \
        --shared-only \
        --normalize-fwd \
        --json-out "$XCHK_REPORT"; then
        ok "g284 vs v35-tested.btf shared-only (--normalize-fwd) cross-check PASS (0 layout/offset drifts)"
    else
        bad "g284 vs v35-tested.btf shared-only (--normalize-fwd) cross-check failed"
    fi
else
    skip "T53_G284_BTF or T53_V35_BTF not set/readable; skipping cross-check"
fi

# 4. Synthetic drift negative tests for btf-ota-audit.py
printf '\n[4] Synthetic drift fail-closed tests for btf-ota-audit.py\n'
if [ "$HAS_G284" -eq 1 ]; then
    run_drift_case() {
        _case=$1
        _mut_py=$2
        _want_kind=$3
        _mut_json="$WORK/mut_${_case}.json"
        _rep_json="$WORK/rep_${_case}.json"
        python3 - "$SNAP_JSON" "$_mut_json" "$_mut_py" <<'PY'
import json, sys
snap = json.load(open(sys.argv[1]))
exec(sys.argv[3], {"snap": snap})
json.dump(snap, open(sys.argv[2], "w"), indent=2)
PY
        python3 "$AUDIT_PY" --baseline "$G284_BTF" --target-json "$_mut_json" --json-out "$_rep_json" >/dev/null 2>&1
        _rc=$?
        if [ "$_rc" -eq 10 ] && grep -q "\"kind\": \"$_want_kind\"" "$_rep_json"; then
            ok "drift case $_case blocked with rc=10 ($_want_kind)"
        else
            bad "drift case $_case unexpected rc=$_rc (wanted 10 / $_want_kind)"
        fi
    }

    run_drift_case "offset_shift" \
        'snap["structs"]["nsproxy"]["members"]["mnt_ns"]["bits_offset_total"] += 64; snap["structs"]["nsproxy"]["members"]["mnt_ns"]["byte_offset"] += 8' \
        "FIELD_OFFSET_CHANGED"

    run_drift_case "size_change" \
        'snap["structs"]["user_namespace"]["size"] += 16' \
        "STRUCT_SIZE_CHANGED"

    run_drift_case "struct_missing" \
        'del snap["structs"]["mount"]' \
        "STRUCT_MISSING"

    run_drift_case "func_sig_change" \
        'fn = next(iter(snap["functions"])); snap["functions"][fn]["ret_type"] = "unsigned long long"' \
        "FUNC_SIG_CHANGED"
else
    skip "T53_G284_BTF not set/readable; skipping synthetic drift tests against g284 baseline"
fi

# 5. Multi-BTF manifest, packer & dispatcher tests
printf '\n[5] Multi-BTF manifest, ZIP packer & dispatcher routing/fail-closed tests\n'
PKG_DIR="$WORK/multi-pkg"
mkdir -p "$WORK/kos_a" "$WORK/kos_b" "$WORK/btfs"
printf 'FAKE_KO_A1_USERNS' >"$WORK/kos_a/droidspaces_ns.ko"
printf 'FAKE_KO_A2_ADDRTYPE' >"$WORK/kos_a/ds_xt_addrtype.ko"
printf 'FAKE_KO_B1_USERNS_OTA2' >"$WORK/kos_b/droidspaces_ns.ko"
printf 'FAKE_KO_B2_MACVLAN_OTA2' >"$WORK/kos_b/ds_macvlan.ko"
printf 'SYNTHETIC_OTA_G999_BTF_IMAGE' >"$WORK/btfs/g999.btf"
printf 'UNKNOWN_OTA_G000_BTF_IMAGE' >"$WORK/btfs/unknown.btf"

if [ "$HAS_G284" -eq 1 ]; then
    BTF_A="$G284_BTF"
    BTF_A_PREFIX="12d583a3afc8"
else
    printf 'SYNTHETIC_STOCK_G284_BTF_IMAGE' >"$WORK/btfs/g284-synth.btf"
    BTF_A="$WORK/btfs/g284-synth.btf"
    BTF_A_PREFIX=$(sha256sum "$BTF_A" | awk '{print substr($1,1,12)}')
fi

if python3 "$MANIFEST_PY" add-profile \
    --pkg-dir "$PKG_DIR" \
    --btf "$BTF_A" \
    --uname-r "$G284_UNAME" \
    --label "g284-stock" \
    --ko "$WORK/kos_a/droidspaces_ns.ko" \
    --ko "$WORK/kos_a/ds_xt_addrtype.ko" >/dev/null \
 && python3 "$MANIFEST_PY" add-profile \
    --pkg-dir "$PKG_DIR" \
    --btf "$WORK/btfs/g999.btf" \
    --uname-r "$G999_UNAME" \
    --label "g999-ota2" \
    --ko "$WORK/kos_b/droidspaces_ns.ko" \
    --ko "$WORK/kos_b/ds_macvlan.ko" >/dev/null; then
    ok "multi-btf-manifest.py created 2-profile package (g284 + g999)"
else
    bad "multi-btf-manifest.py add-profile failed"
fi

if python3 "$MANIFEST_PY" verify --pkg-dir "$PKG_DIR" >/dev/null; then
    ok "multi-btf-manifest.py verify PASS"
else
    bad "multi-btf-manifest.py verify failed"
fi

OUT_ZIP="$WORK/t53-multi-btf-test.zip"
if python3 "$MANIFEST_PY" pack --pkg-dir "$PKG_DIR" --out "$OUT_ZIP" >/dev/null && [ -f "$OUT_ZIP" ]; then
    ok "multi-btf-manifest.py pack produced verified deterministic ZIP"
else
    bad "multi-btf-manifest.py pack failed"
fi

# Mock insmod logger for load-mode verification
MOCK_LOG="$WORK/insmod.log"
MOCK_INSMOD="$WORK/mock-insmod.sh"
cat >"$MOCK_INSMOD" <<EOF
#!/bin/sh
printf '%s\n' "\$1" >>"$MOCK_LOG"
EOF
chmod 0755 "$MOCK_INSMOD"

# 5a. Positive: profile A routes strictly to profile A in load_order
: >"$MOCK_LOG"
OUT_A=$(DS_INSMOD="$MOCK_INSMOD" sh "$DISPATCH_SH" \
    --pkg-dir "$PKG_DIR" --btf "$BTF_A" --uname "$G284_UNAME" --mode load --json)
RC_A=$?
if [ "$RC_A" -eq 0 ] && printf '%s' "$OUT_A" | grep -q "\"profile_id\":\"$BTF_A_PREFIX\"" \
    && [ "$(wc -l <"$MOCK_LOG" | awk '{print $1}')" -eq 2 ] \
    && head -n 1 "$MOCK_LOG" | grep -q "$BTF_A_PREFIX/kernel/droidspaces_ns.ko" \
    && tail -n 1 "$MOCK_LOG" | grep -q "$BTF_A_PREFIX/kernel/ds_xt_addrtype.ko"; then
    ok "dispatcher routed g284 BTF to profile $BTF_A_PREFIX in exact load_order"
else
    bad "dispatcher g284 routing failed (rc=$RC_A out=$OUT_A)"
fi

# 5b. Positive: synthetic g999 routes strictly to profile B
G999_PREFIX=$(sha256sum "$WORK/btfs/g999.btf" | awk '{print substr($1,1,12)}')
: >"$MOCK_LOG"
OUT_B=$(DS_INSMOD="$MOCK_INSMOD" sh "$DISPATCH_SH" \
    --pkg-dir "$PKG_DIR" --btf "$WORK/btfs/g999.btf" --uname "$G999_UNAME" --mode load --json)
RC_B=$?
if [ "$RC_B" -eq 0 ] && printf '%s' "$OUT_B" | grep -q "\"profile_id\":\"$G999_PREFIX\"" \
    && head -n 1 "$MOCK_LOG" | grep -q "$G999_PREFIX/kernel/droidspaces_ns.ko" \
    && tail -n 1 "$MOCK_LOG" | grep -q "$G999_PREFIX/kernel/ds_macvlan.ko"; then
    ok "dispatcher routed g999 BTF to profile $G999_PREFIX in exact load_order"
else
    bad "dispatcher g999 routing failed (rc=$RC_B out=$OUT_B)"
fi

# 5c. Negative: unknown BTF refused fail-closed (exit 11, 0 loads)
: >"$MOCK_LOG"
sh "$DISPATCH_SH" --pkg-dir "$PKG_DIR" --btf "$WORK/btfs/unknown.btf" --uname "$G284_UNAME" --mode load --json >/dev/null 2>&1
RC_UNK=$?
if [ "$RC_UNK" -eq 11 ] && [ ! -s "$MOCK_LOG" ]; then
    ok "dispatcher refused unknown BTF fail-closed (rc=11, 0 loaded)"
else
    bad "dispatcher unknown BTF unexpected rc=$RC_UNK"
fi

# 5d. Negative: missing BTF file refused fail-closed (exit 11, 0 loads)
: >"$MOCK_LOG"
sh "$DISPATCH_SH" --pkg-dir "$PKG_DIR" --btf "$WORK/btfs/does-not-exist.btf" --uname "$G284_UNAME" --mode load --json >/dev/null 2>&1
RC_MIS=$?
if [ "$RC_MIS" -eq 11 ] && [ ! -s "$MOCK_LOG" ]; then
    ok "dispatcher refused missing BTF fail-closed (rc=11, 0 loaded)"
else
    bad "dispatcher missing BTF unexpected rc=$RC_MIS"
fi

# 5e. Negative: uname_r mismatch refused fail-closed (exit 10, 0 loads)
: >"$MOCK_LOG"
sh "$DISPATCH_SH" --pkg-dir "$PKG_DIR" --btf "$BTF_A" --uname "$G999_UNAME" --mode load --json >/dev/null 2>&1
RC_UNM=$?
if [ "$RC_UNM" -eq 10 ] && [ ! -s "$MOCK_LOG" ]; then
    ok "dispatcher refused uname_r mismatch fail-closed (rc=10, 0 loaded)"
else
    bad "dispatcher uname_r mismatch unexpected rc=$RC_UNM"
fi

# 5f. Negative: tampered .ko SHA-256 refused fail-closed (exit 17, 0 loads)
printf 'TAMPERED!' >>"$PKG_DIR/profiles/$BTF_A_PREFIX/kernel/ds_xt_addrtype.ko"
: >"$MOCK_LOG"
sh "$DISPATCH_SH" --pkg-dir "$PKG_DIR" --btf "$BTF_A" --uname "$G284_UNAME" --mode load --json >/dev/null 2>&1
RC_TMP=$?
if [ "$RC_TMP" -eq 17 ] && [ ! -s "$MOCK_LOG" ]; then
    ok "dispatcher refused tampered .ko SHA-256 fail-closed (rc=17, 0 loaded)"
else
    bad "dispatcher tampered .ko unexpected rc=$RC_TMP"
fi

if ! python3 "$MANIFEST_PY" verify --pkg-dir "$PKG_DIR" >/dev/null 2>&1; then
    ok "multi-btf-manifest.py verify rejected tampered .ko"
else
    bad "multi-btf-manifest.py verify accepted tampered .ko"
fi

printf '\n=== Summary: PASS=%d FAIL=%d SKIP=%d ===\n' "$PASS" "$FAIL" "$SKIP"
[ "$FAIL" -eq 0 ]
