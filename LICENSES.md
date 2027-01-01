# Licenses & Attribution / 许可证与归属声明

**Co-Authors / 共同作者**: **[PECABOO](https://github.com/PECABOO)** & **[@ayyy7128](https://github.com/ayyy7128)**

This repository is distributed under the **GNU General Public License v2.0 (`GPL-2.0`)**, matching the Linux kernel modules and upstream LKM frameworks it builds upon. See [`LICENSE`](LICENSE) for the full GPL-2.0 text and [`THIRD-PARTY-LICENSES.md`](THIRD-PARTY-LICENSES.md) for complete third-party notices.

---

## Per-Directory License & Provenance Matrix

| Directory / Component | License | Upstream / Author | Notes |
|---|---|---|---|
| Root (`LICENSE`, `README.md`, `README.en.md`, `LICENSES.md`, `THIRD-PARTY-LICENSES.md`, `docs/`) | `GPL-2.0` | PECABOO & `@ayyy7128` | Project documentation, release notes, build guide |
| `patches/` (`0001`–`0007`) & `patches/optional/*.patch` | `GPL-2.0` | PECABOO | Anti-brick, kCFI 16B `adrp` stub, `rstat` NULL guard, `PIDFD_GET_USER_NAMESPACE`, T54-4 `idmapped_binds` (`0007`), and the T54-1/T54-3 reference patches (`t54-fuse-passthrough-optin.patch`, `t54-overlayfs-userxattr-optin.patch`), built into `src/Droidspaces-LKM/` as default-off opt-ins since `v1.3.2` |
| `patches/optional/README.md` | `LicenseRef-MITNC-1.0` | PECABOO | Documentation for the built-in default-off T54 opt-in parameters and activation flags |
| `antibrick/` | `GPL-2.0` | PECABOO | `ds-preflight` (C), KernelSU module scripts, `ds-guard`, `ds-fix-container-systemd`, read-only WebUI, packer & test suite |
| `scripts/verify-ko-gki618.sh`, `scripts/gki-extmodversions-gate.py`, `scripts/tests/` | `GPL-2.0` | PECABOO | Unified offline GKI 6.18 anti-brick wrapper, `EXTENDED_MODVERSIONS` gate, unit/smoke tests |
| `scripts/audit-ko-relocs.sh`, `scripts/strip-ko.sh`, `scripts/tests/test-audit-ko-relocs.sh`, `scripts/tests/test-strip-ko.sh` | `GPL-2.0-only` | `Dere3046/_patchHarmony` + PECABOO | Direct-branch-to-OBJECT relocation auditor and DWARF-only `--strip-debug` `.ko` slimmer (preserving `.symtab`, `.BTF`, `.modinfo`, build-id, relocs) |
| `scripts/btf-ota-audit.py`, `scripts/multi-btf-manifest.py`, `scripts/multi-btf-dispatcher.sh`, `scripts/tests/test-t53-btf-engine.sh` | `LicenseRef-MITNC-1.0` | PECABOO & `@ayyy7128` | BTF-driven cross-OTA layout/signature drift auditor, multi-BTF manifest/packer, fail-closed POSIX/mksh dispatcher, and automated test suite |
| `scripts/gki-sdk/` | `MIT` | `PaeoniaOS/gki-sdk@084f767e` (formerly `UniOHOS/gki-sdk`) | Vendored minimal `_elfmod.py`, `kcfi-ko-gate.py`, `abi-gate.py` with upstream MIT `LICENSE` and copyright headers preserved |
| `src/Droidspaces-LKM/` | `GPL-2.0` | `Shikochin/Droidspaces-LKM@8c14b35c` + `@ayyy7128` + PECABOO | Core `droidspaces_ns` USER_NS / PID / IPC / mount / FUSE LKM ported to GKI 6.18.21 with `0001`–`0007` and built-in default-off T54-1 (`ds_fuse_child_passthrough`) / T54-3 (`ds_userns_overlayfs`) opt-ins since `v1.3.2` |
| `src/Droidspaces-LKM/vendor/kallrecon/` | `GPL-2.0` | `Dere3046/KallRecon@b258fb67` | Embedded KallRecon symbol resolver snapshot |
| `src/droid_lkm/` | `GPL-2.0` | `Dere3046/_patchHarmony@7af2f616` + `@ayyy7128` | Stable-tier PID / IPC / SysV / mqueue LKM ported to GKI 6.18.21 (`syscall_entry=1` kprobe dispatch) |
| `src/droid_lkm/deps/HooKern/` | `GPL-2.0` | `Dere3046/HooKern@fb54100` | Inline hook / kprobe / kCFI helper library (`SPDX: GPL-2.0-only`) |
| `src/droid_lkm/deps/KallRecon/` | `GPL-2.0` | `Dere3046/KallRecon@861480f` | Kernel kallsyms discovery library (`SPDX: GPL-2.0-only`) |
| `src/droid_lkm/deps/KernCall/` | `GPL-2.0` | `Dere3046/KernCall@cdec722` | Syscall table / slot discovery library (`SPDX: GPL-2.0-only`) |
| `src/droid_lkm/deps/Type_info/` | `GPL-2.0` | `Dere3046/Type_info@7182dae` | Kernel BTF / struct layout reader (`SPDX: GPL-2.0-only`) |
| `src/droid_lkm/.sdk/` | `GPL-2.0` | `Dere3046/KMSDK` | KMSDK build integration & `builtin/*` helpers (`SPDX: GPL-2.0-only`; prebuilt ELF binary excluded, C source kept) |
| `src/droid_lkm/webui/` | `MIT` | `Dere3046/_patchHarmony` | Standalone React / Vite / MDUI userspace frontend source (GPL-2.0 repo compatible) |
| `src/jinghu-adaptation/` | `GPL-2.0` | `@ayyy7128` + PECABOO | GKI 6.18.21 `build-flags.h` (`DS_KCFI_OPT_OUT`, `CONFIG_SHADOW_CALL_STACK`), entry probe & namespace tests |
| `src/jinghu-optional-adaptation/` | `GPL-2.0` | `@ayyy7128` + Linux `6.18.21` | Companion external modules (`devtmpfs`, `ipv6-nat`, `macvlan`, `xt_addrtype`, `br-netfilter`), staged USER_NS QEMU VM fixtures & tests |
| `src/jinghu-optional-adaptation/br-netfilter/` | `GPL-2.0-only` / `LicenseRef-MITNC-1.0` | Linux `6.18.21` + PECABOO | Optional T54-2 `ds_br_netfilter.ko` source (kernel-derived `Makefile`, `*.c`, `*.h` under `GPL-2.0-only`/`GPL-2.0-or-later`; `build.sh` and `README.md` under `LicenseRef-MITNC-1.0`) |
| `src/jinghu-optional-adaptation/tests/t54-*.c` | `LicenseRef-MITNC-1.0` | PECABOO | Static ARM64 user-space probes `t54-idmap-probe.c` (T54-4) and `t54-overlayfs-probe.c` (T54-3) |
| `src/build-inputs/` | `GPL-2.0` | Android 17 / GKI `6.18.21` | Reference `g1d099` `.config`, `Module.symvers`, `kernel.release`, and `g284` import symbol list |
| `src/tools/` | `GPL-2.0` | `@ayyy7128` + PECABOO | Generalized out-of-tree build scripts with `-ffile-prefix-map` path sanitization |

---

## Upstream Attribution

1. **[Shikochin/Droidspaces-LKM](https://github.com/Shikochin/Droidspaces-LKM)** (`GPL-2.0`)
   - Baseline commit: `8c14b35ce353bf1ddab56150733854e3eb440d68`
   - Base implementation of `droidspaces_ns` (USER_NS, PID/IPC/cgroup/mount/FUSE/nsfs runtime emulation).
2. **[Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony)** (`GPL-2.0`)
   - Baseline commit: `7af2f616a90ba87adfd5214632bcbe8017eab5a2`
   - Base implementation of `droid_lkm`, plus supporting libraries `HooKern`, `KallRecon`, `KernCall`, `Type_info`, and `KMSDK`.
3. **Linux Kernel / Android 17 GKI `6.18.21`** (`GPL-2.0-only`)
   - Reference kernel headers/configurations and companion driver sources (`devtmpfs`, `ip6table_nat`, `macvlan`, `xt_addrtype`).
4. **[PaeoniaOS/gki-sdk](https://github.com/PaeoniaOS/gki-sdk)** (formerly `UniOHOS/gki-sdk`, `MIT`)
   - Pinned commit: `084f767eecdd876c3140e7596518bd19b4844c1e`
   - Pure-Python offline GKI 6.18 ELF / kCFI / GOT / `EXTENDED_MODVERSIONS` / CRC gates vendored under `scripts/gki-sdk/` (`_elfmod.py`, `kcfi-ko-gate.py`, `abi-gate.py`). Upstream MIT `LICENSE` and copyright headers preserved.
5. **Community References & Ecosystem**
   - [misaka5202/droidspaces-lkm](https://github.com/misaka5202/droidspaces-lkm) — multi-KMI / minimal-intrusion reference (no explicit license file at the inspected HEAD; referenced as community design only, no source copied).
   - [ravindu644/Droidspaces-OSS](https://github.com/ravindu644/Droidspaces-OSS) (`GPL-3.0`) — Droidspaces open-source runtime (separate userspace project; not linked into kernel modules).
   - [tiann/KernelSU](https://github.com/tiann/KernelSU) (`GPL-3.0`) — KernelSU LKM ecosystem/interface reference (separate project).
   - [Hi-Jiajun/xiaomi-dijun-devicetree](https://github.com/Hi-Jiajun/xiaomi-dijun-devicetree) (`GPL-2.0`) — XRING O1 hardware / device-tree reference.
   - [Dere3046/KallRecon](https://github.com/Dere3046/KallRecon), [cyanmint/lkm4ctr](https://github.com/cyanmint/lkm4ctr), [SuperTurtleDev/anland](https://github.com/SuperTurtleDev/anland) (`GPL-3.0`), [collegeming/xring-o3-droidspaces-package](https://github.com/collegeming/xring-o3-droidspaces-package), [PECABOO/Droidspaces-Xring-O1](https://github.com/PECABOO/Droidspaces-Xring-O1).
