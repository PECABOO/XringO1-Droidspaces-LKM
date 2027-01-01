# Source Provenance & Lineage / 源码溯源与演进脉络

This document maps the exact lineage from upstream repositories through `@ayyy7128`'s XRING O1 / Android 17 GKI `6.18.21` port to PECABOO's antibrick, kCFI, `rstat`, and `pidfd` fixes in `src/`.

---

## 1. Lineage Overview

```text
Upstream Baselines
 ├── Shikochin/Droidspaces-LKM @ 8c14b35ce353bf1ddab56150733854e3eb440d68
 │     │
 │     ▼ (@ayyy7128 XRING O1 GKI 6.18.21 port: src/port618/ + 6.18 userns/mount/ucounts)
 │   v35 USER_NS Baseline (45 modified files + 5 new files)
 │     │
 │     ├──► patches/0001 (ds_droid_lkm_resident mutual exclusion in port618/main.c)
 │     ├──► patches/0002 (live_namespaces slab guard + ipc-task WARN_ON_ONCE)
 │     ├──► v1.2.3-exp DS_KCFI_OPT_OUT (4 TUs + src/jinghu-adaptation/build-flags.h)
 │     ├──► patches/0004 (kCFI typeid-aware 16-byte adrp stub in port618/hooks.c)
 │     ├──► patches/0005 (css_rstat_flush / css_rstat_updated NULL guards + free_cgroup_ns order)
 │     └──► patches/0006 (PIDFD_GET_USER_NAMESPACE + get_user_ns NULL guard in port618/pidfd.c)
 │           │
 │           ▼
 │   src/Droidspaces-LKM/  (Unified v1.2.6 Source Tree)
 │
 └── Dere3046/_patchHarmony @ 7af2f616a90ba87adfd5214632bcbe8017eab5a2
       │
       ▼ (@ayyy7128 XRING O1 GKI 6.18.21 port: syscall_entry=1 kprobe dispatch, SCS thread_info)
     src/droid_lkm/ + src/jinghu-adaptation/ + src/jinghu-optional-adaptation/
       ├──► patches/0003 (load-all-manual.sh ksud + hash update + device-agnostic kernel gate)
       └──► -ffile-prefix-map hardening in Makefile & src/tools/build-stable-618.sh
```

---

## 2. Detailed Component Provenance

### 2.1 `src/Droidspaces-LKM/` (`droidspaces_ns.ko`)

1. **Upstream Base**: `Shikochin/Droidspaces-LKM` commit `8c14b35ce353bf1ddab56150733854e3eb440d68` (plus `vendor/kallrecon` from `Dere3046/KallRecon@b258fb67`).
2. **`@ayyy7128` GKI `6.18.21` Port**:
   - Ported 6.12 hooks and namespace/VFS/mount/FUSE layers to Android 17 GKI `6.18.21` (`src/port618/` and `src/userns/*-618.c`, including `src/port618/pid-ref-trace.h`, `src/userns/compat/linux/user_namespace_618.h`, `src/userns/live-mount-618.c`, `src/userns/live-ucounts-618.c`, and `src/userns/syscall-original.S`).
3. **Selective kCFI Opt-Out (`v1.2.3-exp`, paired with `src/jinghu-adaptation/build-flags.h`)**:
   - Stock XRING O1 `g284` enforces `CONFIG_CFI=y` (non-permissive). Global disabling of `-fsanitize=kcfi` would break kernel-to-module indirect calls (missing 4-byte kCFI typeid preambles).
   - Instead, `src/jinghu-adaptation/build-flags.h` defines `DS_KCFI_OPT_OUT` (`__attribute__((__no_sanitize__("cfi", "kcfi")))`), preserving function entry typeid preambles while suppressing cross-tree indirect-call `brk #0x8229` mismatches inside 4 specific translation units via `#pragma clang attribute push(DS_KCFI_OPT_OUT, apply_to = function)` / `pop`:
     - `src/port618/nsproxy.c`
     - `src/port618/proc_ns.c`
     - `src/userns/live-mount-618.c`
     - `src/userns/live-unix.c`
   - Note: `patches/0001`–`0006` in `patches/` target the `@ayyy7128` baseline cleanly with `-p1 -F0`; the `DS_KCFI_OPT_OUT` pragma delta above is already integrated directly in `src/Droidspaces-LKM/`.
4. **Antibrick & Runtime Fixes (`patches/0001`, `0002`, `0004`, `0005`, `0006`)**:
   - `0001`: Refuses `droidspaces_ns` initialization (`-EBUSY`) when `droid_lkm` symbols are resident.
   - `0002`: Preserves `user_ns_cachep` if namespaces outlive the module (`ds_userns_core_exit`), and asserts `WARN_ON_ONCE(task != current)` in `ds_ipc_task_install()`.
   - `0004`: Typeid-aware 16-byte `adrp` inline hook stub in `src/port618/hooks.c`, protecting adjacent function `-4` kCFI typeid preambles (`patch_limit(size) = size - 4`).
   - `0005`: Adds `src/userns/live-rstat.c` (`ds_css_rstat_flush` / `ds_css_rstat_updated` NULL/torn-list/released-css guards) and fixes `ds_userns_free_cgroup_ns()` teardown order (`ns_tree_remove` before `put_css_set`).
   - `0006`: Enables `PIDFD_GET_USER_NAMESPACE` in `ds_pidfd_ioctl()` (`src/port618/pidfd.c`) with a NULL guard before `to_ns_common()`, resolving systemd 259 `status=233/RUNTIME_DIRECTORY` natively in the kernel layer.
   - `0007`: Opt-in `MOUNT_ATTR_IDMAP` / `mnt_idmap` `idmapped_binds` support (`patches/0007-userns-idmap-binds.patch`), verified on stock `boot` (`g284`) with Droidspaces `v7.6.0` **36/36 pass**.
   - `patches/optional/`: T54-1 (`t54-fuse-passthrough-optin.patch`) and T54-3 (`t54-overlayfs-userxattr-optin.patch`) reference patches. Since `v1.3.2-antibrick` both are integrated directly into `src/Droidspaces-LKM/` (`src/userns/live-fuse-request.c`, `src/userns/live-overlayfs.c`, `src/port618/hooks.c`, `src/userns/live-fs-context.c`, `Makefile`) as read-only bool module parameters defaulting to `false`/`0` (`ds_fuse_child_passthrough`, `ds_userns_overlayfs`); the patch files are retained for historical review and are documented in `patches/optional/README.md`.

### 2.2 `src/droid_lkm/` & `src/jinghu-adaptation/` (`droid_lkm.ko`)

1. **Upstream Base**: `Dere3046/_patchHarmony` commit `7af2f616a90ba87adfd5214632bcbe8017eab5a2`, with vendored GPL-2.0 dependencies (`deps/{HooKern,KallRecon,KernCall,Type_info}` and `.sdk/`).
2. **`@ayyy7128` GKI `6.18.21` Port**:
   - Added `syscall_entry=1` read-only `sys_call_table` + kprobe redirect path, `CONFIG_SHADOW_CALL_STACK` (`-ffixed-x18`) alignment in `build-flags.h`, and `munmap_vmi.o` selection.
3. **Open-Source Hardening**:
   - `src/droid_lkm/Makefile` adds `-ffile-prefix-map` mappings and overridable `ODIR` so clean builds embed zero host build paths.

### 2.3 `src/jinghu-optional-adaptation/` & Companion Modules

- Pure source, Makefiles, staged QEMU VM regression fixtures, and user-space test cases for:
  - `ds_br_netfilter.ko` (`br-netfilter/`) — T54-2 optional bridge netfilter adaptation for `CONFIG_BRIDGE_NETFILTER=n` / `CONFIG_NETFILTER_FAMILY_BRIDGE=n` (`GPL-2.0-only` kernel-derived sources; `build.sh`/`README.md` `LicenseRef-MITNC-1.0`; links `src/droid_lkm/deps/KallRecon` without vendoring a duplicate copy).
  - T54 user-space probes (`tests/t54-idmap-probe.c`, `tests/t54-overlayfs-probe.c`, `LicenseRef-MITNC-1.0`).
  - `ds_devtmpfs.ko` (`devtmpfs/`)
  - `ds_ip6table_nat.ko` (`ipv6-nat/`)
  - `ds_macvlan.ko` (`macvlan/`)
  - `ds_xt_addrtype.ko` (`xt_addrtype/`)
- `load-all-manual.sh` has `patches/0003` applied (using `ksud insmod`, updated `ds_devtmpfs.ko` hash, and device-agnostic kernel/BTF checks).

### 2.4 `scripts/` — Offline GKI 6.18 Anti-Brick Gates

- **`scripts/gki-sdk/`**: minimal vendored subset of [`PaeoniaOS/gki-sdk`](https://github.com/PaeoniaOS/gki-sdk) (formerly `UniOHOS/gki-sdk`, `MIT`, commit `084f767eecdd876c3140e7596518bd19b4844c1e`):
  - `_elfmod.py` — pure-Python ELF64 parser supporting classic `__versions` and Linux 6.18 `EXTENDED_MODVERSIONS` (`__version_ext_crcs` / `__version_ext_names`);
  - `kcfi-ko-gate.py` — `.gnu.linkonce.this_module == 0x680`, zero ARM64 GOT relocations (`311/312` etc.), zero weak undefined symbols, optional `__kcfi_typeid_*` cross-check;
  - `abi-gate.py` — offline symbol CRC / unresolved-import ABI gate;
  - upstream `LICENSE` and copyright headers preserved (see `scripts/gki-sdk/UPSTREAM.md`).
- **`scripts/gki-extmodversions-gate.py`**: GPL-2.0-only `EXTENDED_MODVERSIONS` structure + optional `Module.symvers` CRC gate built on the vendored `_elfmod.py`.
- **`scripts/verify-ko-gki618.sh`**: unified wrapper running `antibrick/tools/audit-kcfi.py`, `gki-kcfi-ko-gate.py`, and `gki-extmodversions-gate.py` (plus optional `--abi-gate` / `--vmlinux` / `--json-dir`).
- **`scripts/audit-ko-relocs.sh` & `scripts/strip-ko.sh`** (`GPL-2.0-only`, adapted from [`Dere3046/_patchHarmony`](https://github.com/Dere3046/_patchHarmony)): direct-branch-to-OBJECT relocation auditor and DWARF-only `--strip-debug` `.ko` slimmer preserving `.symtab`, `.BTF`, `.modinfo`, build-id, and relocations.
- **`scripts/btf-ota-audit.py`, `scripts/multi-btf-manifest.py`, `scripts/multi-btf-dispatcher.sh`, `scripts/tests/test-t53-btf-engine.sh`** (`LicenseRef-MITNC-1.0`): T53 BTF-driven cross-OTA layout/signature drift auditor, deterministic multi-BTF manifest/packer, fail-closed POSIX/mksh dispatcher, and automated test suite.
- **`scripts/tests/test-verify-ko-gki618.sh`**: self-contained synthetic arm64 ELF fixture unit tests plus optional real-module smoke run.
- **`Hi-Jiajun/xiaomi-dijun-devicetree`** (`GPL-2.0`): cited as XRING O1 hardware / device-tree reference.
- **`README.md` / `README.en.md`**: bilingual documentation split into separate concise Simplified Chinese default and English editions; single top-level safety warning; complete credits in `README.md`, `README.en.md`, `LICENSES.md`, and `THIRD-PARTY-LICENSES.md`.

---

## 3. Excluded Artifacts & Sanitization Policy

To keep the Git repository clean, reproducible, and free of large binaries or private workspace metadata:

1. **Excluded Large Binaries & Build Outputs**:
   - All prebuilt `.ko`, `.o`, `.zip`, `.btf` blobs (including `g284-vmlinux.btf`, `v35-tested.btf`, historical `artifacts/`, `experimental/`, `release/`, and `antibrick/dist/*.zip`). Prebuilt release archives continue to live on GitHub Releases.
   - Prebuilt x86-64 ELF helper `.sdk/tools/replace-ollvm-sym` (source `replace-ollvm-sym.c` is kept).
   - Python `__pycache__/` and `*.pyc` files, and `antibrick/.work/`.
2. **Path & Metadata Sanitization**:
   - All author-local WSL/Windows workspace paths and personal usernames in `src/jinghu-adaptation/`, `src/jinghu-optional-adaptation/`, and `src/tools/` were parameterized via environment variables (`DS_KERNEL_TREE`, `DS_KERNEL_SRC`, `DS_KERNEL_BUILD`, `DS_STAGE`, `DS_VM_STAGE`, `DS_NDK_CLANG`, `DS_LLVM_SUFFIX`).
   - All kernel builds use `-ffile-prefix-map` to strip host filesystem paths from DWARF debug info and `.rodata` (`__FILE__` / `__bug_table`).
