#!/bin/bash
set -euo pipefail

project=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
stage=${DS_STAGE:-/tmp/droidspaces-jinghu-adaptation}

if [[ -n "${DS_KERNEL_SRC:-}" && -n "${DS_KERNEL_BUILD:-}" ]]; then
    ksrc=$(realpath -e -- "$DS_KERNEL_SRC")
    kbuild=$(realpath -e -- "$DS_KERNEL_BUILD")
elif [[ -n "${DS_KERNEL_TREE:-}" ]]; then
    tree=$(realpath -e -- "$DS_KERNEL_TREE")
    ksrc="$tree/src"
    kbuild="$tree/build"
else
    echo "Set DS_KERNEL_TREE (containing src/ and build/) or both DS_KERNEL_SRC and DS_KERNEL_BUILD." >&2
    exit 2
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

ndk_clang=${DS_NDK_CLANG:-aarch64-linux-android29-clang}
artifacts_dir=${DS_ARTIFACTS_DIR:-$stage/artifacts}

export ARCH=arm64 HOSTCC="${HOSTCC:-gcc}"
mkdir -p "$stage/probe" "$stage/src" "$artifacts_dir"
rsync -a --exclude .git --exclude out "$project/droid_lkm/" "$stage/src/"
rsync -a "$project/jinghu-adaptation/entry-probe/" "$stage/probe/"
mkdir -p "$stage/probe/deps"
rsync -a "$stage/src/deps/HooKern" "$stage/src/deps/KallRecon" "$stage/probe/deps/"
cp "$project/jinghu-adaptation/build-flags.h" "$stage/build-flags.h"
mkdir -p "$stage/generated/asm"
bash "$ksrc/scripts/syscallhdr.sh" --abis common,64,renameat,rlimit,memfd_secret --emit-nr \
    "$ksrc/scripts/syscall.tbl" "$stage/generated/asm/unistd_64.h"

prefix_flags="-ffile-prefix-map=$project=/ds-droid-lkm-build"
prefix_flags+=" -ffile-prefix-map=$stage=/ds-droid-lkm-stage"
prefix_flags+=" -ffile-prefix-map=$ksrc=/ds-droid-lkm-build/kernel-src"
prefix_flags+=" -ffile-prefix-map=$kbuild=/ds-droid-lkm-build/kbuild"

export KCFLAGS="-fsanitize=kcfi -fsanitize-cfi-icall-experimental-normalize-integers -ffixed-x18 -mbranch-protection=pac-ret+bti -fno-stack-check -I$stage/generated -include $stage/build-flags.h $prefix_flags -Wno-misleading-indentation -Wno-unused-variable -Wno-unused-but-set-variable -Wno-missing-field-initializers -Wno-override-init"
export KAFLAGS="$prefix_flags"
tools=("CC=clang$suffix" "LD=ld.lld$suffix" "AR=llvm-ar$suffix" "NM=llvm-nm$suffix" "OBJCOPY=llvm-objcopy$suffix" "OBJDUMP=llvm-objdump$suffix")
jobs=${DS_BUILD_JOBS:-8}

case "${1:-probe}" in
probe)
  make -C "$ksrc" "O=$kbuild" "M=$stage/probe" "${tools[@]}" KBUILD_MODPOST_WARN=1 -j"$jobs" modules 2>&1 | tee "$artifacts_dir/build-probe.log"
  cp "$stage/probe/ds_entry_probe.ko" "$artifacts_dir/"
  command -v "$ndk_clang" >/dev/null 2>&1 || { echo "Userspace compiler not found: $ndk_clang (set DS_NDK_CLANG)" >&2; exit 2; }
  "$ndk_clang" -O2 -static "$project/jinghu-adaptation/entry-test.c" -o "$artifacts_dir/ds-entry-test"
  ;;
main)
  gd="${DS_GENDWARFKSYMS:-}"
  if [[ -z "$gd" && -x "$kbuild/scripts/gendwarfksyms/gendwarfksyms" ]]; then
      gd="$kbuild/scripts/gendwarfksyms/gendwarfksyms"
  fi
  if [[ -z "$gd" ]]; then
      if [[ -x "$stage/host/gendwarfksyms" ]]; then
          gd="$stage/host/gendwarfksyms"
      else
          mkdir -p "$stage/host"
          gcc -O2 -I"$ksrc/scripts/include" "$ksrc"/scripts/gendwarfksyms/*.c -o "$stage/host/gendwarfksyms" -ldw -lelf -lz
          gd="$stage/host/gendwarfksyms"
      fi
  fi
  make -C "$stage/src" "KDIR=$kbuild" "KSRC=$ksrc" VER=jinghu-6.18.21 MUNMAP_UNIT=src/main/ipcns/munmap_vmi.o \
      "gendwarfksyms=$gd" "${tools[@]}" KBUILD_MODPOST_WARN=1 MAKE="make -j$jobs" all 2>&1 | tee "$artifacts_dir/build-main.log"
  cp "$stage/src/out/jinghu-6.18.21/droid_lkm.ko" "$artifacts_dir/"
  ;;
tests)
  command -v "$ndk_clang" >/dev/null 2>&1 || { echo "Userspace compiler not found: $ndk_clang (set DS_NDK_CLANG)" >&2; exit 2; }
  for test_name in entry namespace; do
    "$ndk_clang" -O2 -static -Wall -Wextra "$project/jinghu-adaptation/$test_name-test.c" -o "$artifacts_dir/ds-${test_name/namespace/ns}-test"
  done
  ;;
*)
  echo 'Usage: build-wsl.sh probe|main|tests' >&2
  exit 2
  ;;
esac
