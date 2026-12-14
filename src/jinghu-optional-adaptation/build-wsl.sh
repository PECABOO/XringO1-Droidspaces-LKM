#!/bin/bash
set -euo pipefail

project=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)
stage=${DS_OPTIONAL_STAGE:-/tmp/droidspaces-jinghu-optional}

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

gd=${DS_GENDWARFKSYMS:-}
if [[ -z "$gd" && -x "$kbuild/scripts/gendwarfksyms/gendwarfksyms" ]]; then
    gd="$kbuild/scripts/gendwarfksyms/gendwarfksyms"
fi
ndk_clang=${DS_NDK_CLANG:-aarch64-linux-android29-clang}
artifacts_dir=${DS_ARTIFACTS_DIR:-$stage/artifacts}

export ARCH=arm64 HOSTCC="${HOSTCC:-gcc}"
target=${1:-ipv6-nat}
source_dir=$target
case "$target" in
  ipv6-nat) module=ds_ip6table_nat ;;
  devtmpfs) module=ds_devtmpfs ;;
  devtmpfs-fixture) module=ds_devtmpfs_fixture ;;
  macvlan) module=ds_macvlan ;;
  xt-addrtype) module=ds_xt_addrtype; source_dir=xt_addrtype ;;
  userns-core) module=ds_userns_core_test ;;
  userns-task) module=ds_userns_task_test ;;
  userns-fork) module=ds_userns_fork_test ;;
  userns-exec) module=ds_userns_exec_test ;;
  userns-fscontext) module=ds_userns_fscontext_test ;;
  userns-nsfs) module=ds_userns_nsfs_test ;;
  userns-mntlife) module=ds_userns_mntlife_test ;;
  userns-mnttree) module=ds_userns_mnttree_test ;;
  userns-mntanon) module=ds_userns_mntanon_test ;;
  userns-sbowner) module=ds_userns_sbowner_test ;;
  *) echo 'Usage: build-wsl.sh ipv6-nat|devtmpfs|devtmpfs-fixture|macvlan|xt-addrtype|userns-core|userns-task|userns-fork|userns-exec|userns-fscontext|userns-nsfs|userns-mntlife|userns-mnttree|userns-mntanon|userns-sbowner' >&2; exit 2 ;;
esac

mkdir -p "$stage/$target/deps" "$stage/generated/asm" "$artifacts_dir"
rsync -a "$project/jinghu-optional-adaptation/$source_dir/" "$stage/$target/"
rsync -a "$project/droid_lkm/deps/KallRecon" "$project/droid_lkm/deps/HooKern" "$stage/$target/deps/"
cp "$project/jinghu-adaptation/build-flags.h" "$stage/build-flags.h"
bash "$ksrc/scripts/syscallhdr.sh" --abis common,64,renameat,rlimit,memfd_secret --emit-nr \
    "$ksrc/scripts/syscall.tbl" "$stage/generated/asm/unistd_64.h"

prefix_flags="-ffile-prefix-map=$project=/ds-optional-build"
prefix_flags+=" -ffile-prefix-map=$stage=/ds-optional-stage"
prefix_flags+=" -ffile-prefix-map=$ksrc=/ds-optional-build/kernel-src"
prefix_flags+=" -ffile-prefix-map=$kbuild=/ds-optional-build/kbuild"

export KCFLAGS="-fsanitize=kcfi -fsanitize-cfi-icall-experimental-normalize-integers -ffixed-x18 -mbranch-protection=pac-ret+bti -fno-stack-check -I$stage/generated -include $stage/build-flags.h $prefix_flags -Wno-misleading-indentation -Wno-unused-variable -Wno-unused-but-set-variable"
export KAFLAGS="$prefix_flags"

make_args=()
if [[ -n "$gd" ]]; then
    make_args+=("gendwarfksyms=$gd")
fi

make -C "$ksrc" "O=$kbuild" "M=$stage/$target" \
    "CC=clang$suffix" "LD=ld.lld$suffix" "AR=llvm-ar$suffix" "NM=llvm-nm$suffix" \
    "OBJCOPY=llvm-objcopy$suffix" "OBJDUMP=llvm-objdump$suffix" \
    "${make_args[@]}" KBUILD_MODPOST_WARN=1 -j"${DS_BUILD_JOBS:-8}" modules 2>&1 | tee "$artifacts_dir/build-$target.log"

if [[ "$target" == userns-* ]]; then
  mkdir -p "$artifacts_dir/experiments"
  cp "$stage/$target/$module.ko" "$artifacts_dir/experiments/"
elif [[ "$target" == devtmpfs ]]; then
  cp "$stage/$target/$module.ko" "$artifacts_dir/ds_devtmpfs-o1-6.18.21.ko"
else
  cp "$stage/$target/$module.ko" "$artifacts_dir/"
fi

if [[ "$target" == devtmpfs ]]; then
  command -v "$ndk_clang" >/dev/null 2>&1 || { echo "Userspace compiler not found: $ndk_clang (set DS_NDK_CLANG)" >&2; exit 2; }
  "$ndk_clang" -O2 -static -Wall -Wextra "$project/jinghu-optional-adaptation/devtmpfs-test.c" -o "$artifacts_dir/ds-devtmpfs-test"
fi
