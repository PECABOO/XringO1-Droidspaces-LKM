<a id="top"></a>

# 玄戒 O1 Droidspaces 免刷 boot 内核模块（防砖增强档 v1.2.6 / 稳定档 stable-nouserns-v1.2.6）

**[English Version / 跳转英文版](#english)**

**Authors: PECABOO & @ayyy7128**

- **中文目录**
  - [1. 项目简介](#1-项目简介)
  - [2. 核心成果](#2-核心成果)
  - [3. 双档对比](#3-双档对比)
  - [4. 防黑砖安全架构](#4-防黑砖安全架构)
  - [5. 关键技术突破](#5-关键技术突破)
  - [6. 快速安装 / 激活 / 排障](#6-快速安装--激活--排障)
  - [7. 产物与校验](#7-产物与校验)
  - [8. 目录结构](#8-目录结构)
  - [9. 致谢 / Acknowledgements](#9-致谢--acknowledgements)
  - [10. 许可证](#10-许可证)

---

<a id="1-项目简介"></a>
## 1. 项目简介

本仓库收录面向**小米平板 7 Ultra（`jinghu` / 玄戒 O1 SoC）**的 Droidspaces KernelSU 内核模块（LKM）工程：
在**原厂 Android 17 / GKI `6.18.21` 内核**上，**免刷 `boot`、免刷 `init_boot`**（含**锁 BL 临时 root** 方案），
只装一个 KernelSU 模块，即可为 Droidspaces Linux 容器运行环境补齐内核能力，并内置完整的**防黑砖（antibrick）安全框架**。

- 适用内核（原厂 `boot_b`，逐字匹配才可用）：
  - `6.18.21-android17-5-g284297031c53-abogki553682993-4k`
  - `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`
- **`g1d099` 适用前提**：`preflight.conf` 目前只为 `g284` 预置了 BTF 摘要。若你的设备是
  `g1d099`，请先在真机执行 `sha256sum /sys/kernel/btf/vmlinux`，把结果按
  `btf_sha256.6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k=<摘要>` 录入
  `antibrick/modules/userns/etc/preflight.conf` 后再安装，否则 Gate 2 预检会
  **fail closed 拒绝安装/加载**（这是防砖设计的有意行为，不是 bug）。
- 仓库提供两个发布档：
  - **`v1.2.6-antibrick`**：USER_NS 增强档（防砖增强，35/35 全绿 + 内核层原生根治 systemd 259 `233/RUNTIME_DIRECTORY`）；
  - **`stable-nouserns-v1.2.6`**（前序基线 `stable-v1.2.0-antibrick`）：稳定档（零 USER_NS、仅 15 个内核 hook、开机自动加载，内置 `bin/ds-fix-container-systemd` 支持全新 Ubuntu 26.04 容器）。

> [!WARNING]
> 本项目**不修改、不刷写任何分区**，全部脚本**零 `reboot` / `svc power reboot` / `setprop ctl.restart`**。
> 但内核模块加载始终有风险，请先阅读 [第 4 节](#4-防黑砖安全架构) 与 [第 6 节](#6-快速安装--激活--排障)。

> [!IMPORTANT]
> **⚠️ Anland 版本硬性要求（必看）**：配合本模块使用 Anland 桌面时，请务必安装
> **[`collegeming/xring-o3-droidspaces-package` Releases](https://github.com/collegeming/xring-o3-droidspaces-package/releases)**
> 中的 **`5.19` 兼容版（`anland-consumer-compat-5.19.apk`）**，切勿使用其他版本（如原版 5.24 / 5.23 / 6.x），
> **否则会导致 Droidspaces 无法直接启动 Anland 桌面**（原版在 XRING O1 `xring_gralloc` 上还会触发 `stride=0`）。

---

<a id="2-核心成果"></a>
## 2. 核心成果（全部真机实证）

| 成果 | 状态 |
|---|---|
| 原厂 Android 17 / GKI `6.18.21` 内核，免刷 `boot` / `init_boot`，锁 BL 临时 root 可用 | ✅ |
| `droidspaces check` **35/35 = 100%**（USER_NS 增强档 v1.2.6） | ✅ |
| **真 USER_NS**：`unshare -Ur`、`bwrap --unshare-user`、容器内 `systemd`（无 drop-in 零 `233/RUNTIME_DIRECTORY`）全实证 | ✅ |
| **GNOME 50 横屏桌面**（mutter 50.1 / `wayland-0`，3200×2136） | ✅ |
| **Native Gallium Panfrost**（`libgallium-26.3.0` 直驱 kbase，GPU 加速桌面） | ✅ |
| **120 轮压测 0 Oops / 0 CFI failure / 0 冷复位**（cgroup + USER_NS 定向压测 + 30 批容器侧 churn） | ✅ |
| 原厂 `boot_b` 全程未动、`panic_on_oops=1` 未作弊、SHA-256 载荷逐字节校验 | ✅ |

原厂内核未开启 `CONFIG_PID_NS` / `CONFIG_IPC_NS` / `CONFIG_SYSVIPC` / `CONFIG_USER_NS`，`droidspaces check` 中 PID / IPC / USER namespace 三项为 ✗，
容器里 systemd 起不来、Docker / Podman / bwrap 全废。本模块用 5 个 `.ko` 在**运行时**把这些能力补回来
（不改分区、不改系统分区文件）：

| 顺序 | 载荷 | 作用 | 备注 |
|---|---|---|---|
| 1 | `droidspaces-ns-o1-fuse-pidref-v35-current.ko` | USER_NS 核心（PID/IPC/USER ns）+ **`rstat` NULL 防护** + **`v1.2.6` `PIDFD_GET_USER_NAMESPACE`** | `activate=1` 后无法 `rmmod`，只能重启释放 |
| 2 | `ds_xt_addrtype-kallrecon-g284-diag.ko` | Docker legacy `addrtype` | |
| 3 | `ds_ip6table_nat.ko` | IPv6 NAT（`--net=nat` IPv6） | |
| 4 | `ds_devtmpfs.ko` | devtmpfs / 硬件直通模式 | `[permanent]`：载入后 `rmmod` 无效 |
| 5 | `ds_macvlan.ko` | macvlan（`--net=macvlan`） | |

全部 5 个载荷在安装时与每次加载前都做 **SHA-256 逐字节校验**（`kernel/SHA256SUMS` 5/5）。

---

<a id="3-双档对比"></a>
## 3. 双档对比：`v1.2.6-antibrick` vs `stable-nouserns-v1.2.6`

| | 稳定档 `xring_o1_droidspaces`（`stable-nouserns-v1.2.6`） | 防砖增强档 `xring_o1_droidspaces_userns`（`v1.2.6-antibrick`） |
|---|---|---|
| 定位 | 零 USER_NS、仅 15 个内核 hook、开机自动加载，**求稳** | 补齐 USER_NS / PID / IPC，**求全**（35/35）+ **rstat 防护** + **`PIDFD_GET_USER_NAMESPACE`** |
| 载荷 | `droid_lkm` + 3 个辅助 `.ko`（4 件套，与 `v1.2.0` 逐字节一致） | `droidspaces_ns` + 4 个辅助 `.ko`（5 件套） |
| 能力自检 | 34/35（无 USER_NS / `bwrap`） | **35/35 = 100%** |
| 容器桌面 | **可跑 GNOME 50 + Native Panfrost** | **GNOME 50 + Native Panfrost 已真机点亮，systemd 259 免 drop-in 冷启零 `233`** |
| rstat 崩溃 | 无 `USER_NS` 边界，日常稳定；无 LKM 层 rstat hook | **LKM 层拦截 + 计数，不冷复位**（`patches/0005`） |
| 互斥 | `ds-preflight` Gate 7 双向互斥；**两档不可同时启用**（单后端规则） | 同左 |
| 防砖框架 | 同一套哨兵 / 熔断（开机 `service` 阶段自动加载，**无 `action.sh`**，自带 `bin/ds-guard` 与 `bin/ds-fix-container-systemd`） | 同一套哨兵 / 熔断 + 三态 `action.sh`（默认 `mode=l0`，需手动点「运行」激活） |

**选型建议**：不需要 `bwrap`/真 `USER_NS`、偏好最小 hook 面且开机自动就绪 → **`stable-nouserns-v1.2.6` 稳定档**；要真 `USER_NS`、`bwrap` 与官方 26.04 免命令开箱即用 → **`v1.2.6` 增强档**。

---

<a id="4-防黑砖安全架构"></a>
## 4. 防黑砖安全架构

四个层次，环环相扣：

1. **8 道 `ds-preflight` 预检闸门**（C 源码位于 `antibrick/ds-preflight/`）：
   安装时与每次加载前逐项核对内核版本 / vermagic / 导入符号原型 / 载荷 SHA-256 / 双档互斥（Gate 7）等，
   任一不通过**直接中止，绝不加载任何内核模块**，不留半装状态；
2. **`post-fs-data` 零 `insmod` 熔断哨兵**（`bin/ds-guard`）：
   `post-fs-data` 阶段**只做熔断检查，零 `insmod`**：发现"上次开机 arm 后未确认"就先禁用模块；
   默认 `mode=l0` 的 `activate=0` 预检加载并**立即卸载**发生在 **`service` 阶段**
   （`antibrick/modules/userns/service.sh:118–120`，`sys.boot_completed` 之后才执行）；一旦检测到异常，
   下次开机自动禁用自己（熔断），**绝不会二次黑砖**；`ds-guard reset` 可恢复；
3. **`action.sh` 一键激活**（三态入口）：未激活 → 激活；已激活 → 只报状态不重复加载；
   已熔断 → 只报原因与恢复命令，**绝不盲目加载**；
4. **零 `reboot` 铁律**：全部模块脚本零 `reboot` / `svc power reboot` / `setprop ctl.restart`，
   由打包器（`antibrick/package-antibrick.py`）与 `antibrick/test-antibrick.sh` 单测**双重断言**拦截。

---

<a id="5-关键技术突破"></a>
## 5. 关键技术突破

- **`patches/0006`：`ds_pidfd_ioctl()` 放行 `PIDFD_GET_USER_NAMESPACE`（`v1.2.6` 内核层根治 `233/RUNTIME_DIRECTORY`）**：
  原厂 `CONFIG_USER_NS=n` 内核让 `ioctl(pidfd, PIDFD_GET_USER_NAMESPACE)` 返回 `-EOPNOTSUPP`，
  systemd 259 将其翻译为 `-ENOPKG`（不触发 `/proc/<pid>/ns/user` 回退）导致所有含 `RuntimeDirectory=` 等指令的 unit 报 `status=233/RUNTIME_DIRECTORY`。
  `patches/0006` 在 `#ifdef DS_USERNS_LIVE` 下将该 cmd 9 纳入 `ds_pidfd_ioctl()` 拦截集合（分发掩码 `0x19 → 0x99`，仅多 bit 7）
  并为 `get_user_ns()` 增加 NULL 守卫（避免 `to_ns_common(NULL)` 非零偏移 `+0xd8` 击穿保护）；
  真机撤销全部旧 drop-in 冷启实证 `systemctl --failed = 0`、零 `233`、官方上游 rootfs 开箱即用；
  原容器侧工具 `bin/ds-fix-container-systemd` 仍保留作应急回退与旧容器 `--revert` 清理；
- **`patches/0004`：6.18 kCFI typeid 感知 16 字节 `adrp` 桩**：
  根治"容器内进程一访问 `/proc/sys/user/*` 就整机冷复位"的 kCFI typeid 覆盖缺陷——
  20 字节打桩保留被 hook 函数自身的 `-4` typeid，`patch_limit(size) = size - 4`
  保证紧邻符号 typeid 完好，修复后 0 次 CFI 失败；
- **`patches/0005`：`css_rstat_flush` 空指针防护**：
  上游 6.18 `css_rstat_flush` NULL+0x20 Oops → 冷复位的缺陷，在 LKM 层用
  typeid-aware inline hook 增加 `css_rstat_flush` / `css_rstat_updated` 两条入口替换，
  对 NULL css / 已释放 css / 撕裂链做安全拦截（限频告警 + 命中计数，绝不解引用 0x20），
  真机 120+30 轮压测 **0 Oops、0 冷复位**；同时附带上游内核侧根治补丁供评估合入；
- **`ds_userns_free_cgroup_ns()` 释放顺序对齐原生 6.18**：
  先 `ns_tree_remove(ns)` 再 `put_css_set` → `dec_ucounts` → `put_user_ns` → `ns_common_free` → `kfree_rcu`，
  消除并发 nstree 消费者观察到半拆除状态的窗口；
- **横屏 `3200×2136` Panfrost 64B 对齐**：
  3200 × 4 B = 12800 字节，`12800 mod 64 == 0`，横屏 stride 天然满足 Panfrost/kbase 64 字节对齐；
  竖屏（8544 mod 64 = 32）不满足，会报 `MESA: error: WSI pitch not properly aligned`——桌面场景请固定横屏。

---

<a id="6-快速安装--激活--排障"></a>
## 6. 快速安装 / 激活 / 排障

### 6.1 安装

1. 确认 KernelSU 已就位（免刷 boot / 锁 BL 临时 root 方案均可），`uname -r` 与第 1 节内核版本**逐字匹配**；
2. 若装过稳定档 `xring_o1_droidspaces`（`stable-nouserns-v1.2.6` / `v1.2.0`），**必须先禁用它**（单后端规则）；
3. KernelSU 管理器 →「模块」→「从本地安装」→ 选 Release 里的
   `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip`（稳定档对应
   `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip`；旧版基线为 `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip`）。
   安装器先跑预检（**不加载任何内核模块**），逐字节校验全部 `.ko`，不通过会直接中止；
4. 安装完成后按 KernelSU 模块更新机制要求**重启一次**让模块生效（这一步由 KernelSU 发起，不是模块脚本）。

### 6.2 激活

- **增强档 `v1.2.6-antibrick`**：KernelSU 管理器 →「模块」→ 找到模块 → 点 **「运行」**（等价命令行入口为 `sh $M/action.sh`）。装好后默认 `mode=l0`：每次开机只做一次预检加载并立即卸载，不驻留、不激活；
- **稳定档 `stable-nouserns-v1.2.6`**：开机 `boot_completed` 宽限 30 秒后由 `service.sh` **自动加载**，无「运行」按钮（`action.sh`）。

```sh
su
M=/data/adb/modules/xring_o1_droidspaces_userns
sh $M/action.sh            # 三态入口（等价于点「运行」）
sh $M/bin/ds-userns-on     # 只激活，不做状态判断
sh $M/bin/ds-guard status  # 看哨兵计数 / disable / breaker.log / 各模块驻留
sh $M/bin/ds-guard reset   # 熔断后恢复
```

验证 rstat 防护是否在工作：

```sh
su -c "dmesg | grep 'rstat guard'"
# 命中样例（限频，计数持续递增）：
# droidspaces_ns: rstat guard pos_released_css: inconsistent rstat css rejected on cpu=4, total_hits=3119; oops suppressed
```

看到该行即代表：一次本会让整机冷复位的 `css_rstat_flush` 异常状态被 LKM 层拦截、计数并放行释放。

### 6.3 排障与取证

- **Droidspaces 无法直接启动 Anland 桌面**：请核对设备安装的是 **[`collegeming/xring-o3-droidspaces-package` Releases](https://github.com/collegeming/xring-o3-droidspaces-package/releases)** 中的 **`5.19` 兼容版（`anland-consumer-compat-5.19.apk`）**，切勿使用其他版本；
- **黑屏 / 异常后取证**：冷复位后从 `/data/vendor/diag/last_kmsg` 取上一次内核日志，
  连同 `dmesg` 与 `rstat guard` 计数一并上报；`ds-guard breaker.log` 记录熔断原因；
- **容器 systemd `233/RUNTIME_DIRECTORY`**：
  - ** `v1.2.6`**：已在内核层原生根治，新容器无需任何额外操作；此前在 `v1.2.5` 打过 drop-in 的旧容器可执行
    `sh /data/adb/modules/xring_o1_droidspaces_userns/bin/ds-fix-container-systemd <容器名> --revert` 清理旧文件并重启容器；
- **横屏**：宿主 `settings put system accelerometer_rotation 0` +
  `settings put system user_rotation 1`（用完建议还原）；
- **卸载**：KernelSU 里移除模块即可，`uninstall.sh` 清理哨兵目录；
  已加载的内核代码会驻留到下次开机，卸载脚本不会尝试 `rmmod`。

### 6.4 诚实声明：4 项 LKM 架构上限（不是 bug）

以下 4 项依赖内核编译期开关，LKM 路线补不了，只有直刷 `noksu-ds` 内核才有：

| # | 能力 | 为什么补不了 |
|---|---|---|
| 1 | `tmpfs` 的 `xattr` / `ACL` | 依赖 `CONFIG_TMPFS_XATTR` / `CONFIG_TMPFS_POSIX_ACL` 编译分支 |
| 2 | `MEMCG_SWAP`（cgroup v2 内存+swap 统一记账） | 依赖 `CONFIG_MEMCG_SWAP`，运行时无法重建记账结构 |
| 3 | `nf_tables` | 依赖 `CONFIG_NF_TABLES` 整套钩子与表达式框架 |
| 4 | `br_netfilter`（网桥流量过 iptables） | 依赖 `CONFIG_BRIDGE_NETFILTER` 的 hook 注册点 |

另三点已知限制（有意的设计取舍）：宿主 `adb shell` 域不能建 user namespace（SELinux 拒绝，容器内不受影响）；
`activate=1` 后 `droidspaces_ns` 与 `ds_devtmpfs` 均无法 `rmmod`，卸载只能靠重启；
rstat 防护是**拦截而非根治**——底层生命周期竞争仍需上游内核修补（见 `patches/0005` 内核侧 hunk）。

---

<a id="7-产物与校验"></a>
## 7. 产物与校验

预编译 `.zip` / `.ko` **不进 git**，统一发布在 GitHub Release
[`v1.2.6-antibrick`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.6-antibrick)
（历史版本 [`v1.2.5-antibrick`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.5-antibrick) 亦保留在线）：

| 资产 | SHA-256 |
|---|---|
| `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip` | `2ad3d5bd6c9fc31f3ff146f7e52901d7ee383888aac9c64f53128d52211f03a3` |
| `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip.sha256` | `ba08bdeaec060851d3b8333ba752de8c4308654133e80ca624ef19fb7d4a7fcf`（`sha256sum -c` 可直接校验上一行） |
| `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip` | `67ac2140c323147e303b5e1dc0957e4d7b608f8997d9c1214a0f8c6d561cb37d` |
| `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip.sha256` | `14c33f87da4222711be615876cb61eab936e8d6ca3aefaee8b4af231f71da7ca`（`sha256sum -c` 可直接校验上一行） |
| `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip`（历史基线保留） | `3d5abc2a5d339bb307ce5e2fc438d4c35287e14f40989d509e45c5a988ba3e44` |
| `xring-o1-droidspaces-userns-v1.2.6-release-bundle.zip` | `2f0733f4b180959b2c36d7cca9098c0b4ec788726ac70d29edd126ffcd88de42` |

> 注：核心载荷 `droidspaces-ns-o1-fuse-pidref-v35-current.ko` SHA-256 为 `4035fd1cb95e974abaffeedc9a6b66c06d53c03a2596a22a918e6c4fe16ad103`。Release 页**不提供**单独的 `SHA256SUMS` 资产，各资产哈希以本表与 Release 正文为准。

正式载荷以 `-ffile-prefix-map` 重映射编译（DWARF/`__FILE__` 构建机路径全部替换为 `/ds-v35-build`），
正式包字节可复现（固定 ZIP 时间戳构建，二次构建逐字节一致）。

### 7.1 载荷源码来源 / 基线 / 构建口径

- **来源**：USER_NS v35 载荷移植自上游 [Shikochin/Droidspaces-LKM](https://github.com/Shikochin/Droidspaces-LKM)
  （基线 commit `8c14b35ce353bf1ddab56150733854e3eb440d68`），针对玄戒 O1 原厂
  Android 17 / GKI `6.18.21` 内核适配；本仓库的防砖 / kCFI / rstat / pidfd 修复以
  `patches/0001`–`patches/0006` 形式维护，可 `-p1 -F0` 零 fuzz 应用（`0004 → 0005 → 0006` 可链式）。
- **基线**：正式载荷在 `g284`（`…g284297031c53…`）真机上验证接受；`g1d099` 为白名单目标，
  但尚未录入 BTF 摘要（见第 1 节适用前提）。
- **构建口径**：clang-21 工具链，`-ffile-prefix-map=$root=/ds-v35-build` 重映射
  （载荷内无任何构建机路径），固定 ZIP 时间戳 → 字节可复现；
  `.ko` 一律不进 git，随 Release 发布并以 `kernel/SHA256SUMS` + 安装器/加载器内的
  SHA-256 常量逐字节校验（安装时与每次加载前各一次）。

---

<a id="8-目录结构"></a>
## 8. 目录结构

```
.
├── README.md                     # 本文件（先中文后英文）
├── LICENSE                       # GPL-2.0
├── patches/                      # 上游回馈补丁（-p1 -F0 零 fuzz，0004 → 0005 → 0006 可链式应用）
│   ├── 0001-port618-droid-lkm-mutex.patch
│   ├── 0002-userns-exit-guard-and-ipc-task-assert.patch
│   ├── 0003-fix-load-all-manual.patch
│   ├── 0004-port618-typeid-aware-16b-adrp-stub.patch
│   ├── 0005-userns-rstat-null-guard.patch
│   └── 0006-userns-pidfd-get-user-namespace.patch
├── antibrick/                    # 防砖模块工程（纯源码与脚本，无预编译二进制）
│   ├── ds-preflight/             # 8 道预检闸门 C 源码 / Makefile / 测试（test-preflight.sh: 80 passed / 0 failed）
│   ├── modules/stable/           # 稳定档 stable-nouserns-v1.2.6 模块脚本 + bin/（ds-guard、ds-fix-container-systemd；无 action.sh，开机自动加载）
│   ├── modules/userns/           # 增强档 v1.2.6 模块脚本 + bin/（ds-userns-on、ds-guard、ds-fix-container-systemd）
│   ├── package-antibrick.py      # 打包器（隐私断言 + 零 reboot 断言 + 双档脚本一致断言 + 字节可复现）
│   ├── test-antibrick.sh         # 单测套件（v1.2.6 + stable-nouserns-v1.2.6 实测口径）：① fresh clone 离线自包含 196 passed / 12 skipped / 0 failed；② 外部 LKM 源码树在场、无 dist/ 产物 216 passed / 9 skipped / 0 failed；③ 全量模式（dist/ 产物 + 预编译 .ko + 外部源码树齐全）250 passed / 0 skipped / 0 failed。SKIP＝该环境项不在场，不计 FAIL、不影响退出码
│   └── tools/                    # audit-kcfi.py、ds-exec-directory-fix.sh
└── docs/
    ├── README-v1.2.6.md          # v1.2.6 升级说明与真机验证记录
    ├── README-v1.2.5.md          # v1.2.5 历史封版说明
    └── CHANGELOG.md              # v1.2.0 → v1.2.6 完整演进记录
```

---

<a id="9-致谢--acknowledgements"></a>
## 9. 致谢 / Acknowledgements

### 9.1 核心协作者

| 贡献者 | 贡献 |
|---|---|
| **[@ayyy7128](https://github.com/ayyy7128)** | 玄戒 O1 6.18 `USER_NS` v35 LKM 移植与原始构建基线 |
| **[PECABOO](https://github.com/PECABOO)** | 防黑砖架构、6.18 kCFI 16B `adrp` 桩修复（`patches/0004`）、`css_rstat_flush` 防护（`patches/0005`）、`PIDFD_GET_USER_NAMESPACE` 内核根治（`patches/0006`）与真机验证 |

### 9.2 生态基石

- [ravindu644/Droidspaces-OSS](https://github.com/ravindu644/Droidspaces-OSS) — Droidspaces 开源实现
- [SuperTurtleDev/anland](https://github.com/SuperTurtleDev/anland) — Android 侧 Linux 容器前端（anland）
- [collegeming/xring-o3-droidspaces-package](https://github.com/collegeming/xring-o3-droidspaces-package) — 提供 Droidspaces 必需的 `anland-consumer-compat-5.19.apk` 兼容构建与 XRING GPU 栈参考
- [tiann/KernelSU](https://github.com/tiann/KernelSU) — KernelSU 内核级 root 方案（LKM 模式）
- [PECABOO/Droidspaces-Xring-O1](https://github.com/PECABOO/Droidspaces-Xring-O1) — 本项目的直刷内核姊妹仓库

### 9.3 关键开源参考

- [cyanmint/lkm4ctr](https://github.com/cyanmint/lkm4ctr) — 以 LKM 方式为容器补齐内核能力的先行参考
- [misaka5202/droidspaces-lkm](https://github.com/misaka5202/droidspaces-lkm) — 多 KMI 支持、`mali_nsfix` 与最小侵入面参考
- [Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony) — 6.18 kCFI / BTI 打桩经验
- [Shikochin/Droidspaces-LKM](https://github.com/Shikochin/Droidspaces-LKM) — 真 `USER_NS` 移植参考

再次感谢所有在社区公开分享内核移植、kCFI 规避与防砖经验的开发者。

---

<a id="10-许可证"></a>
## 10. 许可证

本项目以 **GPL-2.0** 发布（与 Linux 内核模块协议一致），详见 [`LICENSE`](LICENSE)。

---

---

<a id="english"></a>
# XRING O1 Droidspaces No-Flash-Boot Kernel Modules (Antibrick v1.2.6 / Stable stable-nouserns-v1.2.6)

**[中文版本 / Jump to Chinese](#top)**

**Authors: PECABOO & @ayyy7128**

- **Table of Contents (English)**
  - [1. About](#1-about)
  - [2. Key Results](#2-key-results)
  - [3. Tier Comparison](#3-tier-comparison)
  - [4. Antibrick Safety Architecture](#4-antibrick-safety-architecture)
  - [5. Key Technical Breakthroughs](#5-key-technical-breakthroughs)
  - [6. Quick Start: Install / Activate / Troubleshoot](#6-quick-start-install--activate--troubleshoot)
  - [7. Artifacts & Verification](#7-artifacts--verification)
  - [8. Repository Layout](#8-repository-layout)
  - [9. Acknowledgements](#9-acknowledgements)
  - [10. License](#10-license)

---

<a id="1-about"></a>
## 1. About

This repository hosts the Droidspaces KernelSU kernel-module (LKM) project for the
**Xiaomi Pad 7 Ultra (`jinghu` / XRING O1 SoC)**. On the **stock Android 17 / GKI `6.18.21` kernel**,
**without flashing `boot` or `init_boot`** (including locked-bootloader temporary-root setups),
a single KernelSU module restores the kernel capabilities that Droidspaces Linux containers need —
with a full **antibrick safety framework** built in.

- Target kernels (stock `boot_b`, must match exactly):
  - `6.18.21-android17-5-g284297031c53-abogki553682993-4k`
  - `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`
- **`g1d099` prerequisite**: `preflight.conf` currently ships a BTF digest for the
  `g284` build only.  On a `g1d099` device, first run `sha256sum /sys/kernel/btf/vmlinux`
  on the device and record the result in
  `antibrick/modules/userns/etc/preflight.conf` as
  `btf_sha256.6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k=<digest>`;
  until then Gate 2 fails closed and refuses to install / load (deliberate
  antibrick behaviour, not a bug).
- Two release tiers are provided:
  - **`v1.2.6-antibrick`** — USER_NS enhanced tier (full 35/35 capability check + kernel-level fix for systemd 259 `233/RUNTIME_DIRECTORY`);
  - **`stable-nouserns-v1.2.6`** (successor to `stable-v1.2.0-antibrick`) — stable tier (no USER_NS, only 15 kernel hooks, auto-loads at boot, bundles `bin/ds-fix-container-systemd` for fresh Ubuntu 26.04 containers).

> [!WARNING]
> This project **never modifies or flashes any partition**, and every module script is
> **free of `reboot` / `svc power reboot` / `setprop ctl.restart`**. Kernel module loading always
> carries risk — read [Section 4](#4-antibrick-safety-architecture) and [Section 6](#6-quick-start-install--activate--troubleshoot) first.

> [!IMPORTANT]
> **⚠️ Mandatory Anland Version Requirement**: When pairing this module with an Anland desktop,
> you **must** install the **`5.19` compatibility release (`anland-consumer-compat-5.19.apk`)** from
> **[`collegeming/xring-o3-droidspaces-package` Releases](https://github.com/collegeming/xring-o3-droidspaces-package/releases)** —
> do **not** use other versions (such as stock 5.24 / 5.23 / 6.x), otherwise **Droidspaces cannot
> directly launch the Anland desktop** (and stock builds also trigger `stride=0` on XRING O1 `xring_gralloc`).

---

<a id="2-key-results"></a>
## 2. Key Results (all verified on-device)

| Result | Status |
|---|---|
| Stock Android 17 / GKI `6.18.21` kernel, no `boot` / `init_boot` flash, works with locked-BL temporary root | ✅ |
| `droidspaces check` **35/35 = 100%** (USER_NS tier v1.2.6) | ✅ |
| **Real USER_NS**: `unshare -Ur`, `bwrap --unshare-user`, in-container `systemd` (zero drop-in, zero `233/RUNTIME_DIRECTORY`) all verified | ✅ |
| **GNOME 50 landscape desktop** (mutter 50.1 / `wayland-0`, 3200×2136) | ✅ |
| **Native Gallium Panfrost** (`libgallium-26.3.0` driving kbase directly, GPU-accelerated desktop) | ✅ |
| **120 stress rounds: 0 Oops / 0 CFI failures / 0 cold resets** (cgroup + USER_NS directed stress + 30 container-side churn batches) | ✅ |
| Stock `boot_b` untouched throughout, `panic_on_oops=1` never disabled, per-payload SHA-256 verification | ✅ |

The stock kernel disables `CONFIG_PID_NS` / `CONFIG_IPC_NS` / `CONFIG_SYSVIPC` / `CONFIG_USER_NS`, so PID / IPC / USER namespace fail
`droidspaces check`, containers cannot start systemd, and Docker / Podman / bwrap are all dead.
This module restores those capabilities **at runtime** with 5 `.ko` payloads
(no partition changes, no system partition file changes):

| Order | Payload | Purpose | Notes |
|---|---|---|---|
| 1 | `droidspaces-ns-o1-fuse-pidref-v35-current.ko` | USER_NS core (PID/IPC/USER ns) + **`rstat` NULL guard** + **`v1.2.6` `PIDFD_GET_USER_NAMESPACE`** | cannot be `rmmod`'d after `activate=1`; reboot required to release |
| 2 | `ds_xt_addrtype-kallrecon-g284-diag.ko` | Docker legacy `addrtype` | |
| 3 | `ds_ip6table_nat.ko` | IPv6 NAT (`--net=nat` IPv6) | |
| 4 | `ds_devtmpfs.ko` | devtmpfs / hardware passthrough | `[permanent]`: cannot be `rmmod`'d once loaded |
| 5 | `ds_macvlan.ko` | macvlan (`--net=macvlan`) | |

All 5 payloads are **byte-for-byte SHA-256 verified** at install time and before every load
(`kernel/SHA256SUMS` 5/5).

---

<a id="3-tier-comparison"></a>
## 3. Tier Comparison: `v1.2.6-antibrick` vs `stable-nouserns-v1.2.6`

| | Stable tier `xring_o1_droidspaces` (`stable-nouserns-v1.2.6`) | Enhanced tier `xring_o1_droidspaces_userns` (`v1.2.6-antibrick`) |
|---|---|---|
| Positioning | No USER_NS, only 15 kernel hooks, auto-loads at boot — **stability first** | USER_NS / PID / IPC complete — **full 35/35** + **rstat guard** + **`PIDFD_GET_USER_NAMESPACE`** |
| Payloads | `droid_lkm` + 3 helper `.ko` (4-piece set, byte-identical to `v1.2.0`) | `droidspaces_ns` + 4 helper `.ko` (5-piece set) |
| Capability check | 34/35 (no USER_NS / `bwrap`) | **35/35 = 100%** |
| Container desktop | **GNOME 50 + Native Panfrost verified on device**  | **GNOME 50 + Native Panfrost verified on device; systemd 259 cold-boots with 0 drop-ins & 0 `233` errors** |
| rstat crash | No USER_NS boundary; no LKM-level rstat hook | **LKM-level interception + counting, no cold reset** (`patches/0005`) |
| Mutual exclusion | `ds-preflight` Gate 7 bidirectional; **the two tiers cannot be enabled simultaneously** (single-backend rule) | Same |
| Antibrick framework | Same sentinel / breaker (auto-loads in `service` stage, **no `action.sh`**, ships `bin/ds-guard` & `bin/ds-fix-container-systemd`) | Same sentinel / breaker plus tri-state `action.sh` (default `mode=l0`, manual tap "Run") |

**Recommendation**: No `bwrap`/USER_NS needed and prefer minimal 15-hook surface with auto-load at boot → **`stable-nouserns-v1.2.6` stable tier**; real USER_NS, `bwrap`, and zero-workaround stock Ubuntu 26.04 → **`v1.2.6` enhanced tier**.

---

<a id="4-antibrick-safety-architecture"></a>
## 4. Antibrick Safety Architecture

Four layers, working together:

1. **8 `ds-preflight` preflight gates** (C sources in `antibrick/ds-preflight/`):
   kernel version / vermagic / imported symbol prototypes / payload SHA-256 / tier mutual exclusion
   (Gate 7) are all checked at install time and before every load; any failure **aborts without
   loading a single kernel module**, leaving no half-installed state;
2. **`post-fs-data` zero-`insmod` fuse sentinel** (`bin/ds-guard`):
   `post-fs-data.sh` only checks the sentinel counters and trips the breaker when needed —
   it **never runs `insmod`**. The `activate=0` preflight load of `mode=l0` (unloaded again
   immediately) happens in the **`service` stage** (`antibrick/modules/userns/service.sh:118–120`),
   not in `post-fs-data`. If a boot ever dies inside a load, the module disables itself at the
   next boot (breaker) — **a second brick is impossible**; `ds-guard reset` recovers;
3. **`action.sh` one-tap activation** (tri-state entry): not activated → activate; activated →
   report status only, never re-load; broken → report cause and recovery commands, **never load blindly**;
4. **Zero-`reboot` iron rule**: every module script is free of `reboot` / `svc power reboot` /
   `setprop ctl.restart`, enforced by **double assertions** in the packager
   (`antibrick/package-antibrick.py`) and the unit tests (`antibrick/test-antibrick.sh`).

---

<a id="5-key-technical-breakthroughs"></a>
## 5. Key Technical Breakthroughs

- **`patches/0006`: `PIDFD_GET_USER_NAMESPACE` in `ds_pidfd_ioctl()` (`v1.2.6` kernel-level fix for `233/RUNTIME_DIRECTORY`)**:
  on the stock `CONFIG_USER_NS=n` kernel, `ioctl(pidfd, PIDFD_GET_USER_NAMESPACE)` returns
  `-EOPNOTSUPP`, which systemd 259 translates to `-ENOPKG` (bypassing its `/proc/<pid>/ns/user`
  fallback) and aborts every unit declaring `RuntimeDirectory=` and friends with
  `status=233/RUNTIME_DIRECTORY`. `patches/0006` adds cmd 9 to `ds_pidfd_ioctl()`'s interception
  set under `#ifdef DS_USERNS_LIVE` (dispatch mask `0x19 → 0x99`, adding only bit 7) and guards
  `get_user_ns()` against NULL before `to_ns_common()` (preventing non-zero `+0xd8` offset from
  defeating the `-EOPNOTSUPP` check). Verified on-device with all legacy drop-ins reverted:
  cold-boot `systemctl --failed = 0`, zero `233` errors, stock upstream rootfs works out of the
  box. `bin/ds-fix-container-systemd` remains bundled as a fallback and `--revert` cleanup helper;
- **`patches/0004`: 6.18 kCFI typeid-aware 16-byte `adrp` stub**:
  fixes the cold reset triggered whenever an in-container process touched `/proc/sys/user/*`,
  caused by kCFI typeid clobbering — the 20-byte stub preserves the hooked function's own `-4`
  typeid and `patch_limit(size) = size - 4` keeps the neighboring symbol's typeid intact;
  0 CFI failures after the fix;
- **`patches/0005`: `css_rstat_flush` NULL guard**:
  the upstream 6.18 `css_rstat_flush` NULL+0x20 Oops → cold reset is intercepted at the LKM layer
  by adding `css_rstat_flush` / `css_rstat_updated` entry replacements to the typeid-aware inline
  hook engine; NULL css / released css / torn links are safely rejected (rate-limited warning +
  hit counter, never dereferencing 0x20); 120+30 on-device stress rounds with **0 Oops, 0 cold resets**;
  an upstream kernel-side fix is included for evaluation;
- **`ds_userns_free_cgroup_ns()` free order aligned with native 6.18**:
  `ns_tree_remove(ns)` first, then `put_css_set` → `dec_ucounts` → `put_user_ns` →
  `ns_common_free` → `kfree_rcu`, eliminating the window where concurrent nstree consumers could
  observe a half-torn-down cgroup namespace;
- **Landscape `3200×2136` Panfrost 64-byte alignment**:
  3200 × 4 B = 12800 bytes, `12800 mod 64 == 0` — the landscape stride natively satisfies the
  Panfrost/kbase 64-byte alignment requirement; portrait (8544 mod 64 = 32) does not and reports
  `MESA: error: WSI pitch not properly aligned` — keep landscape for desktop use.

---

<a id="6-quick-start-install--activate--troubleshoot"></a>
## 6. Quick Start: Install / Activate / Troubleshoot

### 6.1 Install

1. Confirm KernelSU is in place (no-flash-boot or locked-BL temporary root both work) and
   `uname -r` matches a kernel string in Section 1 **exactly**;
2. If the stable tier `xring_o1_droidspaces` (`stable-nouserns-v1.2.6` / `v1.2.0`) is installed, **disable it first**
   (single-backend rule);
3. KernelSU manager → "Modules" → "Install from storage" → pick
   `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip` from the Release
   (stable tier: `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip`; legacy baseline: `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip`).
   The installer runs preflight first (**no kernel modules are loaded**) and byte-verifies every
   `.ko`, aborting on any mismatch;
4. Reboot once after installation as required by KernelSU's module update mechanism
   (initiated by KernelSU, not by any module script).

### 6.2 Activate

- **Enhanced tier `v1.2.6-antibrick`**: KernelSU manager → "Modules" → the module → tap **"Run"** (CLI equivalent: `sh $M/action.sh`). After install the default is `mode=l0`: one preflight load per boot, immediately unloaded — no residency, no activation.
- **Stable tier `stable-nouserns-v1.2.6`**: auto-loads in `service.sh` ~30 s after `boot_completed` (no "Run" button / `action.sh`).

```sh
su
M=/data/adb/modules/xring_o1_droidspaces_userns
sh $M/action.sh            # tri-state entry (same as tapping "Run")
sh $M/bin/ds-userns-on     # activate only, no state check
sh $M/bin/ds-guard status  # sentinel counters / disable / breaker.log / module residency
sh $M/bin/ds-guard reset   # recover after a breaker trip
```

Verify the rstat guard is working:

```sh
su -c "dmesg | grep 'rstat guard'"
# Sample hit (rate-limited, counter keeps increasing):
# droidspaces_ns: rstat guard pos_released_css: inconsistent rstat css rejected on cpu=4, total_hits=3119; oops suppressed
```

That line means: a `css_rstat_flush` anomaly that would have cold-reset the device was intercepted,
counted, and released safely at the LKM layer.

### 6.3 Troubleshooting & Forensics

- **Droidspaces cannot directly launch the Anland desktop**: make sure you installed the **`5.19` compatibility release (`anland-consumer-compat-5.19.apk`)** from **[`collegeming/xring-o3-droidspaces-package` Releases](https://github.com/collegeming/xring-o3-droidspaces-package/releases)** — do not use other versions;
- **Forensics after a black screen / anomaly**: after a cold reset, pull the previous kernel log
  from `/data/vendor/diag/last_kmsg` and report it together with `dmesg` and the `rstat guard`
  counters; `ds-guard breaker.log` records breaker causes;
- **Container systemd `233/RUNTIME_DIRECTORY`**:
  - **`v1.2.6`**: fixed natively in the kernel — new containers need no manual workaround;
    containers previously patched under `v1.2.5` can run
    `sh /data/adb/modules/xring_o1_droidspaces_userns/bin/ds-fix-container-systemd <container> --revert` and restart;
- **Landscape**: on the host, `settings put system accelerometer_rotation 0` +
  `settings put system user_rotation 1` (restore afterwards);
- **Uninstall**: remove the module in KernelSU; `uninstall.sh` cleans the sentinel directories.
  Loaded kernel code stays resident until the next boot; the uninstall script never attempts `rmmod`.

### 6.4 Honest Disclosure: 4 LKM Architecture Limits (not bugs)

The following 4 items depend on kernel compile-time switches and cannot be delivered via the LKM
route; only a directly flashed `noksu-ds` kernel has them:

| # | Capability | Why it cannot be added |
|---|---|---|
| 1 | `tmpfs` `xattr` / `ACL` | Depends on `CONFIG_TMPFS_XATTR` / `CONFIG_TMPFS_POSIX_ACL` compile branches |
| 2 | `MEMCG_SWAP` (cgroup v2 unified memory+swap accounting) | Depends on `CONFIG_MEMCG_SWAP`; the accounting structures cannot be rebuilt at runtime |
| 3 | `nf_tables` | Depends on the full `CONFIG_NF_TABLES` hook and expression framework |
| 4 | `br_netfilter` (bridge traffic through iptables) | Depends on `CONFIG_BRIDGE_NETFILTER` hook registration points |

Three further known limitations (deliberate design trade-offs): the host `adb shell` domain cannot
create user namespaces (SELinux denial; containers are unaffected); after `activate=1` neither
`droidspaces_ns` nor `ds_devtmpfs` can be `rmmod`'d — only a reboot releases them; the rstat guard
**intercepts rather than cures** — the underlying lifecycle race still requires an upstream kernel
fix (see the kernel-side hunks in `patches/0005`).

---

<a id="7-artifacts--verification"></a>
## 7. Artifacts & Verification

Prebuilt `.zip` / `.ko` artifacts **never enter git**; they are published on the GitHub Release
[`v1.2.6-antibrick`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.6-antibrick)
(the previous [`v1.2.5-antibrick`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.5-antibrick) Release remains online):

| Asset | SHA-256 |
|---|---|
| `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip` | `2ad3d5bd6c9fc31f3ff146f7e52901d7ee383888aac9c64f53128d52211f03a3` |
| `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip.sha256` | `ba08bdeaec060851d3b8333ba752de8c4308654133e80ca624ef19fb7d4a7fcf` (run `sha256sum -c` against the row above) |
| `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip` | `67ac2140c323147e303b5e1dc0957e4d7b608f8997d9c1214a0f8c6d561cb37d` |
| `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip.sha256` | `14c33f87da4222711be615876cb61eab936e8d6ca3aefaee8b4af231f71da7ca` (run `sha256sum -c` against the row above) |
| `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip` (legacy baseline kept) | `3d5abc2a5d339bb307ce5e2fc438d4c35287e14f40989d509e45c5a988ba3e44` |
| `xring-o1-droidspaces-userns-v1.2.6-release-bundle.zip` | `2f0733f4b180959b2c36d7cca9098c0b4ec788726ac70d29edd126ffcd88de42` |

> Note: core payload `droidspaces-ns-o1-fuse-pidref-v35-current.ko` SHA-256 is `4035fd1cb95e974abaffeedc9a6b66c06d53c03a2596a22a918e6c4fe16ad103`. The Release page does **not** publish a separate `SHA256SUMS` asset — the per-asset digests above (matching the Release body) are authoritative.

The formal payloads are compiled with `-ffile-prefix-map` (all build-machine paths in
DWARF/`__FILE__` remapped to `/ds-v35-build`), and the formal packages are byte-reproducible
(fixed ZIP timestamps; a second build is byte-identical).

### 7.1 Payload source, baseline and build recipe

- **Source**: the USER_NS v35 payload is ported from upstream
  [Shikochin/Droidspaces-LKM](https://github.com/Shikochin/Droidspaces-LKM)
  (baseline commit `8c14b35ce353bf1ddab56150733854e3eb440d68`) and adapted for the
  XRING O1 stock Android 17 / GKI `6.18.21` kernel. This repository maintains the
  antibrick / kCFI / rstat / pidfd fixes as `patches/0001`–`patches/0006`, applicable
  `-p1 -F0` with zero fuzz (`0004 → 0005 → 0006` chain cleanly).
- **Baseline**: the formal payload was verified on the `g284` (`…g284297031c53…`) device;
  `g1d099` is a whitelisted target but has no recorded BTF digest yet (see the
  prerequisite in Section 1).
- **Build recipe**: clang-21 toolchain, `-ffile-prefix-map=$root=/ds-v35-build`
  (no build-machine paths inside the payloads), fixed ZIP timestamps → byte-reproducible.
  `.ko` files never enter git; they ship via the Release and are byte-verified through
  `kernel/SHA256SUMS` plus the SHA-256 constants in the installer / loader — once at
  install time and again before every load.

---

<a id="8-repository-layout"></a>
## 8. Repository Layout

```
.
├── README.md                     # this file (Chinese first, then English)
├── LICENSE                       # GPL-2.0
├── patches/                      # upstream-feedback patches (-p1 -F0, zero fuzz; 0004 → 0005 → 0006 chainable)
│   ├── 0001-port618-droid-lkm-mutex.patch
│   ├── 0002-userns-exit-guard-and-ipc-task-assert.patch
│   ├── 0003-fix-load-all-manual.patch
│   ├── 0004-port618-typeid-aware-16b-adrp-stub.patch
│   ├── 0005-userns-rstat-null-guard.patch
│   └── 0006-userns-pidfd-get-user-namespace.patch
├── antibrick/                    # antibrick module project (sources & scripts only, no prebuilt binaries)
│   ├── ds-preflight/             # 8-gate preflight C sources / Makefile / tests (test-preflight.sh: 80 passed / 0 failed)
│   ├── modules/stable/           # stable-tier stable-nouserns-v1.2.6 module scripts + bin/ (ds-guard, ds-fix-container-systemd; no action.sh, auto-loads at boot)
│   ├── modules/userns/           # enhanced-tier v1.2.6 module scripts + bin/ (ds-userns-on, ds-guard, ds-fix-container-systemd)
│   ├── package-antibrick.py      # packager (privacy + zero-reboot + cross-tier script parity assertions + byte reproducibility)
│   ├── test-antibrick.sh         # unit-test suite (v1.2.6 + stable-nouserns-v1.2.6 counts): (1) fresh offline clone = 196 passed / 12 skipped / 0 failed; (2) external LKM source tree present, no dist/ artifacts = 216 passed / 9 skipped / 0 failed; (3) full mode (dist/ artifacts + prebuilt .ko + external tree) = 250 passed / 0 skipped / 0 failed. SKIP = absent environment item; never a FAIL and never changes exit code
│   └── tools/                    # audit-kcfi.py, ds-exec-directory-fix.sh
└── docs/
    ├── README-v1.2.6.md          # v1.2.6 release notes & on-device verification
    ├── README-v1.2.5.md          # v1.2.5 historical release notes
    └── CHANGELOG.md              # full v1.2.0 → v1.2.6 evolution log
```

---

<a id="9-acknowledgements"></a>
## 9. Acknowledgements

### 9.1 Core Collaborators

| Contributor | Contribution |
|---|---|
| **[@ayyy7128](https://github.com/ayyy7128)** | XRING O1 6.18 `USER_NS` v35 LKM port and the original build baseline |
| **[PECABOO](https://github.com/PECABOO)** | Antibrick architecture, 6.18 kCFI 16B `adrp` stub fix (`patches/0004`), `css_rstat_flush` guard (`patches/0005`), kernel-level `PIDFD_GET_USER_NAMESPACE` fix (`patches/0006`), and on-device verification |

### 9.2 Ecosystem Pillars

- [ravindu644/Droidspaces-OSS](https://github.com/ravindu644/Droidspaces-OSS) — the open-source Droidspaces implementation
- [SuperTurtleDev/anland](https://github.com/SuperTurtleDev/anland) — the Android-side Linux container frontend (anland)
- [collegeming/xring-o3-droidspaces-package](https://github.com/collegeming/xring-o3-droidspaces-package) — provides the required `anland-consumer-compat-5.19.apk` Droidspaces-compatible Anland build and XRING GPU stack references
- [tiann/KernelSU](https://github.com/tiann/KernelSU) — kernel-level root solution (LKM mode)
- [PECABOO/Droidspaces-Xring-O1](https://github.com/PECABOO/Droidspaces-Xring-O1) — the sister repository for the directly flashed kernel

### 9.3 Key Open-Source References

- [cyanmint/lkm4ctr](https://github.com/cyanmint/lkm4ctr) — early reference for supplying kernel capabilities to containers via LKM
- [misaka5202/droidspaces-lkm](https://github.com/misaka5202/droidspaces-lkm) — multi-KMI support, `mali_nsfix`, and the minimal-intrusion-surface reference
- [Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony) — 6.18 kCFI / BTI patching experience
- [Shikochin/Droidspaces-LKM](https://github.com/Shikochin/Droidspaces-LKM) — real `USER_NS` porting reference

Thanks again to everyone in the community who openly shared kernel-porting, kCFI-mitigation,
and antibrick experience.

---

<a id="10-license"></a>
## 10. License

Released under **GPL-2.0** (consistent with the Linux kernel module licensing), see [`LICENSE`](LICENSE).
