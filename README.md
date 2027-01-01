**[English](README.en.md)** · **简体中文**

# 玄戒 O1 Droidspaces 免刷 boot 内核模块（`v1.3.2-antibrick` / `stable-nouserns-v1.2.9`）

**作者：PECABOO & @ayyy7128** · 适用设备：小米平板 7 Ultra（`jinghu` / 玄戒 O1）· Android 17 / GKI `6.18.21`

> [!CAUTION]
> **安全警告与免责声明（全文仅此一处，动手前必读）**
>
> - **内核严禁混刷**：KernelSU `android17-6.18` 的 **`kg5`（玄戒 `6.18.21`）** 与 **`kg6`（`6.18.65`）** 属于互不兼容的内核分支，**严格不可混刷/交叉加载**；本仓库模块只适用于下节列出的两条 `6.18.21` 内核版本，`uname -r` 必须逐字匹配，刷错轻则拒载、重则变砖。
> - **前提与边界**：本项目面向已具备 KernelSU 环境的设备（含**锁 BL 临时 root** 方案），**免刷 `boot` / `init_boot`，不修改、不刷写任何分区**；全部模块脚本零 `reboot` / `svc power reboot` / `setprop ctl.restart`。
> - **双级保护不等于零风险**：`v1.3.2-antibrick` 提供**双级保护**——`ds-preflight` 8 道预检闸门 + `ds-guard` 开机熔断哨兵——但均为尽力而为的工程缓解，**绝不承诺零风险或保证不变砖**。本项目涉及运行时 LKM 加载、inline hook / kprobe / kCFI 打桩与内核能力修改，仍可能导致永久变砖、无限重启、Kernel Panic / Oops / 冷复位、数据丢失、保修与 OTA 失效、支付/银行/DRM/反作弊类应用不可用及安全沙箱弱化。**严禁在主力机或存有未备份数据的设备上使用**；请先离线备份并确认具备救砖能力。
> - **免责**：本项目为非官方社区研究与实验项目，与 Xiaomi / XRING / Google / Linux / KernelSU / Droidspaces / Anland 等厂商及项目无隶属、授权或背书关系；第三方提权方案、Anland 兼容包及外链均由第三方独立维护，本项目不作担保。全部源码、脚本、补丁与 Release 产物按 **AS IS** 提供，不附带任何明示或默示担保；使用、编译、刷入或参考本仓库任一内容即视为已知悉并自行承担全部风险与后果，不同意请立即停止并删除全部相关文件。仅限合法个人研究及自有设备测试，严禁违法或未授权用途。

## 1. 项目概览

原厂 `6.18.21` 内核关闭了 `CONFIG_PID_NS` / `CONFIG_IPC_NS` / `CONFIG_SYSVIPC` / `CONFIG_USER_NS`，导致容器 systemd、Docker / Podman / bwrap 与 USER_NS 不可用。本项目以 KernelSU 模块（LKM）在**运行时**补齐这些能力，不刷分区、不改系统分区文件。

- **支持内核（必须逐字匹配）**：
  - `6.18.21-android17-5-g284297031c53-abogki553682993-4k`（真机正式验证基线）
  - `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`（白名单目标）
- **`g1d099` 安装前提**：`antibrick/modules/userns/etc/preflight.conf` 仅预置 `g284` 的 BTF 摘要。`g1d099` 设备需先在真机执行 `sha256sum /sys/kernel/btf/vmlinux`，将结果按 `btf_sha256.6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k=<摘要>` 写入该文件，否则 Gate 2 会按设计 **fail closed** 拒绝安装/加载。

| 顺序 | 增强档载荷（5 件套） | 作用 | 备注 |
|---|---|---|---|
| 1 | `droidspaces-ns-o1-fuse-pidref-v35-current.ko` | USER_NS / PID / IPC 命名空间核心 + `rstat` 空指针防护 + `PIDFD_GET_USER_NAMESPACE` | `activate=0` 零 hook 预检/待命；`activate=1` 激活并钉住至重启 |
| 2 | `ds_xt_addrtype-kallrecon-g284-diag.ko` | Docker legacy `addrtype` | |
| 3 | `ds_ip6table_nat.ko` | IPv6 NAT（`--net=nat`） | |
| 4 | `ds_devtmpfs.ko` | devtmpfs / 硬件直通 | 载入后 `rmmod` 无效 |
| 5 | `ds_macvlan.ko` | macvlan（`--net=macvlan`） | |

稳定档使用 4 件套：`droid_lkm.ko` + `ds_devtmpfs.ko` + `ds_ip6table_nat.ko` + `ds_macvlan.ko`。全部载荷在安装时与每次加载前均按 `kernel/SHA256SUMS` 逐字节校验。

## 2. 双档对比

| 项目 | 稳定档 `xring_o1_droidspaces`（`stable-nouserns-v1.2.9`） | 增强档 `xring_o1_droidspaces_userns`（`v1.3.2-antibrick`） |
|---|---|---|
| 定位 | 零 USER_NS、15 个内核 hook、开机自动加载，求稳 | USER_NS / PID / IPC 齐全，真机原厂 `boot` Droidspaces v7.6.0 **36/36 全绿**（含 `idmapped_binds`） |
| 载荷 | 4 件套（`droid_lkm` + 3 辅助模块） | 5 件套（`droidspaces_ns` + 4 辅助模块） |
| `rstat` 防护 | 无 USER_NS 边界，无 LKM hook | LKM 层拦截并计数，避免冷复位（`patches/0005`） |
| systemd 259 `233/RUNTIME_DIRECTORY` | 自带 `bin/ds-fix-container-systemd` 一键修复/可逆 | 内核层放行 `PIDFD_GET_USER_NAMESPACE` 原生根治（`patches/0006`），工具保留作回退 |
| 激活方式 | `service.sh` 开机 `boot_completed` 后自动加载（无 `action.sh`） | 默认 `mode=l0` 仅预检；可选 `mode=standby` 保留零 hook 载荷供原地晋升；点「运行」/`action.sh` 显式激活 |
| 互斥 | `ds-preflight` Gate 7 双向互斥，两档不可同时启用 | 同左 |

**选型**：不需要 `bwrap` / USER_NS、偏好最小 hook 面且开机即用 → 稳定档；需要真 USER_NS、`bwrap`、官方 Ubuntu 26.04 开箱即用 → 增强档。

**Droidspaces `v7.6.0` 兼容性**：`v7.6.0` 默认仍可运行特权容器（`unprivileged=0`），**稳定档**适合此类最小侵入面场景（不启用 USER_NS）；如需开启 `v7.6.0` 非特权容器 / `USER_NS` 或 `bwrap` / systemd 259 原生 `PIDFD_GET_USER_NAMESPACE`，请使用**增强档**。如遇 `v7.6.0` 配套容器内的 systemd `233/RUNTIME_DIRECTORY` 问题，增强档已内核级根治，稳定档可使用随包 `bin/ds-fix-container-systemd`。

## 3. 防砖架构与关键修复

**双级保护**：

1. **`ds-preflight` 8 道预检闸门**（C 源码 `antibrick/ds-preflight/`）：内核 release / vermagic / 导入符号原型 / BTF / SELinux / `panic_on_warn` / `panic_on_oops` / 载荷 SHA-256 与空间 / 双后端互斥等；任一项失败即**不加载任何内核模块**并中止。稳定档安装期按既有策略跳过 Gate 7（不加载即可覆盖升级），开机加载前仍完整执行。
2. **`ds-guard` 熔断哨兵**：`post-fs-data.sh` **零 `insmod`**，只检查上次开机 arm 是否确认；异常则写入 `disable` 熔断，避免二次变砖。`ds-guard reset` 可恢复。
3. **三态 `action.sh`**：未激活→激活；已激活→只报状态不重复加载；已熔断→只报原因与恢复命令。全部脚本零 `reboot`，由打包器与单测双重断言。
4. **6 道门禁 fail-closed `ftun.ko` 防护（`bin/ds-ftun-guard`）**：小米原厂 `ftun.ko`（`tcp-ulp-ftun`）在动态 `net_namespace` 销毁时存在全局 `ftun_statistics` `__percpu` 指针 UAF / double-free 内核 panic 风险（且一旦开机后已产生动态 `net_namespace`，**严禁**强行 `rmmod ftun`）。双档均内置幂等 6 门禁 `bin/ds-ftun-guard`（逐项校验 `/proc/modules`、`refcnt=0`/无持有者、全局唯一 `init_net`、`slabinfo net_namespace 0/0`、`ftun_stat` 7 项全 0、无运行中容器，任一未过即拒绝卸载）：常驻 KernelSU 在 `post-fs-data.sh` 阶段非致命执行，**锁 BL 临时 root** 在 `service.sh` 入口同步执行（早于 LKM 加载与容器启动），日志写入 `/data/adb/xring-o1-ds-lkm/ftun-guard.log`，与 `u2604_mali_host` / `xring_o1_ftun_fix` 共存时完全幂等安全。

关键内核修复（`patches/0001`–`0007`，可 `-p1 -F0` 零 fuzz 应用；`patches/optional/` 的 T54 参考补丁自 `v1.3.2` 起已直接内置进主源码并保持默认关闭，见 [`patches/optional/README.md`](patches/optional/README.md)）：`0001` 双后端互斥保护；`0002` userns 退出与 IPC 断言；`0003` 手动加载脚本修正；**`0004` kCFI typeid 感知 16 字节 `adrp` 桩**；**`0005` `css_rstat_flush` / `css_rstat_updated` NULL 防护**；**`0006` `ds_pidfd_ioctl()` 放行 `PIDFD_GET_USER_NAMESPACE`**；**`0007` opt-in `idmapped_binds`（`MOUNT_ATTR_IDMAP` / `mnt_idmap`）**。

**v1.3.2-antibrick 更新要点**：将已验证的 **T54-1**（子 userns `FUSE_PASSTHROUGH` opt-in，`ds_fuse_child_passthrough`）与 **T54-3**（子 userns 原生 overlayfs 仅 `userxattr` opt-in，`ds_userns_overlayfs`）直接集成进主模块 `src/Droidspaces-LKM/`（`--fuzz=0`）；两个模块参数均为只读 bool（`0444`）且默认 `false`/`0`——默认激活保持 `ds_userns_idmap_binds=1`、`ds_fuse_child_passthrough=0`、`ds_userns_overlayfs=0`，禁用时行为与 `v1.3.1` 一致且零运行时开销；`bin/ds-userns-on` 新增 `--fuse-passthrough` / `--overlayfs` 与 `DS_FUSE_PASSTHROUGH=1` / `DS_USERNS_OVERLAYFS=1` 显式 opt-in（`mode=standby` 下会先卸载零 hook 驻留载荷再以 `activate=1` 重载）；严格 kCFI 未新增任何豁免，新增导入 `ovl_free_fs` / `ovl_xattr_handlers` 与 g284 BTF 对账 0 漂移；全部离线门禁与单元测试通过。

**v1.3.1-antibrick 更新要点**：基于 `v1.3.0` 修复 P0/P1/P2 内核审计缺陷——`live-idmap-binds.c` 补齐 `namespace_sem` + `mount_lock` 写锁与 `MNT_LOCK_*` / 非 `nop_mnt_idmap` 防护（消除并发竞态、引用计数泄漏与 RCU UAF）；`live-fuse-request.c` 改用 `kzalloc` 分配 `struct fuse_backing`；`port618/hooks.c` 拆分 `prepare_trampolines()` 回滚计数器；重新基线化 T54 可选 `FUSE_PASSTHROUGH` 与 `overlayfs` 补丁（默认关闭，0 fuzz / 0 offset，后置校验失败改为直接返回 `-EPERM` 安全卸载）。

**v1.3.0-antibrick 更新要点**：真机原厂 `boot`（`g284`）达成 Droidspaces `v7.6.0` **36/36 全绿**（新增 `idmapped_binds`）；**100% 严格 kCFI**（移除全部 4 处 `DS_KCFI_OPT_OUT` 编译豁免）；集成 **HooKern v2**；合并 **3 项 QEMU KASAN / lockdep 修复**；T54-2 独立可选模块 **`ds_br_netfilter.ko`** 源码已开源至 `src/jinghu-optional-adaptation/br-netfilter/`（不随默认 5 件套自动加载）。

**v1.2.9（T55）启动路径强化**：`activate` 改为 `0600` root-only 自定义 `module_param_cb`（`standby | active | failed`）；`mode=standby` 时开机 L0 预检后保留零 hook 载荷驻留，点「运行」写 `1` 即原地晋升 L1（免二次 15 s `KallRecon` 扫描；内核拒绝/旧版/`failed` 自动回退传统 `insmod activate=1`）；trampoline 120 字预写入移至 `stop_machine` 之前；`fini_seq_pidns` 经 8 字节生成审计保留 kprobe。

**GKI 6.18 离线防砖门禁**（`scripts/`）：

- `scripts/verify-ko-gki618.sh <module.ko>... [--symvers FILE]` 统一执行：
  1. 仓库原有 `antibrick/tools/audit-kcfi.py`（函数对齐 / typeid 检查）；
  2. 内置（vendored，MIT）`UniOHOS/gki-sdk` 的 `gki-kcfi-ko-gate`：`.gnu.linkonce.this_module == 0x680`、零 ARM64 GOT 重定位（`311/312` 等）、零未定义弱符号、可选 `--vmlinux` typeid 比对；
  3. `gki-extmodversions-gate.py`：基于 `_elfmod.py` 校验 Linux 6.18 `EXTENDED_MODVERSIONS`（`__version_ext_crcs` / `__version_ext_names`）结构与可选 `Module.symvers` CRC 零漂移；
  4. 可选 `--abi-gate`：调用 `gki-abi-gate` 做完整 ABI/导入符号回归。
- 仓库当前 6 个模块（`droidspaces_ns.ko`、`droid_lkm.ko`、`ds_devtmpfs.ko`、`ds_ip6table_nat.ko`、`ds_macvlan.ko`、`ds_xt_addrtype.ko`）全部通过上述结构/GOT/EXTENDED_MODVERSIONS 门禁；`scripts/tests/test-verify-ko-gki618.sh` 覆盖正常与 GOT/尺寸/CRC/弱符号等负向用例。

## 4. 安装、激活与排障

### 4.1 安装与激活

1. 确认 KernelSU 已就位，`uname -r` 与第 1 节内核串逐字匹配；
2. 若已装另一档模块，**先禁用/卸载**（单后端互斥；稳定档覆盖升级可直接安装，开机时 Gate 7 把关）；
3. KernelSU 管理器 →「模块」→「从本地安装」选择 Release ZIP：增强档 `xring-o1-droidspaces-userns-v35-v1.3.2-antibrick.zip`（本次 Release 仅发布此主包），稳定档仍沿用 `v1.2.9`。安装期只校验、**不加载任何模块**；
4. 按 KernelSU 要求**重启一次**（由 KernelSU 发起，非模块脚本）；
5. **增强档激活**：管理器点「运行」（或 `sh $M/action.sh` / `sh $M/bin/ds-userns-on`，`M=/data/adb/modules/xring_o1_droidspaces_userns`）；稳定档开机自动加载，无需手动激活。可选：安装后执行 `printf 'standby\n' > $M/mode`，开机 L0 预检后保留零 hook 载荷驻留，点「运行」时原地晋升 L1（默认仍为 `mode=l0`）。
   - **T54-1/T54-3 显式 opt-in（默认关闭）**：`sh $M/bin/ds-userns-on --fuse-passthrough`（`ds_fuse_child_passthrough=1`）、`sh $M/bin/ds-userns-on --overlayfs`（`ds_userns_overlayfs=1`），或 `DS_FUSE_PASSTHROUGH=1 DS_USERNS_OVERLAYFS=1 sh $M/bin/ds-userns-on`；不带参数时保持 `ds_userns_idmap_binds=1`、两个 T54 参数均为 `0`。`/sys/module/droidspaces_ns/parameters/` 可只读查看三个 `0444` 参数。

```sh
su
M=/data/adb/modules/xring_o1_droidspaces_userns
sh $M/action.sh            # 三态入口
sh $M/bin/ds-userns-on     # 仅激活
sh $M/bin/ds-userns-on --fuse-passthrough  # 可选：T54-1 FUSE passthrough
sh $M/bin/ds-userns-on --overlayfs         # 可选：T54-3 userxattr-only overlayfs
sh $M/bin/ds-guard status  # 哨兵/熔断/模块驻留状态
sh $M/bin/ds-guard reset   # 熔断后恢复
dmesg | grep 'rstat guard' # 验证 rstat 拦截计数
```

### 4.2 排障要点

- **Anland 桌面**：必须使用 [`collegeming/xring-o3-droidspaces-package` Releases](https://github.com/collegeming/xring-o3-droidspaces-package/releases) 的 **`5.19` 兼容版 `anland-consumer-compat-5.19.apk`**，其他版本无法直接启动桌面（且可能在 `xring_gralloc` 触发 `stride=0`）。
- **异常取证**：冷复位后读取 `/data/vendor/diag/last_kmsg`，结合 `dmesg`、`rstat guard` 计数与 `ds-guard breaker.log` 分析。
- **旧容器 `233/RUNTIME_DIRECTORY`**：`v1.2.6+` 已原生根治；此前打过 drop-in 的旧容器可执行 `bin/ds-fix-container-systemd <容器名> --revert` 清理。稳定档仍可用 `bin/ds-fix-container-systemd <容器名>` 修复。
- **横屏桌面**：`settings put system accelerometer_rotation 0` + `settings put system user_rotation 1`（3200×2136 横屏 stride 满足 Panfrost 64B 对齐）。
- **卸载**：KernelSU 中移除模块，`uninstall.sh` 清理哨兵目录；已载入内核代码需下次开机释放，脚本不会尝试 `rmmod`。
- **3 项 LKM 架构上限（非 bug，需直刷内核）**：`tmpfs` xattr/ACL（`CONFIG_TMPFS_XATTR`/`POSIX_ACL`）、`MEMCG_SWAP`、`nf_tables`（`ds_br_netfilter.ko` 已作为可选伴生模块开源至 `src/jinghu-optional-adaptation/br-netfilter/`）。另：宿主 `adb shell` 域受 SELinux 限制不能建 user namespace（容器内不受影响）；`droidspaces_ns` 与 `ds_devtmpfs` 载入后无法 `rmmod`；`rstat` 防护为拦截与计数，根治仍需上游内核补丁。

## 5. 产物、构建与测试

预编译 `.zip` / `.ko` **不进入 git**，统一发布于 GitHub Releases。本次 `v1.3.2-antibrick` Release **仅发布主包**：

| 资产 | SHA-256 |
|---|---|
| `xring-o1-droidspaces-userns-v35-v1.3.2-antibrick.zip` | `63c84bc1fbf3f0c892fe15e07ce9ea14153809cecb66c46e0d29087981873e2d` |

- **源码与构建**：完整 `GPL-2.0` 源码树在 `src/`（`Droidspaces-LKM/`、`droid_lkm/`、`jinghu-*`、`build-inputs/`、`tools/`）；构建命令、ABI / kCFI / BTF / 路径零泄漏检查见 [`docs/BUILD-FROM-SOURCE.md`](docs/BUILD-FROM-SOURCE.md)。
- **测试门禁**：`test-preflight.sh` **87/87**；`test-antibrick.sh` 全量载荷+ZIP 模式 **438 passed / 7 skipped / 0 failed**（SKIP 为 4 个历史 Release 归档与 3 处外部原始 LKM 源码树不在场）；`scripts/tests/test-verify-ko-gki618.sh` **16 passed / 0 skipped / 0 failed**（预置 6 模块真实 `.ko` 冒烟；未预置时 15 passed / 1 skipped / 0 failed）；`test-t53-btf-engine.sh` **22 passed / 1 skipped / 0 failed**；`test-strip-ko.sh` **15/15**；`test-audit-ko-relocs.sh` **13/13**；并对全部 6 个模块通过 `verify-ko-gki618.sh` **6/6**。

## 6. 致谢 / Acknowledgements

**共同作者**：**[PECABOO](https://github.com/PECABOO)**（防砖架构、6.18 kCFI 16B `adrp` 桩、`css_rstat_flush` 防护、`PIDFD_GET_USER_NAMESPACE` 根治与真机验证）与 **[@ayyy7128](https://github.com/ayyy7128)**（玄戒 O1 6.18 `USER_NS` v35 LKM 移植与原始构建基线）。

**上游与生态引用（完整许可证矩阵见 [`THIRD-PARTY-LICENSES.md`](THIRD-PARTY-LICENSES.md) / [`LICENSES.md`](LICENSES.md)）**：

- [Shikochin/Droidspaces-LKM](https://github.com/Shikochin/Droidspaces-LKM)（GPL-2.0，基线 `8c14b35c`）— `droidspaces_ns` 上游实现
- [Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony)（GPL-2.0，`7af2f616`）及 `HooKern`、`KallRecon`、`KernCall`、`Type_info`、`KMSDK` — `droid_lkm` 与打桩基础
- [misaka5202/droidspaces-lkm](https://github.com/misaka5202/droidspaces-lkm) — 多 KMI 与最小侵入面社区参考
- [ravindu644/Droidspaces-OSS](https://github.com/ravindu644/Droidspaces-OSS)（GPL-3.0）— Droidspaces 开源运行时
- [tiann/KernelSU](https://github.com/tiann/KernelSU)（GPL-3.0）— KernelSU LKM 方案
- [UniOHOS/gki-sdk](https://github.com/UniOHOS/gki-sdk)（**MIT**，`084f767e`）— 离线 GKI 6.18 ELF / kCFI / GOT / `EXTENDED_MODVERSIONS` / CRC 门禁（`scripts/gki-sdk/` 保留上游 `LICENSE` 与版权声明）
- [Hi-Jiajun/xiaomi-dijun-devicetree](https://github.com/Hi-Jiajun/xiaomi-dijun-devicetree)（GPL-2.0）— 玄戒 O1 硬件与设备树参考
- [cyanmint/lkm4ctr](https://github.com/cyanmint/lkm4ctr)、[Dere3046/KallRecon](https://github.com/Dere3046/KallRecon)、[SuperTurtleDev/anland](https://github.com/SuperTurtleDev/anland)（GPL-3.0）、[collegeming/xring-o3-droidspaces-package](https://github.com/collegeming/xring-o3-droidspaces-package)、[PECABOO/Droidspaces-Xring-O1](https://github.com/PECABOO/Droidspaces-Xring-O1) — 生态参考与配套
- Linux Kernel / Android 17 GKI `6.18.21`（GPL-2.0-only）— 内核头文件、参考配置与伴随驱动来源

## 7. 目录与许可证

```text
.
├── README.md / README.en.md        # 简体中文默认版 / English edition
├── LICENSE                         # GPL-2.0 全文
├── LICENSES.md                     # 分目录许可证与归属矩阵
├── THIRD-PARTY-LICENSES.md         # 第三方组件许可证与完整上游归属
├── SOURCE-PROVENANCE.md            # 源码溯源
├── patches/                        # 0001–0007 上游回馈补丁 + optional/ (T54 参考补丁，v1.3.2 已内置为默认关闭 opt-in)
├── scripts/                        # verify-ko-gki618.sh、EXTENDED_MODVERSIONS 门禁、gki-sdk/(MIT)、tests/
├── antibrick/                      # ds-preflight(C)、KernelSU 模块脚本/WebUI、打包器与测试
├── src/                            # 完整 GPL-2.0 内核模块源码与可复现构建脚本
└── docs/                           # BUILD-FROM-SOURCE.md、CHANGELOG.md、版本说明
```

本项目以 **GPL-2.0** 发布，详见 [`LICENSE`](LICENSE)；`src/droid_lkm/webui/` 与 `scripts/gki-sdk/` 分别为 MIT；第三方组件归属及 GPL-3.0 独立工具说明见 [`THIRD-PARTY-LICENSES.md`](THIRD-PARTY-LICENSES.md)、[`LICENSES.md`](LICENSES.md) 与 [`SOURCE-PROVENANCE.md`](SOURCE-PROVENANCE.md)。
