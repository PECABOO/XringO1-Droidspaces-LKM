#!/usr/bin/env bash
# Generalized out-of-tree builder for droidspaces_ns.ko (XRING O1 GKI 6.18.21).
#
# Usage:
#   bash src/tools/build-userns-618.sh KERNEL_SOURCE KERNEL_BUILD EMPTY_OUTPUT_DIR
#   # or via environment variables:
#   KSRC=... KBUILD=... OUT=... bash src/tools/build-userns-618.sh
#
# Optional env vars:
#   DS_LLVM_SUFFIX   Toolchain suffix (e.g. -21, -20, or ""). Auto-detected if unset.
#   DS_GENDWARFKSYMS Path to host gendwarfksyms binary. Auto-detected from KBUILD if unset.
#   DS_STRICT_CONFIG Set to 1 to abort if KBUILD/.config differs from frozen g1d099.config.
#   DS_BUILD_JOBS    Parallel make jobs (default: 8).
#   DS_SRC_ROOT      Override path to repo src/ directory.
#
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

if [[ $# -eq 3 ]]; then
    ksrc_arg=$1
    kbuild_arg=$2
    out_arg=$3
elif [[ $# -eq 0 && -n "${KSRC:-}" && -n "${KBUILD:-}" && -n "${OUT:-}" ]]; then
    ksrc_arg=$KSRC
    kbuild_arg=$KBUILD
    out_arg=$OUT
else
    echo 'Usage: bash src/tools/build-userns-618.sh KERNEL_SOURCE KERNEL_BUILD EMPTY_OUTPUT_DIR' >&2
    exit 2
fi

default_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
root=$(realpath -e -- "${DS_SRC_ROOT:-$default_root}")
kernel_source=$(realpath -e -- "$ksrc_arg")
kernel_build=$(realpath -e -- "$kbuild_arg")
output=$(realpath -m -- "$out_arg")

for path in "$root" "$kernel_source" "$kernel_build" "$output"; do
    if [[ "$path" =~ [[:space:]] ]]; then
        echo "Kbuild requires a path without whitespace: $path" >&2
        exit 2
    fi
done

if [[ "$output/" == "$kernel_source/"* || "$output/" == "$kernel_build/"* ]]; then
    echo 'Choose an output directory outside the source and kernel build trees.' >&2
    exit 2
fi

expected_release='6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k'
[[ -s "$kernel_build/Module.symvers" && -r "$kernel_build/.config" &&
   -r "$kernel_build/include/config/kernel.release" ]] || {
    echo 'A prepared kernel build with .config, Module.symvers and kernel.release is required.' >&2
    exit 2
}

actual_release=$(cat "$kernel_build/include/config/kernel.release")
if [[ "$actual_release" != "$expected_release" ]]; then
    echo "Expected the g1d099 reference build tree ($expected_release), got $actual_release" >&2
    exit 2
fi

if ! cmp -s -- "$kernel_build/Module.symvers" "$root/build-inputs/g1d099.Module.symvers"; then
    echo 'Kernel build Module.symvers differs from the frozen g1d099 reference.' >&2
    exit 2
fi

if ! cmp -s -- "$kernel_build/.config" "$root/build-inputs/g1d099.config"; then
    if [[ "${DS_STRICT_CONFIG:-0}" == "1" ]]; then
        echo 'Kernel build .config differs from the frozen g1d099 reference (DS_STRICT_CONFIG=1).' >&2
        exit 2
    fi
    echo '[warn] kernel_build/.config differs from frozen g1d099.config (expected when prepared with a different clang version; continuing).' >&2
fi

if [[ -z "${DS_LLVM_SUFFIX+x}" ]]; then
    suffix=""
    for cand in -21 -20 ""; do
        if command -v "clang$cand" >/dev/null 2>&1; then
            suffix="$cand"
            break
        fi
    done
else
    suffix="$DS_LLVM_SUFFIX"
fi

for tool in clang ld.lld llvm-ar llvm-nm llvm-objcopy llvm-objdump; do
    command -v "$tool$suffix" >/dev/null 2>&1 || {
        echo "Tool missing from PATH: $tool$suffix" >&2
        exit 2
    }
done

make_args=()
gd=${DS_GENDWARFKSYMS:-}
if [[ -z "$gd" && -x "$kernel_build/scripts/gendwarfksyms/gendwarfksyms" ]]; then
    gd="$kernel_build/scripts/gendwarfksyms/gendwarfksyms"
fi
if [[ -n "$gd" ]]; then
    gendwarfksyms=$(realpath -e -- "$gd")
    [[ -x "$gendwarfksyms" ]] || { echo 'gendwarfksyms is not executable.' >&2; exit 2; }
    make_args+=("gendwarfksyms=$gendwarfksyms")
fi

mkdir -p -- "$output"
if [[ -n $(find "$output" -mindepth 1 -maxdepth 1 -print -quit) ]]; then
    echo "Use an empty output directory: $output" >&2
    exit 2
fi

mkdir -p -- "$output/generated/asm"
bash "$kernel_source/scripts/syscallhdr.sh" \
    --abis common,64,renameat,rlimit,memfd_secret --emit-nr \
    "$kernel_source/scripts/syscall.tbl" "$output/generated/asm/unistd_64.h"

prefix_flags="-ffile-prefix-map=$root=/ds-v35-build -fmacro-prefix-map=$root=/ds-v35-build"
prefix_flags+=" -ffile-prefix-map=$kernel_source=ksrc -fmacro-prefix-map=$kernel_source=ksrc"
prefix_flags+=" -ffile-prefix-map=$kernel_build=kbuild -fmacro-prefix-map=$kernel_build=kbuild"
prefix_flags+=" -ffile-prefix-map=$output=/ds-v35-build/out -fmacro-prefix-map=$output=/ds-v35-build/out"

flags="-fsanitize=kcfi -fsanitize-cfi-icall-experimental-normalize-integers -ffixed-x18"
flags+=" -mbranch-protection=pac-ret+bti -fno-stack-check -I$output/generated"
flags+=" -include $root/jinghu-adaptation/build-flags.h"
flags+=" $prefix_flags"
flags+=" -Wno-misleading-indentation -Wno-unused-variable -Wno-unused-but-set-variable"
flags+=" -Wno-missing-prototypes"
flags+=" -Wno-unknown-sanitizers"

make -C "$kernel_source" "O=$kernel_build" "M=$root/Droidspaces-LKM" "MO=$output" \
    TARGET=namespace PORT_DIR=src/port618 USERNS=1 ARCH=arm64 "HOSTCC=${HOSTCC:-gcc}" \
    "CC=clang$suffix" "LD=ld.lld$suffix" "AR=llvm-ar$suffix" "NM=llvm-nm$suffix" \
    "OBJCOPY=llvm-objcopy$suffix" "OBJDUMP=llvm-objdump$suffix" \
    "KCFLAGS=$flags" \
    "KAFLAGS=$prefix_flags" \
    KBUILD_MODPOST_WARN=1 "${make_args[@]}" \
    -j "${DS_BUILD_JOBS:-8}" modules 2>&1 | tee "$output/build.log"

"llvm-nm$suffix" -u "$output/droidspaces_ns.ko" > "$output/imports.txt"
sha256sum "$output/droidspaces_ns.ko"
