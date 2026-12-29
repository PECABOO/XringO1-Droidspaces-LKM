#!/usr/bin/env bash
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
# Out-of-tree reproducible builder for ds_br_netfilter.ko (GKI 6.18.21, strict kCFI).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"

KSRC="${DS_KERNEL_SRC:-}"
KBUILD="${DS_KERNEL_BUILD:-}"
KALLRECON_DIR="${DS_KALLRECON_DIR:-$REPO_ROOT/src/droid_lkm/deps/KallRecon}"
GENERATED_INC="${DS_GENERATED_INC:-}"
OUT_DIR="${DS_OUT_DIR:-$SCRIPT_DIR/out}"
LLVM_SUFFIX="${DS_LLVM_SUFFIX:--21}"
JOBS="${DS_JOBS:-$(nproc)}"

if [[ -z "$KSRC" || -z "$KBUILD" ]]; then
    echo "Usage: DS_KERNEL_SRC=<kernel-src> DS_KERNEL_BUILD=<kbuild> [DS_KALLRECON_DIR=...] [DS_GENERATED_INC=...] [DS_OUT_DIR=...] [DS_LLVM_SUFFIX=-21] $0" >&2
    exit 1
fi

if [[ ! -d "$KALLRECON_DIR/lib" ]]; then
    echo "ERROR: KallRecon lib directory not found: $KALLRECON_DIR/lib" >&2
    exit 1
fi

mkdir -p "$OUT_DIR"
STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ds-brnf-build.XXXXXX")"
trap 'rm -rf "$STAGE_DIR"' EXIT

MODDIR="$STAGE_DIR/br-netfilter"
mkdir -p "$MODDIR/deps"
cp -a "$SCRIPT_DIR/Makefile" \
      "$SCRIPT_DIR/br_netfilter_hooks.c" \
      "$SCRIPT_DIR/br_netfilter_ipv6.c" \
      "$SCRIPT_DIR/br_nf_ext.h" \
      "$SCRIPT_DIR/br_private.h" \
      "$SCRIPT_DIR/symbols.c" \
      "$SCRIPT_DIR/symbols.h" \
      "$MODDIR/"
ln -s "$KALLRECON_DIR" "$MODDIR/deps/KallRecon"

export ARCH=arm64 HOSTCC="${HOSTCC:-gcc}"

prefix_flags="-ffile-prefix-map=$STAGE_DIR=/ds-brnf-stage"
prefix_flags+=" -fmacro-prefix-map=$STAGE_DIR=/ds-brnf-stage"
prefix_flags+=" -ffile-prefix-map=$SCRIPT_DIR=/ds-brnf-src"
prefix_flags+=" -fmacro-prefix-map=$SCRIPT_DIR=/ds-brnf-src"
prefix_flags+=" -ffile-prefix-map=$KSRC=/ds-brnf-build/kernel-src"
prefix_flags+=" -fmacro-prefix-map=$KSRC=/ds-brnf-build/kernel-src"
prefix_flags+=" -ffile-prefix-map=$KBUILD=/ds-brnf-build/kbuild"
prefix_flags+=" -fmacro-prefix-map=$KBUILD=/ds-brnf-build/kbuild"
prefix_flags+=" -ffile-prefix-map=$KALLRECON_DIR=/ds-brnf-deps/KallRecon"
prefix_flags+=" -fmacro-prefix-map=$KALLRECON_DIR=/ds-brnf-deps/KallRecon"
if [[ -n "${HOME:-}" ]]; then
    prefix_flags+=" -ffile-prefix-map=$HOME=/ds-home"
    prefix_flags+=" -fmacro-prefix-map=$HOME=/ds-home"
fi

inc_flags=""
if [[ -n "$GENERATED_INC" ]]; then
    inc_flags="-I$GENERATED_INC"
    prefix_flags+=" -ffile-prefix-map=$GENERATED_INC=/ds-brnf-generated"
    prefix_flags+=" -fmacro-prefix-map=$GENERATED_INC=/ds-brnf-generated"
fi

export KCFLAGS="-fsanitize=kcfi -fsanitize-cfi-icall-experimental-normalize-integers -ffixed-x18 -mbranch-protection=pac-ret+bti -fno-stack-check $inc_flags -include $SCRIPT_DIR/build-flags.h $prefix_flags -Wno-misleading-indentation -Wno-unused-variable -Wno-unused-but-set-variable"
export KAFLAGS="$prefix_flags"

make_args=()
if [[ -x "$KBUILD/scripts/gendwarfksyms/gendwarfksyms" ]]; then
    make_args+=("gendwarfksyms=$KBUILD/scripts/gendwarfksyms/gendwarfksyms")
fi

make -C "$KSRC" "O=$KBUILD" "M=$MODDIR" \
    CC="clang${LLVM_SUFFIX}" LD="ld.lld${LLVM_SUFFIX}" \
    AR="llvm-ar${LLVM_SUFFIX}" NM="llvm-nm${LLVM_SUFFIX}" \
    OBJCOPY="llvm-objcopy${LLVM_SUFFIX}" OBJDUMP="llvm-objdump${LLVM_SUFFIX}" \
    "${make_args[@]}" KBUILD_MODPOST_WARN=1 -j"$JOBS" modules \
    2>&1 | tee "$OUT_DIR/build-br-netfilter.log"

cp "$MODDIR/ds_br_netfilter.ko" "$OUT_DIR/ds_br_netfilter.ko"
echo "Built: $OUT_DIR/ds_br_netfilter.ko"
