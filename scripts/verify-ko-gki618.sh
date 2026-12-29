#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Unified offline GKI 6.18 anti-brick audit for arm64 .ko modules.
#
# Runs, for every module:
#   1. antibrick/tools/audit-kcfi.py   (kCFI function alignment / typeid audit)
#   2. scripts/gki-sdk/kcfi-ko-gate.py (this_module=0x680, zero GOT 311/312,
#      zero weak undefined symbols, optional vmlinux KCFI typeid cross-check)
#   3. scripts/gki-extmodversions-gate.py (Linux 6.18 EXTENDED_MODVERSIONS
#      __version_ext_crcs / __version_ext_names structure + optional
#      Module.symvers CRC verification)
#   4. scripts/audit-ko-relocs.sh      (R_AARCH64_CALL26/JUMP26 must not target
#      OBJECT/COMMON data symbols, matched by exact .symtab index)
#   5. optional --abi-gate: scripts/gki-sdk/abi-gate.py against --symvers
#
# Usage:
#   scripts/verify-ko-gki618.sh [options] module.ko [module.ko ...]
#
# Options:
#   --symvers FILE                 Verify versioned CRCs against Module.symvers
#   --expect-this-module-size SIZE Expected .gnu.linkonce.this_module size (0x680)
#   --vmlinux FILE                 Cross-check __kcfi_typeid_* against a vmlinux
#   --kernel-prefix PREFIX         Required vermagic prefix (default: 6.18.)
#   --json-dir DIR                 Write per-module JSON reports into DIR
#   --abi-gate                     Also run the vendored gki-abi-gate (needs --symvers)
#   -h, --help                     Show this help
set -u

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
REPO=$(cd -- "$HERE/.." && pwd -P)
AUDIT="$REPO/antibrick/tools/audit-kcfi.py"
KCFI_GATE="$HERE/gki-sdk/kcfi-ko-gate.py"
EXT_GATE="$HERE/gki-extmodversions-gate.py"
RELOC_AUDIT="$HERE/audit-ko-relocs.sh"
ABI_GATE="$HERE/gki-sdk/abi-gate.py"

usage() {
    sed -n '3,28p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

SYMVERS=
EXPECT_SIZE=0x680
VMLINUX=
JSON_DIR=
RUN_ABI_GATE=0
KERNEL_PREFIX=6.18.
MODULES=()

while [ "$#" -gt 0 ]; do
    case "$1" in
        --symvers)
            [ "$#" -ge 2 ] || { echo 'error: --symvers requires a file' >&2; exit 2; }
            SYMVERS=$2
            shift 2
            ;;
        --symvers=*)
            SYMVERS=${1#*=}
            shift
            ;;
        --expect-this-module-size)
            [ "$#" -ge 2 ] || { echo 'error: --expect-this-module-size requires a value' >&2; exit 2; }
            EXPECT_SIZE=$2
            shift 2
            ;;
        --expect-this-module-size=*)
            EXPECT_SIZE=${1#*=}
            shift
            ;;
        --vmlinux)
            [ "$#" -ge 2 ] || { echo 'error: --vmlinux requires a file' >&2; exit 2; }
            VMLINUX=$2
            shift 2
            ;;
        --vmlinux=*)
            VMLINUX=${1#*=}
            shift
            ;;
        --kernel-prefix)
            [ "$#" -ge 2 ] || { echo 'error: --kernel-prefix requires a value' >&2; exit 2; }
            KERNEL_PREFIX=$2
            shift 2
            ;;
        --kernel-prefix=*)
            KERNEL_PREFIX=${1#*=}
            shift
            ;;
        --json-dir)
            [ "$#" -ge 2 ] || { echo 'error: --json-dir requires a directory' >&2; exit 2; }
            JSON_DIR=$2
            shift 2
            ;;
        --json-dir=*)
            JSON_DIR=${1#*=}
            shift
            ;;
        --abi-gate)
            RUN_ABI_GATE=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --)
            shift
            while [ "$#" -gt 0 ]; do
                MODULES+=("$1")
                shift
            done
            ;;
        -*)
            echo "error: unknown option: $1" >&2
            exit 2
            ;;
        *)
            MODULES+=("$1")
            shift
            ;;
    esac
done

if [ "${#MODULES[@]}" -eq 0 ]; then
    usage >&2
    exit 2
fi

for tool in python3 aarch64-linux-gnu-readelf aarch64-linux-gnu-objdump; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "error: required tool not found in PATH: $tool" >&2
        exit 2
    }
done

for script in "$AUDIT" "$KCFI_GATE" "$EXT_GATE" "$RELOC_AUDIT" "$ABI_GATE"; do
    [ -f "$script" ] || { echo "error: missing gate script: $script" >&2; exit 2; }
done

for ko in "${MODULES[@]}"; do
    [ -f "$ko" ] || { echo "error: missing .ko module: $ko" >&2; exit 2; }
done

if [ -n "$SYMVERS" ] && [ ! -f "$SYMVERS" ]; then
    echo "error: missing Module.symvers: $SYMVERS" >&2
    exit 2
fi
if [ -n "$VMLINUX" ] && [ ! -f "$VMLINUX" ]; then
    echo "error: missing vmlinux: $VMLINUX" >&2
    exit 2
fi
if [ "$RUN_ABI_GATE" -eq 1 ] && [ -z "$SYMVERS" ]; then
    echo 'error: --abi-gate requires --symvers FILE' >&2
    exit 2
fi

if [ -n "$JSON_DIR" ]; then
    mkdir -p -- "$JSON_DIR" || exit 2
fi

TMP=$(mktemp -d "${TMPDIR:-/tmp}/verify-ko-gki618.XXXXXX") || exit 2
trap 'rm -rf -- "$TMP"' EXIT

total=0
passed=0
failed=0
index=0

for ko in "${MODULES[@]}"; do
    index=$((index + 1))
    total=$((total + 1))
    base=$(basename -- "$ko")
    mod_fail=0
    printf '=== [%d/%d] %s ===\n' "$index" "${#MODULES[@]}" "$ko"

    # 1. Existing repository kCFI structural audit.
    audit_json=$(python3 -B "$AUDIT" "$ko" --json 2>"$TMP/audit.err")
    audit_rc=$?
    if [ "$audit_rc" -ne 0 ]; then
        echo "[audit-kcfi] FAIL (exit $audit_rc)"
        sed 's/^/    /' "$TMP/audit.err" >&2
        mod_fail=1
    else
        printf '%s\n' "$audit_json" >"$TMP/audit.json"
        audit_summary=$(python3 -B - "$TMP/audit.json" <<'PY'
import json
import sys

with open(sys.argv[1], encoding="utf-8") as fh:
    r = json.load(fh)
typeids_in_code = r.get("kcfi_typeid_in_code_sections", 0)
bad = r["misaligned_functions"] + r["functions_at_section_start"] + typeids_in_code
print(
    "funcs=%d misaligned=%d section_start=%d typeids=%d typeids_in_code=%d indirect=%d unguarded=%d"
    % (
        r["function_symbols"],
        r["misaligned_functions"],
        r["functions_at_section_start"],
        r["kcfi_typeid_symbols"],
        typeids_in_code,
        r["indirect_calls"],
        r["indirect_calls_without_kcfi_check"],
    )
)
sys.exit(1 if bad else 0)
PY
)
        audit_check_rc=$?
        if [ "$audit_check_rc" -eq 0 ]; then
            echo "[audit-kcfi] PASS $audit_summary"
        else
            echo "[audit-kcfi] FAIL $audit_summary"
            mod_fail=1
        fi
        if [ -n "$JSON_DIR" ]; then
            cp -- "$TMP/audit.json" "$JSON_DIR/audit-kcfi.$index.$base.json"
        fi
    fi

    # 2. Vendored UniOHOS/gki-sdk structural KCFI/GOT/.this_module gate.
    kcfi_args=(--ko "$ko" --expect-this-module-size "$EXPECT_SIZE")
    [ -n "$VMLINUX" ] && kcfi_args+=(--vmlinux "$VMLINUX")
    [ -n "$JSON_DIR" ] && kcfi_args+=(--json "$JSON_DIR/kcfi-ko-gate.$index.$base.json")
    kcfi_out=$(python3 -B "$KCFI_GATE" "${kcfi_args[@]}" 2>&1)
    kcfi_rc=$?
    if [ "$kcfi_rc" -eq 0 ]; then
        echo "[gki-kcfi-ko-gate] PASS $(printf '%s\n' "$kcfi_out" | sed -n '1p' | sed 's/^PASS  //')"
    else
        echo "[gki-kcfi-ko-gate] FAIL"
        printf '%s\n' "$kcfi_out" | sed 's/^/    /' >&2
        mod_fail=1
    fi

    # 3. Linux 6.18 EXTENDED_MODVERSIONS gate (uses vendored _elfmod.py).
    ext_args=("$ko" --require-kernel-prefix "$KERNEL_PREFIX")
    [ -n "$SYMVERS" ] && ext_args+=(--symvers "$SYMVERS")
    [ -n "$JSON_DIR" ] && ext_args+=(--json "$JSON_DIR/extmodversions.$index.$base.json")
    ext_out=$(python3 -B "$EXT_GATE" "${ext_args[@]}" 2>&1)
    ext_rc=$?
    if [ "$ext_rc" -eq 0 ]; then
        echo "[extended-modversions] PASS $(printf '%s\n' "$ext_out" | sed -n '1p' | sed 's/^PASS  //')"
    else
        echo "[extended-modversions] FAIL"
        printf '%s\n' "$ext_out" | sed 's/^/    /' >&2
        mod_fail=1
    fi

    # 4. ARM64 branch relocation audit (CALL26/JUMP26 -> OBJECT/COMMON).
    reloc_out=$(sh "$RELOC_AUDIT" "$ko" 2>&1)
    reloc_rc=$?
    if [ "$reloc_rc" -eq 0 ]; then
        echo "[audit-ko-relocs] PASS $reloc_out"
    else
        echo "[audit-ko-relocs] FAIL"
        printf '%s\n' "$reloc_out" | sed 's/^/    /' >&2
        mod_fail=1
    fi

    # 5. Optional full ABI gate against Module.symvers.
    if [ "$RUN_ABI_GATE" -eq 1 ]; then
        ABIDIR="$TMP/abi.$index"
        mkdir -p -- "$ABIDIR"
        ln -s -- "$(realpath -- "$ko")" "$ABIDIR/$base"
        abi_args=(--our-symvers "$SYMVERS" --modules "$ABIDIR")
        [ -n "$JSON_DIR" ] && abi_args+=(--json "$JSON_DIR/abi-gate.$index.$base.json")
        abi_out=$(python3 -B "$ABI_GATE" "${abi_args[@]}" 2>&1)
        abi_rc=$?
        if [ "$abi_rc" -eq 0 ]; then
            echo "[gki-abi-gate] PASS"
        else
            echo "[gki-abi-gate] FAIL"
            mod_fail=1
        fi
        printf '%s\n' "$abi_out" | sed 's/^/    /'
    fi

    if [ "$mod_fail" -eq 0 ]; then
        passed=$((passed + 1))
        echo "[result] PASS $base"
    else
        failed=$((failed + 1))
        echo "[result] FAIL $base"
    fi
done

printf '\nsummary: modules=%d passed=%d failed=%d\n' "$total" "$passed" "$failed"
[ "$failed" -eq 0 ] || exit 1
exit 0
