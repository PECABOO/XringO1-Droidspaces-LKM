#!/usr/bin/env bash
# Unit and smoke tests for scripts/verify-ko-gki618.sh.
#
# Generates tiny arm64 relocatable ELF fixtures in a temporary directory
# (never commits or leaves binaries in the repository), then exercises:
#   - full PASS through audit-kcfi + gki-kcfi-ko-gate + EXTENDED_MODVERSIONS
#   - GOT relocation 311/312 rejection
#   - .gnu.linkonce.this_module size rejection
#   - EXTENDED_MODVERSIONS structure / CRC mismatch rejection
#   - weak undefined symbol rejection
#   - classic-only rejection and --allow-classic fallback
#   - optional --abi-gate pass
#   - optional smoke run over ../ko-test-build when present (stage-only)
#
# SPDX-License-Identifier: GPL-2.0-only
set -u

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
REPO=$(cd -- "$HERE/../.." && pwd -P)
WRAPPER="$REPO/scripts/verify-ko-gki618.sh"
EXT_GATE="$REPO/scripts/gki-extmodversions-gate.py"

PASS=0
FAIL=0
SKIP=0
ok() { PASS=$((PASS + 1)); }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL: %s\n' "$*" >&2; }
skip() { SKIP=$((SKIP + 1)); printf 'SKIP: %s\n' "$*" >&2; }

for tool in aarch64-linux-gnu-as aarch64-linux-gnu-readelf aarch64-linux-gnu-objdump python3; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "SKIP: required tool unavailable: $tool" >&2
        exit 0
    fi
done

WORK=$(mktemp -d "${TMPDIR:-/tmp}/verify-ko-gki618-test.XXXXXX") || exit 1
trap 'rm -rf -- "$WORK"' EXIT

cat >"$WORK/symvers" <<'EOF'
0x12345678	memset	vmlinux	EXPORT_SYMBOL	
0x9abcdef0	_printk	vmlinux	EXPORT_SYMBOL	
EOF

assemble() {
    local name=$1
    aarch64-linux-gnu-as -o "$WORK/$name.ko" "$WORK/$name.s" || return 1
}

# Shared prefix: non-function padding keeps fixture_fn away from section start.
emit_good() {
    local name=$1 size=$2 crc1=$3 crc2=$4
    cat >"$WORK/$name.s" <<EOF
.section .text,"ax",@progbits
.space 4
.globl fixture_fn
.type fixture_fn,%function
fixture_fn:
    ret
.size fixture_fn, .-fixture_fn

.section .rodata,"a",@progbits
.quad fixture_fn

.section .gnu.linkonce.this_module,"aw",@progbits
.space $size

.section .modinfo,"a",@progbits
.asciz "license=GPL"
.asciz "name=$name"
.asciz "vermagic=6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k SMP preempt mod_unload modversions aarch64"

.section __version_ext_crcs,"a",@progbits
.long $crc1
.long $crc2

.section __version_ext_names,"a",@progbits
.asciz "memset"
.asciz "_printk"
.byte 0

.section __versions,"a",@progbits
.zero 128
EOF
    assemble "$name"
}

# 1. Valid fixture: all gates PASS, JSON reports written.
emit_good good 0x680 0x12345678 0x9abcdef0 || bad "assemble good fixture"
OUT=$(bash "$WRAPPER" --symvers "$WORK/symvers" --json-dir "$WORK/reports" "$WORK/good.ko" 2>&1)
RC=$?
if [ "$RC" -eq 0 ] && printf '%s' "$OUT" | grep -q '\[audit-kcfi\] PASS' \
    && printf '%s' "$OUT" | grep -q '\[gki-kcfi-ko-gate\] PASS' \
    && printf '%s' "$OUT" | grep -q '\[extended-modversions\] PASS' \
    && printf '%s' "$OUT" | grep -q 'summary: modules=1 passed=1 failed=0'; then
    ok
else
    bad "good fixture failed: rc=$RC output=$OUT"
fi
for jf in \
    "$WORK/reports/audit-kcfi.1.good.ko.json" \
    "$WORK/reports/kcfi-ko-gate.1.good.ko.json" \
    "$WORK/reports/extmodversions.1.good.ko.json"; do
    if [ -s "$jf" ]; then ok; else bad "missing JSON report $jf"; fi
done

# 2. GOT relocations 311/312 must fail.
cat >"$WORK/got.s" <<'EOF'
.section .text,"ax",@progbits
.space 4
.globl fixture_fn
.type fixture_fn,%function
fixture_fn:
    adrp x0, :got:ext_sym
    ldr x0, [x0, :got_lo12:ext_sym]
    ret
.size fixture_fn, .-fixture_fn
.section .gnu.linkonce.this_module,"aw",@progbits
.space 0x680
.section .modinfo,"a",@progbits
.asciz "vermagic=6.18.21 SMP preempt mod_unload modversions aarch64"
.section __version_ext_crcs,"a",@progbits
.long 0x12345678
.section __version_ext_names,"a",@progbits
.asciz "memset"
EOF
assemble got || bad "assemble GOT fixture"
OUT=$(bash "$WRAPPER" "$WORK/got.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q 'got_relocs=2' \
    && printf '%s' "$OUT" | grep -q 'forbidden ARM64 GOT relocations=2'; then
    ok
else
    bad "GOT fixture must fail: rc=$RC output=$OUT"
fi

# 3. Wrong .gnu.linkonce.this_module size must fail.
emit_good badsize 0x600 0x12345678 0x9abcdef0 || bad "assemble bad-size fixture"
OUT=$(bash "$WRAPPER" "$WORK/badsize.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q 'this_module=0x600' \
    && printf '%s' "$OUT" | grep -q 'size=0x600 != 0x680'; then
    ok
else
    bad "bad size fixture must fail: rc=$RC output=$OUT"
fi

# 4. Mismatched __version_ext_names count must fail.
emit_good badext 0x680 0x12345678 0x9abcdef0 || bad "assemble bad-ext fixture"
sed -i '/\.asciz "_printk"/d' "$WORK/badext.s"
assemble badext || bad "reassemble bad-ext fixture"
OUT=$(bash "$WRAPPER" "$WORK/badext.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q '\[extended-modversions\] FAIL' \
    && printf '%s' "$OUT" | grep -q 'entries 2 != __version_ext_names entries 1'; then
    ok
else
    bad "bad extmodversions fixture must fail: rc=$RC output=$OUT"
fi

# 5. CRC mismatch against Module.symvers must fail.
emit_good badcrc 0x680 0x12345678 0x0badc0de || bad "assemble bad-CRC fixture"
OUT=$(bash "$WRAPPER" --symvers "$WORK/symvers" "$WORK/badcrc.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q 'EXTENDED_MODVERSIONS CRC mismatches=1'; then
    ok
else
    bad "CRC mismatch fixture must fail: rc=$RC output=$OUT"
fi

# 6. Missing symbol in Module.symvers must fail.
emit_good missym 0x680 0x12345678 0x9abcdef0 || bad "assemble missing-symbol fixture"
grep -v '_printk' "$WORK/symvers" >"$WORK/symvers.missing"
OUT=$(bash "$WRAPPER" --symvers "$WORK/symvers.missing" "$WORK/missym.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q 'versioned symbols missing from Module.symvers=1'; then
    ok
else
    bad "missing symbol fixture must fail: rc=$RC output=$OUT"
fi

# 7. Weak undefined symbol must fail.
cat >"$WORK/weak.s" <<'EOF'
.section .text,"ax",@progbits
.space 4
.globl fixture_fn
.type fixture_fn,%function
fixture_fn:
    stp x29, x30, [sp, #-16]!
    bl weak_sym
    ldp x29, x30, [sp], #16
    ret
.size fixture_fn, .-fixture_fn
.weak weak_sym
.section .gnu.linkonce.this_module,"aw",@progbits
.space 0x680
.section .modinfo,"a",@progbits
.asciz "vermagic=6.18.21 SMP preempt mod_unload modversions aarch64"
.section __version_ext_crcs,"a",@progbits
.long 0x12345678
.section __version_ext_names,"a",@progbits
.asciz "memset"
EOF
assemble weak || bad "assemble weak fixture"
OUT=$(bash "$WRAPPER" "$WORK/weak.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q 'weak_undef=1'; then
    ok
else
    bad "weak undefined fixture must fail: rc=$RC output=$OUT"
fi

# 8. Classic-only module fails by default, passes with --allow-classic.
cat >"$WORK/classic.s" <<'EOF'
.section .text,"ax",@progbits
.space 4
.globl fixture_fn
.type fixture_fn,%function
fixture_fn:
    ret
.size fixture_fn, .-fixture_fn

.section .rodata,"a",@progbits
.quad fixture_fn
.section .gnu.linkonce.this_module,"aw",@progbits
.space 0x680
.section .modinfo,"a",@progbits
.asciz "vermagic=6.18.21 SMP preempt mod_unload modversions aarch64"
.section __versions,"a",@progbits
.zero 64
EOF
assemble classic || bad "assemble classic fixture"
OUT=$(bash "$WRAPPER" "$WORK/classic.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q 'missing Linux 6.18 EXTENDED_MODVERSIONS'; then
    ok
else
    bad "classic-only fixture must fail without --allow-classic: rc=$RC output=$OUT"
fi
if python3 -B "$EXT_GATE" "$WORK/classic.ko" --allow-classic --require-kernel-prefix 6.18. >/dev/null 2>&1; then
    ok
else
    bad "classic-only fixture should pass --allow-classic"
fi

# 9. Optional --abi-gate path.
OUT=$(bash "$WRAPPER" --symvers "$WORK/symvers" --abi-gate "$WORK/good.ko" 2>&1)
RC=$?
if [ "$RC" -eq 0 ] && printf '%s' "$OUT" | grep -q '\[gki-abi-gate\] PASS'; then
    ok
else
    bad "optional abi-gate on good fixture failed: rc=$RC output=$OUT"
fi

# 9b. Unversioned strong import must fail gki-extmodversions-gate.
cat >"$WORK/unver_imp.s" <<'EOF'
.section .text,"ax",@progbits
.space 4
.globl fixture_fn
.type fixture_fn,%function
fixture_fn:
    stp x29, x30, [sp, #-16]!
    bl _printk
    ldp x29, x30, [sp], #16
    ret
.size fixture_fn, .-fixture_fn
.section .gnu.linkonce.this_module,"aw",@progbits
.space 0x680
.section .modinfo,"a",@progbits
.asciz "vermagic=6.18.21 SMP preempt mod_unload modversions aarch64"
.section __version_ext_crcs,"a",@progbits
.long 0x12345678
.section __version_ext_names,"a",@progbits
.asciz "memset"
EOF
assemble unver_imp || bad "assemble unversioned-import fixture"
OUT=$(bash "$WRAPPER" --symvers "$WORK/symvers" "$WORK/unver_imp.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q 'unversioned strong imported symbols=1'; then
    ok
else
    bad "unversioned strong import fixture must fail: rc=$RC output=$OUT"
fi

# 9c. __kcfi_typeid_* placed in a code section (non-SHN_ABS) must fail both audit-kcfi and kcfi-ko-gate.
cat >"$WORK/bad_typeid.s" <<'EOF'
.section .text,"ax",@progbits
.space 4
.globl __kcfi_typeid_fake_fn
__kcfi_typeid_fake_fn:
    nop
.globl fixture_fn
.type fixture_fn,%function
fixture_fn:
    ret
.size fixture_fn, .-fixture_fn
.section .gnu.linkonce.this_module,"aw",@progbits
.space 0x680
.section .modinfo,"a",@progbits
.asciz "vermagic=6.18.21 SMP preempt mod_unload modversions aarch64"
.section __version_ext_crcs,"a",@progbits
.long 0x12345678
.section __version_ext_names,"a",@progbits
.asciz "memset"
EOF
assemble bad_typeid || bad "assemble bad-typeid fixture"
OUT=$(bash "$WRAPPER" "$WORK/bad_typeid.ko" 2>&1)
RC=$?
if [ "$RC" -ne 0 ] && printf '%s' "$OUT" | grep -q '\[audit-kcfi\] FAIL' \
    && printf '%s' "$OUT" | grep -q 'non-SHN_ABS __kcfi_typeid_\* symbols=1'; then
    ok
else
    bad "non-SHN_ABS __kcfi_typeid_* fixture must fail: rc=$RC output=$OUT"
fi

# 10. Optional smoke test against staged real .ko copies (outside the repo).
SMOKE_DIR="$REPO/../ko-test-build"
if [ -f "$SMOKE_DIR/userns/droidspaces_ns.ko" ] && [ -f "$SMOKE_DIR/stable/droid_lkm.ko" ] \
    && [ -f "$SMOKE_DIR/stable/ds_devtmpfs.ko" ] && [ -f "$SMOKE_DIR/stable/ds_ip6table_nat.ko" ] \
    && [ -f "$SMOKE_DIR/stable/ds_macvlan.ko" ] && [ -f "$SMOKE_DIR/stable/ds_xt_addrtype.ko" ]; then
    SYM_ARG=()
    if [ -f "$SMOKE_DIR/full-g1d099.Module.symvers" ]; then
        SYM_ARG=(--symvers "$SMOKE_DIR/full-g1d099.Module.symvers")
    fi
    OUT=$(bash "$WRAPPER" "${SYM_ARG[@]}" \
        "$SMOKE_DIR/userns/droidspaces_ns.ko" \
        "$SMOKE_DIR/stable/droid_lkm.ko" \
        "$SMOKE_DIR/stable/ds_devtmpfs.ko" \
        "$SMOKE_DIR/stable/ds_ip6table_nat.ko" \
        "$SMOKE_DIR/stable/ds_macvlan.ko" \
        "$SMOKE_DIR/stable/ds_xt_addrtype.ko" 2>&1)
    RC=$?
    if [ "$RC" -eq 0 ] && printf '%s' "$OUT" | grep -q 'summary: modules=6 passed=6 failed=0'; then
        ok
    else
        bad "real 6-module smoke test failed: rc=$RC output=$OUT"
    fi
else
    skip "stage ko-test-build copies absent; real 6-module smoke run skipped"
fi

printf '\n%d passed, %d skipped, %d failed\n' "$PASS" "$SKIP" "$FAIL"
[ "$FAIL" -eq 0 ] || exit 1
exit 0
