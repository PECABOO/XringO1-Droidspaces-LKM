# Third-Party Licenses & Upstream Credits / 第三方许可证与上游归属

**Project**: XringO1-Droidspaces-LKM (`GPL-2.0`) — co-authors **PECABOO** & **@ayyy7128**

This file records all third-party components, vendored files, and upstream references.
The project as a whole is released under GPL-2.0 ([`LICENSE`](LICENSE)); the components
below retain their own licenses. Per-directory mapping is in [`LICENSES.md`](LICENSES.md);
source lineage is in [`SOURCE-PROVENANCE.md`](SOURCE-PROVENANCE.md).

---

## 1. Vendored MIT Component — PaeoniaOS/gki-sdk (formerly UniOHOS/gki-sdk)

- **Upstream**: <https://github.com/PaeoniaOS/gki-sdk> (migrated from <https://github.com/UniOHOS/gki-sdk>)
- **Pinned commit**: `084f767eecdd876c3140e7596518bd19b4844c1e`
- **License**: MIT (`Copyright (c) 2026 UniOHOS Contributors`)
- **Vendored location**: `scripts/gki-sdk/`
  - `_elfmod.py` — ELF64 `.ko` parser with classic `__versions` and Linux 6.18
    `EXTENDED_MODVERSIONS` (`__version_ext_crcs` / `__version_ext_names`) support
  - `kcfi-ko-gate.py` — `.gnu.linkonce.this_module == 0x680`, zero ARM64 GOT
    relocations (`311/312` and related), zero weak undefined symbols, optional KCFI typeid check
  - `abi-gate.py` — offline kernel/module symbol CRC and unresolved-import gate
  - `LICENSE` — upstream MIT license text (verbatim)
  - `UPSTREAM.md` — provenance and offline security-audit notes
- **Use**: `_elfmod.py` and the gates are driven by `scripts/verify-ko-gki618.sh`
  and `scripts/gki-extmodversions-gate.py` for offline GKI 6.18 anti-brick checks.
  The vendored Python files are pure standard-library, zero-network, read-only
  on inputs, and write only explicitly requested `--json` / `--out` report paths.

```text
MIT License

Copyright (c) 2026 UniOHOS Contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

---

## 2. Component & Upstream Matrix

| Component / Reference | Upstream | License | Relationship / Notes |
|---|---|---|---|
| `droidspaces_ns` source (`src/Droidspaces-LKM/`) | [Shikochin/Droidspaces-LKM](https://github.com/Shikochin/Droidspaces-LKM) @ `8c14b35c` | `GPL-2.0` | Derived kernel module source (USER_NS / PID / IPC / mount / FUSE / nsfs); modified by `@ayyy7128` for GKI 6.18.21 and by PECABOO (`patches/0001`–`0006`, selective kCFI opt-out) |
| `vendor/kallrecon/` | [Dere3046/KallRecon](https://github.com/Dere3046/KallRecon) @ `b258fb67` | `GPL-2.0` | Embedded symbol resolver snapshot |
| `droid_lkm` source (`src/droid_lkm/`) | [Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony) @ `7af2f616` | `GPL-2.0` | Derived stable-tier kernel module source; GKI 6.18.21 port by `@ayyy7128` |
| `deps/HooKern`, `deps/KallRecon`, `deps/KernCall`, `deps/Type_info`, `.sdk/` | [Dere3046](https://github.com/Dere3046) (HooKern / KallRecon / KernCall / Type_info / KMSDK) | `GPL-2.0` (`SPDX: GPL-2.0-only`) | Vendored helper libraries and KMSDK build helpers; prebuilt `replace-ollvm-sym` ELF excluded, C source retained |
| `src/droid_lkm/webui/` | [Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony) | `MIT` | Standalone React / Vite / MDUI userspace frontend source |
| Companion modules (`src/jinghu-optional-adaptation/`) | Linux Kernel 6.18.21 + `@ayyy7128` | `GPL-2.0` | `ds_devtmpfs.ko`, `ds_ip6table_nat.ko`, `ds_macvlan.ko`, `ds_xt_addrtype.ko` source and VM fixtures |
| Linux Kernel / Android 17 GKI `6.18.21` | Linux kernel + Android GKI | `GPL-2.0-only` | Kernel headers, reference `.config` / `Module.symvers` / import list, companion driver origins |
| `scripts/audit-ko-relocs.sh`, `scripts/strip-ko.sh` | [Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony) (misc / PR #27) | `GPL-2.0-only` | Direct-branch-to-OBJECT relocation auditor and DWARF-only `.ko` strip tool, adapted for versioned `llvm-readelf-*` / `llvm-strip-*` |
| `scripts/btf-ota-audit.py`, `scripts/multi-btf-manifest.py`, `scripts/multi-btf-dispatcher.sh`, `scripts/tests/test-t53-btf-engine.sh` | XringO1-Droidspaces-LKM (Track E / T53) | `LicenseRef-MITNC-1.0` | BTF-driven cross-OTA layout/signature auditor, multi-BTF manifest/packer, fail-closed dispatcher, and test suite |
| `scripts/gki-sdk/` | [PaeoniaOS/gki-sdk](https://github.com/PaeoniaOS/gki-sdk) @ `084f767e` (formerly `UniOHOS/gki-sdk`) | `MIT` | Vendored minimal offline ELF / kCFI / GOT / CRC gates; upstream `LICENSE` preserved |
| [ravindu644/Droidspaces-OSS](https://github.com/ravindu644/Droidspaces-OSS) | ravindu644 | `GPL-3.0` | Separate open-source Droidspaces runtime; ecosystem reference, not linked into kernel modules |
| [tiann/KernelSU](https://github.com/tiann/KernelSU) | tiann | `GPL-3.0` | Separate KernelSU root/LKM framework; module scripts target its module interface |
| [Hi-Jiajun/xiaomi-dijun-devicetree](https://github.com/Hi-Jiajun/xiaomi-dijun-devicetree) | Hi-Jiajun | `GPL-2.0` | XRING O1 hardware / device-tree reference cited for hardware context |
| [misaka5202/droidspaces-lkm](https://github.com/misaka5202/droidspaces-lkm) | misaka5202 | No explicit license file at inspected HEAD | Community multi-KMI / minimal-intrusion reference; no source copied |
| [cyanmint/lkm4ctr](https://github.com/cyanmint/lkm4ctr) | cyanmint | Upstream-declared (see upstream repo) | Early LKM container-capability reference; no source copied |
| [Dere3046/KallRecon](https://github.com/Dere3046/KallRecon) | Dere3046 | `GPL-2.0` | Upstream project for vendored KallRecon snapshots |
| [SuperTurtleDev/anland](https://github.com/SuperTurtleDev/anland) | SuperTurtleDev | `GPL-3.0` | Separate Android-side Linux container frontend (Anland); ecosystem reference |
| [collegeming/xring-o3-droidspaces-package](https://github.com/collegeming/xring-o3-droidspaces-package) | collegeming | Upstream-declared (see upstream repo) | Provides the `anland-consumer-compat-5.19.apk` compatibility build and XRING GPU stack reference; separate project |
| [PECABOO/Droidspaces-Xring-O1](https://github.com/PECABOO/Droidspaces-Xring-O1) | PECABOO | `GPL-2.0` | Sister project for the directly flashed kernel |

---

## 3. License Compatibility Notes

- Kernel module sources in `src/`, `patches/`, and `antibrick/` are **GPL-2.0**,
  consistent with the Linux kernel and the GPL-2.0 upstream LKM baselines.
- MIT-licensed components (`scripts/gki-sdk/`, `src/droid_lkm/webui/`) are
  permissively licensed and compatible with distribution alongside GPL-2.0
  code; their original copyright and license notices are retained.
- `ravindu644/Droidspaces-OSS`, `tiann/KernelSU`, and `SuperTurtleDev/anland`
  are **GPL-3.0** standalone projects. They are referenced as separate runtime,
  root-framework, and frontend ecosystems; no GPL-3.0 code is copied or linked
  into this repository's GPL-2.0 kernel modules or scripts.
- `Hi-Jiajun/xiaomi-dijun-devicetree` is cited as a GPL-2.0 hardware/device-tree
  reference only.

## 4. Full License Texts

- Project GPL-2.0: [`LICENSE`](LICENSE)
- Vendored MIT (PaeoniaOS/gki-sdk, formerly UniOHOS/gki-sdk): [`scripts/gki-sdk/LICENSE`](scripts/gki-sdk/LICENSE)
  (also reproduced in Section 1 above)
- Upstream kernel-module components: per-directory `LICENSE` files under
  `src/Droidspaces-LKM/LICENSE`, `src/Droidspaces-LKM/vendor/kallrecon/LICENSE`,
  `src/droid_lkm/LICENSE`, and each vendored dependency directory.
