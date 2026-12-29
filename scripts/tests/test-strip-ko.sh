#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Unit and smoke tests for scripts/strip-ko.sh.
#
# Exercises:
#   - DWARF stripping (.debug_* and .rela.debug_* removed, size reduced)
#   - mandatory section preservation (.symtab, .strtab, .modinfo, .BTF,
#     .note.gnu.build-id, and runtime .rela.* sections)
#   - --debug-archive saves exact unstripped backup and is not overwritten on
#     idempotent re-run
#   - LLVM_STRIP invalid override fails cleanly
#   - smoke check on copies of active v1.2.9 6 .ko modules + verify-ko-gki618.sh
set -euo pipefail

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
REPO=$(cd -- "$HERE/../.." && pwd -P)
STRIP_KO="$REPO/scripts/strip-ko.sh"
VERIFY_KO="$REPO/scripts/verify-ko-gki618.sh"

PASS=0
FAIL=0
SKIP=0
ok() { PASS=$((PASS + 1)); }
bad() { FAIL=$((FAIL + 1)); printf 'FAIL: %s\n' "$*" >&2; }
skip() { SKIP=$((SKIP + 1)); printf 'SKIP: %s\n' "$*" >&2; }

for tool in aarch64-linux-gnu-as sha256sum; do
	if ! command -v "$tool" >/dev/null 2>&1; then
		echo "SKIP: required tool unavailable: $tool" >&2
		exit 0
	fi
done

READELF=""
for cand in llvm-readelf llvm-readelf-21 llvm-readelf-20 readelf aarch64-linux-gnu-readelf; do
	if command -v "$cand" >/dev/null 2>&1; then
		READELF=$cand
		break
	fi
done
[ -n "$READELF" ] || { echo "SKIP: no readelf available" >&2; exit 0; }

WORK=$(mktemp -d "${TMPDIR:-/tmp}/test-strip-ko.XXXXXX")
trap 'rm -rf -- "$WORK"' EXIT

# 1. Synthetic fixture containing debug sections + all mandatory preserved sections.
cat >"$WORK/fix.s" <<'EOF'
.section .text,"ax",@progbits
.globl target_fn
.type target_fn,%function
target_fn:
	ret
.size target_fn, .-target_fn

.globl entry_fn
.type entry_fn,%function
entry_fn:
	bl target_fn
	ret
.size entry_fn, .-entry_fn

.section .modinfo,"a",@progbits
.asciz "license=GPL"
.asciz "name=strip_fixture"

.section .BTF,"a",@progbits
.zero 64

.section .note.gnu.build-id,"a",@note
.zero 36

.section .debug_info,"",@progbits
.quad target_fn
.zero 4096

.section .debug_str,"MS",@progbits,1
.asciz "synthetic_debug_string"
EOF
aarch64-linux-gnu-as -o "$WORK/strip_fixture.ko" "$WORK/fix.s"
orig_sha=$(sha256sum "$WORK/strip_fixture.ko" | awk '{print $1}')
orig_size=$(wc -c < "$WORK/strip_fixture.ko")

OUT=$(bash "$STRIP_KO" --debug-archive "$WORK/archive" "$WORK/strip_fixture.ko" 2>&1)
if [[ "$OUT" == *" -> "* ]]; then
	ok
else
	bad "strip-ko did not report size transition: $OUT"
fi

new_size=$(wc -c < "$WORK/strip_fixture.ko")
if [ "$new_size" -lt "$orig_size" ]; then
	ok
else
	bad "expected size shrink: before=$orig_size after=$new_size"
fi

# Verify archive holds exact original unstripped file.
if [ -f "$WORK/archive/strip_fixture.ko" ]; then
	arch_sha=$(sha256sum "$WORK/archive/strip_fixture.ko" | awk '{print $1}')
	if [ "$arch_sha" = "$orig_sha" ]; then
		ok
	else
		bad "archive sha mismatch: orig=$orig_sha arch=$arch_sha"
	fi
else
	bad "missing archived debug copy"
fi

# Verify .debug_* and .rela.debug_* are gone, mandatory sections remain.
secs=$("$READELF" -W -S "$WORK/strip_fixture.ko")
if printf '%s\n' "$secs" | grep -qE '\.(rela\.)?debug_'; then
	bad "debug sections remained after strip"
else
	ok
fi
for sec in .symtab .strtab .modinfo .BTF .note.gnu.build-id .rela.text; do
	if printf '%s\n' "$secs" | grep -qwF -- "$sec"; then
		ok
	else
		bad "mandatory section missing after strip: $sec"
	fi
done

# Verify idempotency (second run reports already stripped and preserves archive).
OUT2=$(bash "$STRIP_KO" --debug-archive "$WORK/archive" "$WORK/strip_fixture.ko" 2>&1)
if [[ "$OUT2" == *"already stripped"* ]]; then
	ok
else
	bad "second run should report already stripped: $OUT2"
fi
arch_sha2=$(sha256sum "$WORK/archive/strip_fixture.ko" | awk '{print $1}')
if [ "$arch_sha2" = "$orig_sha" ]; then
	ok
else
	bad "idempotent re-run overwrote debug archive"
fi

# 2. Invalid LLVM_STRIP override must fail cleanly on unstripped file.
cp -p -- "$WORK/archive/strip_fixture.ko" "$WORK/bad_override.ko"
if LLVM_STRIP=/nonexistent/llvm-strip bash "$STRIP_KO" "$WORK/bad_override.ko" >/dev/null 2>&1; then
	bad "invalid LLVM_STRIP should fail"
else
	ok
fi

# 3. Smoke test on copies of all 6 active v1.2.9 .ko modules + verify-ko-gki618.sh.
V129_DIR="${V129_BUILD_KO_DIR:-}"
SRC_KOS=(
	"$V129_DIR/userns/droidspaces_ns.ko"
	"$V129_DIR/stable/droid_lkm.ko"
	"$V129_DIR/stable/ds_devtmpfs.ko"
	"$V129_DIR/stable/ds_ip6table_nat.ko"
	"$V129_DIR/stable/ds_macvlan.ko"
	"$V129_DIR/stable/ds_xt_addrtype.ko"
)
all_present=1
for ko in "${SRC_KOS[@]}"; do
	[ -f "$ko" ] || all_present=0
done
if [ "$all_present" -eq 1 ]; then
	mkdir -p "$WORK/real" "$WORK/real-archive"
	STAGED=()
	for ko in "${SRC_KOS[@]}"; do
		base=$(basename -- "$ko")
		cp -p -- "$ko" "$WORK/real/$base"
		STAGED+=("$WORK/real/$base")
	done
	if OUT=$(bash "$STRIP_KO" --debug-archive "$WORK/real-archive" "${STAGED[@]}" 2>&1); then
		ok
	else
		bad "strip-ko on 6 real .ko copies failed: $OUT"
	fi
	SYM_ARG=()
	if [ -f "$REPO/src/build-inputs/g1d099.Module.symvers" ]; then
		SYM_ARG=(--symvers "$REPO/src/build-inputs/g1d099.Module.symvers")
	fi
	if VOUT=$(bash "$VERIFY_KO" "${SYM_ARG[@]}" "${STAGED[@]}" 2>&1) && [[ "$VOUT" == *"summary: modules=6 passed=6 failed=0"* ]]; then
		ok
	else
		bad "verify-ko-gki618.sh on 6 stripped .ko copies failed: $VOUT"
	fi
else
	skip "v1.2.9 build-ko directory absent; 6-module smoke check skipped"
fi

printf '\n%d passed, %d skipped, %d failed\n' "$PASS" "$SKIP" "$FAIL"
[ "$FAIL" -eq 0 ]
