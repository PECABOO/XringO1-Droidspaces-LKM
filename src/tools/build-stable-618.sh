#!/usr/bin/env bash
# Generalized out-of-tree builder for droid_lkm.ko and companion modules
# (ds_devtmpfs, ds_ip6table_nat, ds_macvlan, ds_xt_addrtype) on GKI 6.18.21.
#
# Usage:
#   bash src/tools/build-stable-618.sh KERNEL_SOURCE KERNEL_BUILD EMPTY_OUTPUT_DIR [TARGET]
#   # TARGET: all (default) | droid_lkm | devtmpfs | ipv6-nat | macvlan | xt-addrtype
#   # or via environment variables KSRC, KBUILD, OUT, TARGET
#
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

if [[ $# -ge 3 && $# -le 4 ]]; then
    ksrc_arg=$1
    kbuild_arg=$2
    out_arg=$3
    target=${4:-all}
elif [[ $# -eq 0 && -n "${KSRC:-}" && -n "${KBUILD:-}" && -n "${OUT:-}" ]]; then
    ksrc_arg=$KSRC
    kbuild_arg=$KBUILD
    out_arg=$OUT
    target=${TARGET:-all}
else
    echo 'Usage: bash src/tools/build-stable-618.sh KERNEL_SOURCE KERNEL_BUILD EMPTY_OUTPUT_DIR [all|droid_lkm|devtmpfs|ipv6-nat|macvlan|xt-addrtype]' >&2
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

[[ -s "$kernel_build/Module.symvers" && -r "$kernel_build/.config" &&
   -r "$kernel_build/include/config/kernel.release" ]] || {
    echo 'A prepared kernel build with .config, Module.symvers and kernel.release is required.' >&2
    exit 2
}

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

stage="$output/.stage"
mkdir -p -- "$stage/generated/asm"
bash "$kernel_source/scripts/syscallhdr.sh" \
    --abis common,64,renameat,rlimit,memfd_secret --emit-nr \
    "$kernel_source/scripts/syscall.tbl" "$stage/generated/asm/unistd_64.h"

prefix_flags="-ffile-prefix-map=$root=/ds-stable-build -fmacro-prefix-map=$root=/ds-stable-build"
prefix_flags+=" -ffile-prefix-map=$stage=/ds-stable-build/stage -fmacro-prefix-map=$stage=/ds-stable-build/stage"
prefix_flags+=" -ffile-prefix-map=$kernel_source=ksrc -fmacro-prefix-map=$kernel_source=ksrc"
prefix_flags+=" -ffile-prefix-map=$kernel_build=kbuild -fmacro-prefix-map=$kernel_build=kbuild"
prefix_flags+=" -ffile-prefix-map=$output=/ds-stable-build/out -fmacro-prefix-map=$output=/ds-stable-build/out"

common_cflags="-fsanitize=kcfi -fsanitize-cfi-icall-experimental-normalize-integers -ffixed-x18"
common_cflags+=" -mbranch-protection=pac-ret+bti -fno-stack-check -I$stage/generated"
common_cflags+=" -include $root/jinghu-adaptation/build-flags.h"
common_cflags+=" $prefix_flags"
common_cflags+=" -Wno-misleading-indentation -Wno-unused-variable -Wno-unused-but-set-variable"

jobs=${DS_BUILD_JOBS:-8}
tools=("CC=clang$suffix" "LD=ld.lld$suffix" "AR=llvm-ar$suffix" "NM=llvm-nm$suffix" "OBJCOPY=llvm-objcopy$suffix" "OBJDUMP=llvm-objdump$suffix")

build_droid_lkm() {
    mkdir -p "$stage/droid_lkm"
    rsync -a --exclude .git --exclude out --exclude webui/node_modules "$root/droid_lkm/" "$stage/droid_lkm/"
    local dlkm_flags="$common_cflags -Wno-missing-field-initializers -Wno-override-init"
    make -C "$stage/droid_lkm" ARCH=arm64 "HOSTCC=${HOSTCC:-gcc}" \
        "KDIR=$kernel_build" "KSRC=$kernel_source" VER=jinghu-6.18.21 \
        MUNMAP_UNIT=src/main/ipcns/munmap_vmi.o \
        "${tools[@]}" "${make_args[@]}" \
        "KCFLAGS=$dlkm_flags" "KAFLAGS=$prefix_flags" \
        KBUILD_MODPOST_WARN=1 MAKE="make -j$jobs" all 2>&1 | tee "$output/build-droid_lkm.log"
    cp "$stage/droid_lkm/out/jinghu-6.18.21/droid_lkm.ko" "$output/droid_lkm.ko"
}

build_companion() {
    local tgt=$1
    local sdir=$tgt
    local ko=""
    case "$tgt" in
        devtmpfs) ko=ds_devtmpfs.ko ;;
        ipv6-nat) ko=ds_ip6table_nat.ko ;;
        macvlan) ko=ds_macvlan.ko ;;
        xt-addrtype) sdir=xt_addrtype; ko=ds_xt_addrtype.ko ;;
        *) echo "Unknown companion target: $tgt" >&2; exit 2 ;;
    esac
    mkdir -p "$stage/$tgt/deps"
    rsync -a "$root/jinghu-optional-adaptation/$sdir/" "$stage/$tgt/"
    rsync -a "$root/droid_lkm/deps/KallRecon" "$root/droid_lkm/deps/HooKern" "$stage/$tgt/deps/"
    make -C "$kernel_source" "O=$kernel_build" "M=$stage/$tgt" \
        ARCH=arm64 "HOSTCC=${HOSTCC:-gcc}" "${tools[@]}" "${make_args[@]}" \
        "KCFLAGS=$common_cflags" "KAFLAGS=$prefix_flags" \
        KBUILD_MODPOST_WARN=1 -j"$jobs" modules 2>&1 | tee "$output/build-$tgt.log"
    cp "$stage/$tgt/$ko" "$output/$ko"
}

case "$target" in
    all)
        build_droid_lkm
        for t in devtmpfs ipv6-nat macvlan xt-addrtype; do
            build_companion "$t"
        done
        ;;
    droid_lkm)
        build_droid_lkm
        ;;
    devtmpfs|ipv6-nat|macvlan|xt-addrtype)
        build_companion "$target"
        ;;
    *)
        echo "Unknown target: $target" >&2
        exit 2
        ;;
esac

sha256sum "$output"/*.ko
