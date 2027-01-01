**[简体中文](README.md)** · **English**

# XRING O1 Droidspaces No-Flash-Boot Kernel Modules (`v1.3.2-antibrick` / `stable-nouserns-v1.2.9`)

**Authors: PECABOO & @ayyy7128** · Target device: Xiaomi Pad 7 Ultra (`jinghu` / XRING O1) · Android 17 / GKI `6.18.21`

> [!CAUTION]
> **Safety Warning & Disclaimer (the only one in this document — read before proceeding)**
>
> - **Never cross-flash kernels**: KernelSU `android17-6.18` `kg5` (XRING `6.18.21`) and `kg6` (`6.18.65`) are incompatible kernel branches. **Modules built for one strictly must not be flashed or loaded on the other.** These modules support only the two `6.18.21` kernels listed below; `uname -r` must match exactly — the wrong branch may reject the module or brick the device.
> - **Premise & boundaries**: Intended for devices already set up with KernelSU (including **locked-bootloader temporary-root** setups), with **no `boot` / `init_boot` flashing and no partition modification or flashing**. Every module script contains zero `reboot` / `svc power reboot` / `setprop ctl.restart`.
> - **Dual-level protection is not zero risk**: `v1.3.2-antibrick` provides **dual-level protection** — 8 `ds-preflight` gates plus the `ds-guard` boot fuse sentinel — but these are best-effort engineering mitigations only and **never guarantee zero risk or immunity from bricking**. Runtime LKM loading, inline hooks / kprobes / kCFI stubs, and kernel capability changes can still cause permanent bricking, bootloops, Kernel Panic / Oops / cold resets, data loss, voided warranty, broken OTA updates, unusable banking/payment/DRM/anti-cheat apps, and weakened security sandboxes. **Never use this on a primary device or any device with unbacked-up data**; back up offline and make sure you can recover before proceeding.
> - **Liability**: This is an unofficial community research and experimental project, unaffiliated with Xiaomi / XRING / Google / Linux / KernelSU / Droidspaces / Anland or any vendor or project. Third-party privilege-escalation methods, Anland compatibility builds, and external links are maintained independently and are not endorsed or warranted here. All source code, scripts, patches, and release artifacts are provided **AS IS**, without warranty of any kind, express or implied. Accessing, building, flashing, loading, or referencing anything in this repository means you understand and accept all risks and consequences personally; stop and delete everything if you disagree. For lawful personal research and testing on devices you own only.

## 1. Overview

The stock `6.18.21` kernel disables `CONFIG_PID_NS` / `CONFIG_IPC_NS` / `CONFIG_SYSVIPC` / `CONFIG_USER_NS`, so container systemd, Docker / Podman / bwrap, and USER_NS do not work. This project restores those capabilities **at runtime** through a KernelSU module (LKM), without flashing partitions or modifying system partition files.

- **Supported kernels (must match exactly)**:
  - `6.18.21-android17-5-g284297031c53-abogki553682993-4k` (formal on-device verification baseline)
  - `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k` (whitelisted target)
- **`g1d099` prerequisite**: `antibrick/modules/userns/etc/preflight.conf` ships a BTF digest only for `g284`. On `g1d099`, first run `sha256sum /sys/kernel/btf/vmlinux` on the device and record it as `btf_sha256.6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k=<digest>` in that file; until then Gate 2 fails closed by design and refuses to install/load.

| Order | Enhanced-tier payload (5-piece set) | Purpose | Notes |
|---|---|---|---|
| 1 | `droidspaces-ns-o1-fuse-pidref-v35-current.ko` | USER_NS / PID / IPC namespace core + `rstat` NULL guard + `PIDFD_GET_USER_NAMESPACE` | `activate=0` hook-free preflight/standby; `activate=1` active and pinned until reboot |
| 2 | `ds_xt_addrtype-kallrecon-g284-diag.ko` | Docker legacy `addrtype` | |
| 3 | `ds_ip6table_nat.ko` | IPv6 NAT (`--net=nat`) | |
| 4 | `ds_devtmpfs.ko` | devtmpfs / hardware passthrough | `rmmod` ineffective after load |
| 5 | `ds_macvlan.ko` | macvlan (`--net=macvlan`) | |

The stable tier uses a 4-piece set: `droid_lkm.ko` + `ds_devtmpfs.ko` + `ds_ip6table_nat.ko` + `ds_macvlan.ko`. All payloads are byte-for-byte SHA-256 verified via `kernel/SHA256SUMS` at install time and before every load.

## 2. Tier Comparison

| Item | Stable `xring_o1_droidspaces` (`stable-nouserns-v1.2.9`) | Enhanced `xring_o1_droidspaces_userns` (`v1.3.2-antibrick`) |
|---|---|---|
| Positioning | No USER_NS, 15 kernel hooks, auto-load at boot — stability first | Full USER_NS / PID / IPC; stock-`boot` Droidspaces v7.6.0 **36/36 pass** (incl. `idmapped_binds`) |
| Payloads | 4-piece set (`droid_lkm` + 3 helpers) | 5-piece set (`droidspaces_ns` + 4 helpers) |
| `rstat` guard | No USER_NS boundary, no LKM hook | LKM-layer interception and counting, no cold reset (`patches/0005`) |
| systemd 259 `233/RUNTIME_DIRECTORY` | Bundled `bin/ds-fix-container-systemd` one-shot fix / reversible | Kernel-level `PIDFD_GET_USER_NAMESPACE` fix (`patches/0006`); helper retained for fallback and `--revert` |
| Activation | `service.sh` auto-loads after `boot_completed` (no `action.sh`) | Default `mode=l0` preflight only; optional `mode=standby` keeps the hook-free payload for in-place promotion; explicit activation via "Run" / `action.sh` |
| Mutual exclusion | `ds-preflight` Gate 7 bidirectional; the two tiers cannot coexist | Same |

**Recommendation**: No `bwrap` / USER_NS needed and prefer the minimal 15-hook surface with boot-time auto-load → stable tier; real USER_NS, `bwrap`, and stock Ubuntu 26.04 out of the box → enhanced tier.

**Droidspaces `v7.6.0` compatibility**: Privileged containers (`unprivileged=0`) work cleanly on the **stable tier** with minimal kernel hooks; for `v7.6.0` unprivileged / `USER_NS` containers, `bwrap`, or native systemd 259 `PIDFD_GET_USER_NAMESPACE` support, use the **enhanced tier**. For `233/RUNTIME_DIRECTORY` in systemd 259 containers, the enhanced tier fixes it in-kernel while the stable tier ships `bin/ds-fix-container-systemd`.

## 3. Antibrick Architecture & Key Fixes

**Dual-level protection**:

1. **8 `ds-preflight` gates** (C sources in `antibrick/ds-preflight/`): kernel release / vermagic / import-symbol prototypes / BTF / SELinux / `panic_on_warn` / `panic_on_oops` / payload SHA-256 and space / single-backend mutual exclusion. Any failure **aborts without loading any kernel module**. The stable installer intentionally skips Gate 7 at install time (nothing is loaded, so over-the-top upgrades work); the boot-time load still enforces it.
2. **`ds-guard` fuse sentinel**: `post-fs-data.sh` runs **zero `insmod`** and only checks whether the previous boot armed without confirmation; on anomaly it writes `disable` to trip the breaker and prevent a second brick. `ds-guard reset` recovers.
3. **Tri-state `action.sh`**: inactive → activate; active → status only, never reload; tripped → report cause and recovery commands only. Zero `reboot` in every script, enforced by packager and unit-test assertions.
4. **6-gate fail-closed `ftun.ko` guard (`bin/ds-ftun-guard`)**: Xiaomi's stock `ftun.ko` (`tcp-ulp-ftun`) has a per-netns global `ftun_statistics` `__percpu` UAF / double-free kernel panic whenever dynamic `net_namespace` instances are destroyed — and once any dynamic `net_namespace` exists since boot, unloading `ftun` is itself unsafe. Both tiers bundle the idempotent 6-gate `bin/ds-ftun-guard` (verifying `/proc/modules`, `refcnt=0` & empty holders, unique `init_net`, `slabinfo net_namespace` 0/0, all 7 `ftun_stat` counters == 0, and zero running containers; refuses to unload if any gate fails). It runs non-fatally in `post-fs-data.sh` (permanent KernelSU) and synchronously at the start of `service.sh` (locked-BL temp-root, before LKM loading or container start), logging to `/data/adb/xring-o1-ds-lkm/ftun-guard.log`, and is 100% idempotent alongside `u2604_mali_host` or `xring_o1_ftun_fix`.

Key kernel fixes (`patches/0001`–`0007`, applying cleanly with `-p1 -F0`; the `patches/optional/` T54 reference patches are built into the main source as default-off opt-ins since `v1.3.2`, see [`patches/optional/README.md`](patches/optional/README.md)): `0001` dual-backend mutual exclusion; `0002` userns exit guard and IPC assertion; `0003` manual load script fix; **`0004` kCFI typeid-aware 16-byte `adrp` stub**; **`0005` `css_rstat_flush` / `css_rstat_updated` NULL guard**; **`0006` `ds_pidfd_ioctl()` passes `PIDFD_GET_USER_NAMESPACE`**; **`0007` opt-in `idmapped_binds` (`MOUNT_ATTR_IDMAP` / `mnt_idmap`)**.

**v1.3.2-antibrick highlights**: integrates the verified **T54-1** (child-userns `FUSE_PASSTHROUGH` opt-in, `ds_fuse_child_passthrough`) and **T54-3** (child-userns native overlayfs `userxattr`-only opt-in, `ds_userns_overlayfs`) directly into `src/Droidspaces-LKM/` (`--fuzz=0`). Both module parameters are read-only bools (`0444`) defaulting to `false`/`0`: default activation keeps `ds_userns_idmap_binds=1`, `ds_fuse_child_passthrough=0` and `ds_userns_overlayfs=0`, matching `v1.3.1` behavior with zero runtime overhead when disabled. `bin/ds-userns-on` adds explicit opt-in via `--fuse-passthrough` / `--overlayfs` or `DS_FUSE_PASSTHROUGH=1` / `DS_USERNS_OVERLAYFS=1` (under `mode=standby` the hook-free resident payload is unloaded and reloaded with `activate=1`); strict kCFI adds no new opt-outs, the new `ovl_free_fs` / `ovl_xattr_handlers` imports reconcile against g284 BTF with 0 drift, and all offline gates and unit tests pass.

**v1.3.1-antibrick highlights**: fixes P0/P1/P2 kernel audit findings on top of `v1.3.0` — `live-idmap-binds.c` acquires `namespace_sem` + `mount_lock` write locks with `MNT_LOCK_*` and non-`nop_mnt_idmap` guards (eliminating concurrent race, refcount leak, and RCU UAF); `live-fuse-request.c` uses `kzalloc` for `struct fuse_backing`; `port618/hooks.c` separates `prepare_trampolines()` rollback counters; T54 optional `FUSE_PASSTHROUGH` and `overlayfs` patches rebased cleanly (default off, 0 fuzz / 0 offset, post-mount invariant failure returns `-EPERM` directly for clean teardown).

**v1.3.0-antibrick highlights**: achieved Droidspaces `v7.6.0` **36/36 pass** (including `idmapped_binds`) on stock `boot` (`g284`); **100% strict kCFI** (all 4 `DS_KCFI_OPT_OUT` TU opt-outs removed); **HooKern v2**; **3 QEMU KASAN/lockdep fixes**; optional companion module **`ds_br_netfilter.ko`** open-sourced under `src/jinghu-optional-adaptation/br-netfilter/` (not loaded by default).

**v1.2.9 (T55) boot-path hardening**: `activate` is now a `0600` root-only custom `module_param_cb` (`standby | active | failed`); with `mode=standby` the boot-time L0 preflight keeps the hook-free payload resident so tapping "Run" writes `1` and promotes it to L1 in place (no second 15 s `KallRecon` scan; kernel refusal / legacy / `failed` falls back to traditional `insmod activate=1`); the 120-word trampoline pre-write moves before `stop_machine`; the 8-byte `fini_seq_pidns` codegen audit keeps its kprobe.

**GKI 6.18 offline anti-brick gate** (`scripts/`):

- `scripts/verify-ko-gki618.sh <module.ko>... [--symvers FILE]` runs:
  1. existing `antibrick/tools/audit-kcfi.py` (function alignment / typeid audit);
  2. vendored (MIT) `UniOHOS/gki-sdk` `gki-kcfi-ko-gate`: `.gnu.linkonce.this_module == 0x680`, zero ARM64 GOT relocations (`311/312` etc.), zero weak undefined symbols, optional `--vmlinux` typeid cross-check;
  3. `gki-extmodversions-gate.py`: Linux 6.18 `EXTENDED_MODVERSIONS` (`__version_ext_crcs` / `__version_ext_names`) structure check plus optional `Module.symvers` zero-CRC-drift check via `_elfmod.py`;
  4. optional `--abi-gate`: full ABI / unresolved-import regression via `gki-abi-gate`.
- All 6 current modules (`droidspaces_ns.ko`, `droid_lkm.ko`, `ds_devtmpfs.ko`, `ds_ip6table_nat.ko`, `ds_macvlan.ko`, `ds_xt_addrtype.ko`) pass the structural/GOT/EXTENDED_MODVERSIONS gates. `scripts/tests/test-verify-ko-gki618.sh` covers positive and negative (GOT, size, CRC, weak symbol) cases.

## 4. Install, Activate & Troubleshoot

### 4.1 Install and activate

1. Ensure KernelSU is ready and `uname -r` exactly matches a Section 1 kernel string.
2. If the other tier is installed, **disable/uninstall it first** (single-backend rule; stable over-the-top upgrades can install directly and are checked by Gate 7 at boot).
3. KernelSU manager → "Modules" → "Install from storage": enhanced `xring-o1-droidspaces-userns-v35-v1.3.2-antibrick.zip` (the sole package published in this Release); stable remains at `v1.2.9`. The installer only verifies and **never loads a module**.
4. **Reboot once** as required by KernelSU (initiated by KernelSU, not by any module script).
5. **Activate enhanced tier**: tap "Run" in the manager (or `sh $M/action.sh` / `sh $M/bin/ds-userns-on`, `M=/data/adb/modules/xring_o1_droidspaces_userns`). The stable tier auto-loads at boot with no manual activation. Optional: run `printf 'standby\n' > $M/mode` after installing so the boot-time L0 preflight keeps the hook-free payload resident and "Run" promotes it in place to L1 (default remains `mode=l0`).
   - **Explicit T54-1/T54-3 opt-in (default off)**: `sh $M/bin/ds-userns-on --fuse-passthrough` (`ds_fuse_child_passthrough=1`), `sh $M/bin/ds-userns-on --overlayfs` (`ds_userns_overlayfs=1`), or `DS_FUSE_PASSTHROUGH=1 DS_USERNS_OVERLAYFS=1 sh $M/bin/ds-userns-on`. With no flags/options, activation keeps `ds_userns_idmap_binds=1` and both T54 parameters at `0`. All three `0444` parameters are readable under `/sys/module/droidspaces_ns/parameters/`.

```sh
su
M=/data/adb/modules/xring_o1_droidspaces_userns
sh $M/action.sh            # tri-state entry
sh $M/bin/ds-userns-on     # activate only
sh $M/bin/ds-userns-on --fuse-passthrough  # optional: T54-1 FUSE passthrough
sh $M/bin/ds-userns-on --overlayfs         # optional: T54-3 userxattr-only overlayfs
sh $M/bin/ds-guard status  # sentinel / breaker / module residency
sh $M/bin/ds-guard reset   # recover after a breaker trip
dmesg | grep 'rstat guard' # verify rstat interception counter
```

### 4.2 Troubleshooting

- **Anland desktop**: you must use the **`5.19` compatibility build `anland-consumer-compat-5.19.apk`** from [`collegeming/xring-o3-droidspaces-package` Releases](https://github.com/collegeming/xring-o3-droidspaces-package/releases); other versions cannot launch the desktop directly (and may trigger `stride=0` on `xring_gralloc`).
- **Forensics**: after a cold reset read `/data/vendor/diag/last_kmsg`, and inspect `dmesg`, `rstat guard` counters, and `ds-guard breaker.log`.
- **Old container `233/RUNTIME_DIRECTORY`**: fixed natively in `v1.2.6+`; containers previously patched can run `bin/ds-fix-container-systemd <container> --revert`. The stable tier can still fix with `bin/ds-fix-container-systemd <container>`.
- **Landscape desktop**: `settings put system accelerometer_rotation 0` + `settings put system user_rotation 1` (3200×2136 landscape stride meets Panfrost 64-byte alignment).
- **Uninstall**: remove the module in KernelSU; `uninstall.sh` cleans sentinel directories. Loaded kernel code stays resident until the next boot; the script never attempts `rmmod`.
- **3 LKM architecture limits (not bugs; need a directly flashed kernel)**: `tmpfs` xattr/ACL (`CONFIG_TMPFS_XATTR`/`POSIX_ACL`), `MEMCG_SWAP`, `nf_tables` (`ds_br_netfilter.ko` is now open-sourced as an optional companion module under `src/jinghu-optional-adaptation/br-netfilter/`). Also: the host `adb shell` domain cannot create user namespaces due to SELinux (containers are unaffected); after load, `droidspaces_ns` and `ds_devtmpfs` cannot be `rmmod`'d; the `rstat` guard intercepts and counts rather than cures — an upstream kernel fix is still required.

## 5. Artifacts, Build & Tests

Prebuilt `.zip` / `.ko` files **never enter git**; they are published on GitHub Releases. The `v1.3.2-antibrick` Release publishes **only** the main enhanced package:

| Asset | SHA-256 |
|---|---|
| `xring-o1-droidspaces-userns-v35-v1.3.2-antibrick.zip` | `63c84bc1fbf3f0c892fe15e07ce9ea14153809cecb66c46e0d29087981873e2d` |

- **Source & build**: full `GPL-2.0` source tree under `src/` (`Droidspaces-LKM/`, `droid_lkm/`, `jinghu-*`, `build-inputs/`, `tools/`). Build commands and ABI / kCFI / BTF / path-leak verification are in [`docs/BUILD-FROM-SOURCE.md`](docs/BUILD-FROM-SOURCE.md).
- **Test gates**: `test-preflight.sh` **87/87**; `test-antibrick.sh` full payload+ZIP mode **438 passed / 7 skipped / 0 failed** (SKIPs are 4 legacy Release archives plus 3 external pristine-LKM tree replay checks that are absent in this staging tree); `scripts/tests/test-verify-ko-gki618.sh` **16 passed / 0 skipped / 0 failed** with the 6 real `.ko` smoke copies staged (15 passed / 1 skipped / 0 failed without them); `test-t53-btf-engine.sh` **22 passed / 1 skipped / 0 failed**; `test-strip-ko.sh` **15/15**; `test-audit-ko-relocs.sh` **13/13**; plus all 6 modules passing `verify-ko-gki618.sh` **6/6**.

## 6. Acknowledgements

**Co-authors**: **[PECABOO](https://github.com/PECABOO)** (antibrick architecture, 6.18 kCFI 16B `adrp` stub, `css_rstat_flush` guard, `PIDFD_GET_USER_NAMESPACE` fix, and on-device verification) and **[@ayyy7128](https://github.com/ayyy7128)** (XRING O1 6.18 `USER_NS` v35 LKM port and original build baseline).

**Upstream and ecosystem references (full license matrix in [`THIRD-PARTY-LICENSES.md`](THIRD-PARTY-LICENSES.md) / [`LICENSES.md`](LICENSES.md))**:

- [Shikochin/Droidspaces-LKM](https://github.com/Shikochin/Droidspaces-LKM) (GPL-2.0, baseline `8c14b35c`) — upstream `droidspaces_ns` implementation
- [Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony) (GPL-2.0, `7af2f616`) plus `HooKern`, `KallRecon`, `KernCall`, `Type_info`, `KMSDK` — `droid_lkm` and hooking foundation
- [misaka5202/droidspaces-lkm](https://github.com/misaka5202/droidspaces-lkm) — multi-KMI and minimal-intrusion community reference
- [ravindu644/Droidspaces-OSS](https://github.com/ravindu644/Droidspaces-OSS) (GPL-3.0) — open-source Droidspaces runtime
- [tiann/KernelSU](https://github.com/tiann/KernelSU) (GPL-3.0) — KernelSU LKM solution
- [UniOHOS/gki-sdk](https://github.com/UniOHOS/gki-sdk) (**MIT**, `084f767e`) — offline GKI 6.18 ELF / kCFI / GOT / `EXTENDED_MODVERSIONS` / CRC gates (`scripts/gki-sdk/` preserves the upstream `LICENSE` and copyright notices)
- [Hi-Jiajun/xiaomi-dijun-devicetree](https://github.com/Hi-Jiajun/xiaomi-dijun-devicetree) (GPL-2.0) — XRING O1 hardware and device-tree reference
- [cyanmint/lkm4ctr](https://github.com/cyanmint/lkm4ctr), [Dere3046/KallRecon](https://github.com/Dere3046/KallRecon), [SuperTurtleDev/anland](https://github.com/SuperTurtleDev/anland) (GPL-3.0), [collegeming/xring-o3-droidspaces-package](https://github.com/collegeming/xring-o3-droidspaces-package), [PECABOO/Droidspaces-Xring-O1](https://github.com/PECABOO/Droidspaces-Xring-O1) — ecosystem references and companion tooling
- Linux Kernel / Android 17 GKI `6.18.21` (GPL-2.0-only) — kernel headers, reference configs, and companion driver sources

## 7. Layout & License

```text
.
├── README.md / README.en.md        # Simplified Chinese default / English edition
├── LICENSE                         # full GPL-2.0 text
├── LICENSES.md                     # per-directory license & attribution matrix
├── THIRD-PARTY-LICENSES.md         # third-party licenses and complete upstream credits
├── SOURCE-PROVENANCE.md            # source lineage
├── patches/                        # 0001–0007 upstream feedback patches + optional/ (T54 reference patches; built-in default-off opt-ins since v1.3.2)
├── scripts/                        # verify-ko-gki618.sh, EXTENDED_MODVERSIONS gate, gki-sdk/(MIT), tests/
├── antibrick/                      # ds-preflight(C), KernelSU module scripts/WebUI, packager, tests
├── src/                            # full GPL-2.0 kernel-module sources and reproducible builders
└── docs/                           # BUILD-FROM-SOURCE.md, CHANGELOG.md, release notes
```

Released under **GPL-2.0**; see [`LICENSE`](LICENSE). `src/droid_lkm/webui/` and `scripts/gki-sdk/` are MIT-licensed. See [`THIRD-PARTY-LICENSES.md`](THIRD-PARTY-LICENSES.md), [`LICENSES.md`](LICENSES.md), and [`SOURCE-PROVENANCE.md`](SOURCE-PROVENANCE.md) for third-party attribution and GPL-3.0 standalone-tool notes.
