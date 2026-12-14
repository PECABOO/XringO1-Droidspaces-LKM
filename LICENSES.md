# Licenses & Attribution / 许可证与归属声明

**Co-Authors / 共同作者**: **[PECABOO](https://github.com/PECABOO)** & **[@ayyy7128](https://github.com/ayyy7128)**

This repository is distributed under the **GNU General Public License v2.0 (`GPL-2.0`)**, matching the Linux kernel modules and upstream LKM frameworks it builds upon. See [`LICENSE`](LICENSE) for the full GPL-2.0 license text.

---

## Per-Directory License & Provenance Matrix

| Directory / Component | License | Upstream / Author | Notes |
|---|---|---|---|
| Root (`LICENSE`, `README.md`, `docs/`) | `GPL-2.0` | PECABOO & `@ayyy7128` | Project documentation, release notes, build guide |
| `patches/` (`0001`–`0006`) | `GPL-2.0` | PECABOO | Anti-brick, kCFI 16B `adrp` stub, `rstat` NULL guard, and `PIDFD_GET_USER_NAMESPACE` patches |
| `antibrick/` | `GPL-2.0` | PECABOO | `ds-preflight` (C), KernelSU module scripts, `ds-guard`, `ds-fix-container-systemd`, read-only WebUI, packer & test suite |
| `src/Droidspaces-LKM/` | `GPL-2.0` | `Shikochin/Droidspaces-LKM@8c14b35c` + `@ayyy7128` + PECABOO | Core `droidspaces_ns` USER_NS / PID / IPC / mount / FUSE LKM ported to GKI 6.18.21 with `0001`–`0006` & selective kCFI opt-out |
| `src/Droidspaces-LKM/vendor/kallrecon/` | `GPL-2.0` | `Dere3046/KallRecon@b258fb67` | Embedded KallRecon symbol resolver snapshot |
| `src/droid_lkm/` | `GPL-2.0` | `Dere3046/_patchHarmony@7af2f616` + `@ayyy7128` | Stable-tier PID / IPC / SysV / mqueue LKM ported to GKI 6.18.21 (`syscall_entry=1` kprobe dispatch) |
| `src/droid_lkm/deps/HooKern/` | `GPL-2.0` | `Dere3046/HooKern@fb54100` | Inline hook / kprobe / kCFI helper library (`SPDX: GPL-2.0-only`) |
| `src/droid_lkm/deps/KallRecon/` | `GPL-2.0` | `Dere3046/KallRecon@861480f` | Kernel kallsyms discovery library (`SPDX: GPL-2.0-only`) |
| `src/droid_lkm/deps/KernCall/` | `GPL-2.0` | `Dere3046/KernCall@cdec722` | Syscall table / slot discovery library (`SPDX: GPL-2.0-only`) |
| `src/droid_lkm/deps/Type_info/` | `GPL-2.0` | `Dere3046/Type_info@7182dae` | Kernel BTF / struct layout reader (`SPDX: GPL-2.0-only`) |
| `src/droid_lkm/.sdk/` | `GPL-2.0` | `Dere3046/KMSDK` | KMSDK build integration & `builtin/*` helpers (`SPDX: GPL-2.0-only`; prebuilt ELF binary excluded, C source kept) |
| `src/droid_lkm/webui/` | `MIT` | `Dere3046/_patchHarmony` | Standalone React / Vite / MDUI userspace frontend source (GPL-2.0 repo compatible) |
| `src/jinghu-adaptation/` | `GPL-2.0` | `@ayyy7128` + PECABOO | GKI 6.18.21 `build-flags.h` (`DS_KCFI_OPT_OUT`, `CONFIG_SHADOW_CALL_STACK`), entry probe & namespace tests |
| `src/jinghu-optional-adaptation/` | `GPL-2.0` | `@ayyy7128` + Linux `6.18.21` | Companion external modules (`devtmpfs`, `ipv6-nat`, `macvlan`, `xt_addrtype`), staged USER_NS QEMU VM fixtures & tests |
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
4. **Community Acknowledgements**
   - [ravindu644/Droidspaces-OSS](https://github.com/ravindu644/Droidspaces-OSS)
   - [tiann/KernelSU](https://github.com/tiann/KernelSU)
   - [cyanmint/lkm4ctr](https://github.com/cyanmint/lkm4ctr) & [misaka5202/droidspaces-lkm](https://github.com/misaka5202/droidspaces-lkm)
