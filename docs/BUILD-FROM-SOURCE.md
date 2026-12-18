# 从源码构建与验证指南 / Build & Verification Guide

**[English Version](#english-version)**

---

## 中文指南

### 1. 环境准备

构建 GKI `6.18.21` 外部内核模块（`arm64`）需要以下工具与输入：

1. **宿主机工具**：
   - `clang` / `ld.lld` / `llvm-ar` / `llvm-nm` / `llvm-objcopy` / `llvm-objdump`（已实测 **Clang/LLVM 20.1.2** 与 **Clang/LLVM 21.1.8**）
   - `make`、`gcc`、`bash`、`rsync`、`python3`
   - `aarch64-linux-gnu-readelf`、`aarch64-linux-gnu-objdump`、`aarch64-linux-gnu-as`（`antibrick/tools/audit-kcfi.py` 与 `scripts/tests/test-verify-ko-gki618.sh` 依赖）
   - 可选：`pahole`（用于本地生成 `.btf` 并与设备 `/sys/kernel/btf/vmlinux` 比对）、`shellcheck`（脚本静态检查）
2. **已准备的 Android 17 GKI `6.18.21` 内核树**：
   - `KERNEL_SOURCE`：对应 `6.18.21` 内核源码树
   - `KERNEL_BUILD`：已执行 `prepare` 的输出目录，需包含：
     - `include/config/kernel.release`（内容为 `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`）
     - `Module.symvers`（需与 `src/build-inputs/g1d099.Module.symvers` 一致）
     - `.config`（参考基准为 `src/build-inputs/g1d099.config`）
     - 可选：`scripts/gendwarfksyms/gendwarfksyms`（若位于其他路径可通过 `DS_GENDWARFKSYMS` 指定）

---

### 2. 构建增强档核心模块 `droidspaces_ns.ko`

在仓库根目录执行（请使用**空输出目录**，不要指向内核源码或构建树内部）：

```bash
OUT_USERNS=/tmp/ds-build-userns
rm -rf "$OUT_USERNS"

bash src/tools/build-userns-618.sh \
  /path/to/kernel-src \
  /path/to/kernel-build \
  "$OUT_USERNS"
```

常用环境变量：
- `DS_LLVM_SUFFIX`：显式指定 LLVM 后缀（如 `-20`、`-21` 或空字符串 `""`）；未设置时脚本自动按 `-21` → `-20` → 默认顺序探测。
- `DS_GENDWARFKSYMS`：显式指定 `gendwarfksyms` 主机工具路径（未设置时自动检查 `$KERNEL_BUILD/scripts/gendwarfksyms/gendwarfksyms`）。
- `DS_STRICT_CONFIG=1`：强制要求 `KERNEL_BUILD/.config` 与冻结的 `clang-20` 参考配置逐字节一致（若使用 `clang-21` 准备内核树，编译器探测字段会更新，默认仅打印警告并继续）。
- `DS_BUILD_JOBS`：并行编译线程数（默认 `8`）。

脚本内置了 `-ffile-prefix-map`，会把仓库路径、内核源码/构建路径以及输出目录重映射为 `/ds-v35-build*`，确保生成的 `droidspaces_ns.ko` 不包含任何宿主机绝对路径。

---

### 3. 构建稳定档 `droid_lkm.ko` 与伴随模块

`src/tools/build-stable-618.sh` 可在不修改 `src/` 源码树的前提下，在指定输出目录中完成 `droid_lkm.ko` 与 4 个伴随模块的构建：

```bash
OUT_STABLE=/tmp/ds-build-stable
rm -rf "$OUT_STABLE"

# 构建全部（droid_lkm + devtmpfs + ipv6-nat + macvlan + xt-addrtype）
bash src/tools/build-stable-618.sh \
  /path/to/kernel-src \
  /path/to/kernel-build \
  "$OUT_STABLE" \
  all

# 或单独构建指定模块：droid_lkm | devtmpfs | ipv6-nat | macvlan | xt-addrtype
```

---

### 4. 编译后 ABI / kCFI / 隐私 / 防砖测试验证

#### 4.1 kCFI 与符号导入检查（`audit-kcfi.py`）

```bash
python3 antibrick/tools/audit-kcfi.py "$OUT_USERNS/droidspaces_ns.ko"
```

统一离线 GKI 6.18 门禁（推荐；同时运行 `audit-kcfi.py`、内置 `gki-kcfi-ko-gate` 的 `.this_module=0x680` / 零 GOT `311/312` 检查与 `EXTENDED_MODVERSIONS` / CRC 检查）：

```bash
bash scripts/verify-ko-gki618.sh \
  --symvers src/build-inputs/g1d099.Module.symvers \
  "$OUT_USERNS/droidspaces_ns.ko"
# 6 个模块可一次传入；--json-dir DIR 可输出结构化报告
# 可选 --vmlinux <vmlinux> 交叉核验 __kcfi_typeid_*；--abi-gate 运行完整 gki-abi-gate
bash scripts/tests/test-verify-ko-gki618.sh
```

验证输出应包含：
- `vermagic` 为 `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k SMP preempt mod_unload modversions aarch64`（若针对 `g1d099` 树构建）
- 全部 kCFI typeid 检查通过（无未对齐 / 被破坏的邻接函数 typeid）
- 检查导入符号清单 `$OUT_USERNS/imports.txt`，确认无预期之外的未导出符号。

#### 4.2 宿主机路径零泄漏检查（`strings`）

```bash
strings "$OUT_USERNS/droidspaces_ns.ko" | grep -E '/home/|/mnt/|C:\\' || echo "0 host path leaks"
```

#### 4.3 可选 BTF 结构与函数原型核对（需安装 `pahole`）

从目标设备提取只读 `/sys/kernel/btf/vmlinux`（例如保存为 `/tmp/device-vmlinux.btf`）后执行：

```bash
pahole --btf_encode_detached="$OUT_USERNS/module.btf" "$OUT_USERNS/droidspaces_ns.ko"
python3 src/Droidspaces-LKM/scripts/abi/compare-btf.py \
  "$OUT_USERNS/module.btf" /tmp/device-vmlinux.btf
python3 src/jinghu-optional-adaptation/audit-live-mount618.py \
  "$OUT_USERNS/module.btf" /tmp/device-vmlinux.btf --output "$OUT_USERNS/hooks.json"
```

#### 4.4 防砖预检与脚本单测

```bash
# 1. 编译主机端 ds-preflight 测试二进制并运行 C 预检单测（期望 80/80 PASS）
make -C antibrick/ds-preflight host
bash antibrick/ds-preflight/tests/test-preflight.sh

# 2. 运行防砖全流程离线仿真单测
bash antibrick/test-antibrick.sh
```

---

<a id="english-version"></a>
## English Guide

### 1. Prerequisites

Building the out-of-tree `arm64` kernel modules for GKI `6.18.21` requires:

1. **Host Toolchain & Utilities**:
   - `clang`, `ld.lld`, `llvm-ar`, `llvm-nm`, `llvm-objcopy`, `llvm-objdump` (tested with **Clang/LLVM 20.1.2** and **21.1.8**)
   - `make`, `gcc`, `bash`, `rsync`, `python3`
   - `aarch64-linux-gnu-readelf`, `aarch64-linux-gnu-objdump`, `aarch64-linux-gnu-as` (required by `antibrick/tools/audit-kcfi.py` and `scripts/tests/test-verify-ko-gki618.sh`)
   - Optional: `pahole` (for local BTF comparison against device `/sys/kernel/btf/vmlinux`), `shellcheck`
2. **Prepared Android 17 GKI `6.18.21` Kernel Tree**:
   - `KERNEL_SOURCE`: `6.18.21` kernel source tree
   - `KERNEL_BUILD`: prepared kernel output directory containing:
     - `include/config/kernel.release` (`6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`)
     - `Module.symvers` (matching `src/build-inputs/g1d099.Module.symvers`)
     - `.config` (reference baseline: `src/build-inputs/g1d099.config`)
     - Optional: `scripts/gendwarfksyms/gendwarfksyms` (or set `DS_GENDWARFKSYMS`)

---

### 2. Building `droidspaces_ns.ko` (Enhanced Tier)

Run from the repository root using an **empty output directory** outside the kernel trees:

```bash
OUT_USERNS=/tmp/ds-build-userns
rm -rf "$OUT_USERNS"

bash src/tools/build-userns-618.sh \
  /path/to/kernel-src \
  /path/to/kernel-build \
  "$OUT_USERNS"
```

Environment options:
- `DS_LLVM_SUFFIX`: explicit LLVM suffix (e.g., `-20`, `-21`, or `""`); auto-detected (`-21` -> `-20` -> unversioned) when unset.
- `DS_GENDWARFKSYMS`: path to `gendwarfksyms` host binary (auto-detected from `$KERNEL_BUILD/scripts/gendwarfksyms/gendwarfksyms` if present).
- `DS_STRICT_CONFIG=1`: enforce byte-identical `.config` against frozen `clang-20` `src/build-inputs/g1d099.config` (by default, compiler-metadata drift under `clang-21` logs a warning and continues while `Module.symvers` and `kernel.release` remain strictly verified).
- `DS_BUILD_JOBS`: parallel make jobs (default `8`).

`-ffile-prefix-map` is baked into `KCFLAGS` and `KAFLAGS`, remapping repository, kernel, and output paths to `/ds-v35-build*` so zero host filesystem paths leak into the `.ko`.

---

### 3. Building `droid_lkm.ko` & Companion Modules

`src/tools/build-stable-618.sh` stages and builds `droid_lkm.ko` and all 4 companion modules (`ds_devtmpfs.ko`, `ds_ip6table_nat.ko`, `ds_macvlan.ko`, `ds_xt_addrtype.ko`) into an isolated output directory without mutating `src/`:

```bash
OUT_STABLE=/tmp/ds-build-stable
rm -rf "$OUT_STABLE"

bash src/tools/build-stable-618.sh \
  /path/to/kernel-src \
  /path/to/kernel-build \
  "$OUT_STABLE" \
  all
```

---

### 4. Post-Build ABI / kCFI / Privacy / Antibrick Verification

1. **kCFI & Import Audit**:
   ```bash
   python3 antibrick/tools/audit-kcfi.py "$OUT_USERNS/droidspaces_ns.ko"

   # Unified offline GKI 6.18 gate (audit-kcfi + gki-kcfi-ko-gate + EXTENDED_MODVERSIONS)
   bash scripts/verify-ko-gki618.sh \
     --symvers src/build-inputs/g1d099.Module.symvers \
     "$OUT_USERNS/droidspaces_ns.ko"
   bash scripts/tests/test-verify-ko-gki618.sh
   ```
2. **Host Path Leak Check**:
   ```bash
   strings "$OUT_USERNS/droidspaces_ns.ko" | grep -E '/home/|/mnt/|C:\\' || echo "0 host path leaks"
   ```
3. **Optional BTF Comparison** (requires `pahole` and a `/sys/kernel/btf/vmlinux` dump from the target device):
   ```bash
   pahole --btf_encode_detached="$OUT_USERNS/module.btf" "$OUT_USERNS/droidspaces_ns.ko"
   python3 src/Droidspaces-LKM/scripts/abi/compare-btf.py \
     "$OUT_USERNS/module.btf" /tmp/device-vmlinux.btf
   python3 src/jinghu-optional-adaptation/audit-live-mount618.py \
     "$OUT_USERNS/module.btf" /tmp/device-vmlinux.btf --output "$OUT_USERNS/hooks.json"
   ```
4. **Antibrick & Preflight Host Tests**:
   ```bash
   make -C antibrick/ds-preflight host
   bash antibrick/ds-preflight/tests/test-preflight.sh
   bash antibrick/test-antibrick.sh
   ```
