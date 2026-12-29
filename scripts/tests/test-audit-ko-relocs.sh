#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Unit and smoke tests for scripts/audit-ko-relocs.sh.
#
# Exercises:
#   - positive arm64 relocatable fixture (CALL26/JUMP26 to FUNC symbol)
#   - negative fixture: R_AARCH64_CALL26 to OBJECT symbol must fail
#   - negative fixture: R_AARCH64_JUMP26 to OBJECT symbol must fail
#   - negative fixture: R_AARCH64_CALL26 to COMMON symbol must fail
#   - cross-TU same-name local OBJECT vs global FUNC false-positive guard
#   - READELF override (llvm-readelf-21, readelf, invalid path)
#   - missing file / zero-arg usage error
#   - positive smoke check on all 6 active v1.2.9 .ko modules when present
set -euo pipefail

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
REPO=$(cd -- "$HERE/../.." && pwd -P)
AUDIT="$REPO/scripts/audit-ko-relocs.sh"

PASS=0
FAIL=0
SKIP=0
ok() { PASS=$((PASS + 1)); }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL: %s\n' "$*" >&2; }
skip() { SKIP=$((SKIP + 1)); printf 'SKIP: %s\n' "$*" >&2; }

for tool in aarch64-linux-gnu-as aarch64-linux-gnu-ld; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "SKIP: required tool unavailable: $tool" >&2
		exit 0
	fi
done

WORK=$(mktemp -d "${TMPDIR:-/tmp}/test-audit-ko-relocs.XXXXXX")
trap 'rm -rf -- "$WORK"' EXIT

# 1. Positive fixture: CALL26 and JUMP26 targeting FUNC symbols.
cat >"$WORK/good.s" <<'EOF'
.section .text,"ax",@progbits
.globl callee_fn
.type callee_fn,%function
callee_fn:
	ret
.size callee_fn, .-callee_fn

.globl caller_fn
.type caller_fn,%function
caller_fn:
	bl callee_fn
	b callee_fn
.size caller_fn, .-caller_fn
EOF
aarch64-linux-gnu-as -o "$WORK/good.o" "$WORK/good.s"
if OUT=$(sh "$AUDIT" "$WORK/good.o" 2>&1) && [[ "$OUT" == *"1 module(s) clean"* ]]; then
	ok
else
	bad "good fixture failed: $OUT"
fi

# 2. Negative fixture: CALL26 targeting OBJECT symbol.
cat >"$WORK/bad_call_obj.s" <<'EOF'
.section .data,"aw",@progbits
.globl data_sym
.type data_sym,%object
data_sym:
	.quad 0
.size data_sym, .-data_sym

.section .text,"ax",@progbits
.globl caller_fn
.type caller_fn,%function
caller_fn:
	bl data_sym
	ret
.size caller_fn, .-caller_fn
EOF
aarch64-linux-gnu-as -o "$WORK/bad_call_obj.o" "$WORK/bad_call_obj.s"
if OUT=$(sh "$AUDIT" "$WORK/bad_call_obj.o" 2>&1); then
	bad "CALL26 to OBJECT should fail, got PASS: $OUT"
elif [[ "$OUT" == *"branch to data_sym"* && "$OUT" == *"OBJECT"* && "$OUT" == *"R_AARCH64_CALL26"* ]]; then
	ok
else
	bad "CALL26 to OBJECT failed with unexpected message: $OUT"
fi

# 3. Negative fixture: JUMP26 targeting OBJECT symbol.
cat >"$WORK/bad_jump_obj.s" <<'EOF'
.section .data,"aw",@progbits
.globl fn_ptr_obj
.type fn_ptr_obj,%object
fn_ptr_obj:
	.quad 0
.size fn_ptr_obj, .-fn_ptr_obj

.section .text,"ax",@progbits
.globl tail_fn
.type tail_fn,%function
tail_fn:
	b fn_ptr_obj
.size tail_fn, .-tail_fn
EOF
aarch64-linux-gnu-as -o "$WORK/bad_jump_obj.o" "$WORK/bad_jump_obj.s"
if OUT=$(sh "$AUDIT" "$WORK/bad_jump_obj.o" 2>&1); then
	bad "JUMP26 to OBJECT should fail, got PASS: $OUT"
elif [[ "$OUT" == *"branch to fn_ptr_obj"* && "$OUT" == *"OBJECT"* && "$OUT" == *"R_AARCH64_JUMP26"* ]]; then
	ok
else
	bad "JUMP26 to OBJECT failed with unexpected message: $OUT"
fi

# 4. Negative fixture: CALL26 targeting COMMON symbol.
cat >"$WORK/bad_common.s" <<'EOF'
.comm common_sym, 8, 8

.section .text,"ax",@progbits
.globl caller_fn
.type caller_fn,%function
caller_fn:
	bl common_sym
	ret
.size caller_fn, .-caller_fn
EOF
aarch64-linux-gnu-as -o "$WORK/bad_common.o" "$WORK/bad_common.s"
if OUT=$(sh "$AUDIT" "$WORK/bad_common.o" 2>&1); then
	bad "CALL26 to COMMON should fail, got PASS: $OUT"
elif [[ "$OUT" == *"branch to common_sym"* && ( "$OUT" == *"COMMON"* || "$OUT" == *"OBJECT"* ) ]]; then
	ok
else
	bad "CALL26 to COMMON failed with unexpected message: $OUT"
fi

# 5. Cross-TU same-name local OBJECT vs global FUNC: exact .symtab index match must PASS.
cat >"$WORK/tu1.s" <<'EOF'
.section .data,"aw",@progbits
.type shared_name,%object
shared_name:
	.quad 0x1234
.size shared_name, .-shared_name
EOF
cat >"$WORK/tu2.s" <<'EOF'
.section .text,"ax",@progbits
.globl shared_name
.type shared_name,%function
shared_name:
	ret
.size shared_name, .-shared_name

.globl entry_fn
.type entry_fn,%function
entry_fn:
	bl shared_name
	ret
.size entry_fn, .-entry_fn
EOF
aarch64-linux-gnu-as -o "$WORK/tu1.o" "$WORK/tu1.s"
aarch64-linux-gnu-as -o "$WORK/tu2.o" "$WORK/tu2.s"
aarch64-linux-gnu-ld -r -o "$WORK/cross_tu.ko" "$WORK/tu1.o" "$WORK/tu2.o"
if OUT=$(sh "$AUDIT" "$WORK/cross_tu.ko" 2>&1) && [[ "$OUT" == *"1 module(s) clean"* ]]; then
	ok
else
	bad "cross-TU same-name local OBJECT vs global FUNC falsely failed: $OUT"
fi

# 6. READELF override checks.
for bin in llvm-readelf-21 readelf; do
	if command -v "$bin" >/dev/null 2>&1; then
		if READELF="$bin" sh "$AUDIT" "$WORK/good.o" >/dev/null 2>&1; then
			ok
		else
			bad "READELF=$bin failed on good.o"
		fi
		if READELF="$bin" sh "$AUDIT" "$WORK/bad_call_obj.o" >/dev/null 2>&1; then
			bad "READELF=$bin should have rejected bad_call_obj.o"
		else
			ok
		fi
	else
		skip "READELF candidate $bin unavailable"
	fi
done

if READELF=/nonexistent/readelf sh "$AUDIT" "$WORK/good.o" >/dev/null 2>&1; then
	bad "invalid READELF should fail"
else
	ok
fi

# 7. Usage & missing-file errors.
if sh "$AUDIT" >/dev/null 2>&1; then
	bad "zero-arg invocation should fail"
else
	ok
fi
if sh "$AUDIT" "$WORK/does_not_exist.ko" >/dev/null 2>&1; then
	bad "missing file should fail"
else
	ok
fi

# 8. Positive smoke check over active v1.2.9 6 .ko modules when available.
V129_DIR="${V129_BUILD_KO_DIR:-}"
KOS=(
	"$V129_DIR/userns/droidspaces_ns.ko"
	"$V129_DIR/stable/droid_lkm.ko"
	"$V129_DIR/stable/ds_devtmpfs.ko"
	"$V129_DIR/stable/ds_ip6table_nat.ko"
	"$V129_DIR/stable/ds_macvlan.ko"
	"$V129_DIR/stable/ds_xt_addrtype.ko"
)
all_present=1
for ko in "${KOS[@]}"; do
	[ -f "$ko" ] || all_present=0
done
if [ "$all_present" -eq 1 ]; then
	if OUT=$(sh "$AUDIT" "${KOS[@]}" 2>&1) && [[ "$OUT" == *"6 module(s) clean"* ]]; then
		ok
	else
		bad "active 6 .ko audit failed: $OUT"
	fi
else
	skip "v1.2.9 build-ko directory absent; 6-module smoke check skipped"
fi

printf '\n%d passed, %d skipped, %d failed\n' "$PASS" "$SKIP" "$FAIL"
[ "$FAIL" -eq 0 ]
