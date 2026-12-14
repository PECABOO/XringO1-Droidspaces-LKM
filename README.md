<a id="top"></a>

# 玄戒 O1 Droidspaces 免刷 boot 内核模块（防砖增强档 v1.2.6 / 稳定档 stable-nouserns-v1.2.6）

**[English Version / 跳转英文版](#english)**

**Authors: PECABOO & @ayyy7128**

> [!IMPORTANT]
> **⚠️ 临时 Root / 提权方案兼容提示（必看）**
>
> 若你在**锁 BL / 临时 Root** 环境下（尤其在小米平板 7 Ultra `jinghu` 机型上）遇到以下问题：点击启动容器后前端日志返回 `exit code: 0` 但按钮立刻弹回「启动」、重装正常但重启后无法启动、或必须开启 `noseccomp` 才能启动但随后出现桌面黑屏/打开应用异常——该问题通常源于**所用的临时 Root 提权方案本身**（例如提权上下文、seccomp 限制或重启后模块策略重放异常），而非本仓库内核模块或容器镜像本体故障。
>
> 经实测，**换用以下酷安帖子中的提权方案即可正常运行**：
> 👉 **[酷安临时 Root 提权方案参考帖](https://www.coolapk.com/feed/75269099?s=NTllNjM4MWIzYjRkYWRnNmIxYWQ2NTh6a1670)**
>
> *注：该链接指向第三方社区帖子，与本项目无任何隶属或背书关系；任何提权/越狱方案均伴随系统与安全风险，请自行甄别并务必先阅读下方完整免责声明。*

> [!CAUTION]
> **⚠️ 重要免责与高风险警示（动手前必读）**
>
> 本项目为**非官方社区技术研究与实验项目**，涉及**运行时内核模块（LKM）注入、内核 inline hook / kprobe / kCFI 打桩、临时 Root / KernelSU 提权及容器底层能力修改**等极高风险操作。**即使本项目内置了防砖预检与熔断机制，也绝不构成“零风险”或“保证不变砖”的承诺。** 使用、编译、刷入、加载或参考本仓库及外部链接的任意内容，均可能导致**设备永久变砖（硬砖/无法开机）、无限重启、系统崩溃、数据永久丢失、保修与 OTA 失效、支付/银行/风控类应用不可用及安全沙箱弱化**。**一切操作后果与损失均由使用者自行承担；严禁在主力机或未备份的重要设备上使用。** 下载或使用本项目即视为完整接受 **[§10 完整免责声明](#10-免责声明)** 的全部条款。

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
  - [10. ⚠️ 免责声明（必读）](#10-免责声明)
  - [11. 许可证](#11-许可证)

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
- **T7-3 稳定档覆盖升级修复（`exit 16` → 安装期不再被 Gate 7 误杀）**：
  `ds-preflight` 的 Gate 7（单后端互斥）在 `/proc/modules` 看到 `droid_lkm` 即 `FAIL / DS_E_BACKEND (16)`，
  而"旧版 `droid_lkm` 仍在运行 → 覆盖刷入新版稳定档"正是升级起点；原 `stable/customize.sh` 安装期未跳过该闸门，
  安装被直接 `abort`，用户只能先重启再刷。现安装期预检补 `--no-backend-check`
  （安装期本身从不 `insmod`，见 `customize.sh` 全文件无该命令），其余闸门（release / BTF / SELinux /
  panic_on_warn / panic_on_oops / payload 摘要与空间）全部保留；**`service.sh` 一行未改**——
  开机加载前的单后端互斥闸门 100% 保留，使两档行为一致于 `userns/customize.sh` 既有策略。
  另加"旧行为必须失败"的负向回归用例，把被修的 bug 钉死；
- **T24 静态只读 WebUI（`userns/webroot/index.html`）**：
  单文件内联 CSS/JS（KernelSU 检测到 `webroot/index.html` 即提供入口），打开时经 `ksu.exec` 桥做**一次**只读查询，
  仅在用户点"刷新"时再查一次。展示 5 个 `.ko` 驻留状态、熔断哨兵 `armed_seq`/`ok_seq` 判定、
  `status.txt`/`disable`/`breaker.log` 与 `preflight.log` 末 40 行着色摘要。
  边界静态可验证：零外部 CDN、零 `setInterval`/`setTimeout` 轮询、零写操作、
  零 `reboot`/`pkill`/`killall`，且回读内容一律用 `textContent` 渲染（不拼 `innerHTML`，不可注入）。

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
  - **`v1.2.6`**：已在内核层原生根治，新容器无需任何额外操作；此前在 `v1.2.5` 打过 drop-in 的旧容器可执行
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
| `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip` | `780fa8056a2d4948edd7fc7073fde95c77cd77fcca29c4cfd5198009863b9e65` |
| `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip.sha256` | `45fc8c2f4dcaee44574aa5579f5cbb8c01e53307d629e98555ad16f02d41fa8d`（`sha256sum -c` 可直接校验上一行） |
| `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip` | `40a813ad3b1b06a4445c73eb57f7e8044de89501d4d14e0fde7e7a0c99c1f652` |
| `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip.sha256` | `35f91f2d63f78f056912c2157f4f6444f535d76ea64ac8c0e90fc62c9386585a`（`sha256sum -c` 可直接校验上一行） |
| `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip`（历史基线保留） | `3d5abc2a5d339bb307ce5e2fc438d4c35287e14f40989d509e45c5a988ba3e44` |
| `xring-o1-droidspaces-userns-v1.2.6-release-bundle.zip` | `c6975820cb9ecb5e76a4745d67f7e44925e6512fe8ac09bf4d42bdc3f3c4a33c` |

> 注：核心载荷 `droidspaces-ns-o1-fuse-pidref-v35-current.ko` SHA-256 为 `4035fd1cb95e974abaffeedc9a6b66c06d53c03a2596a22a918e6c4fe16ad103`。Release 页**不提供**单独的 `SHA256SUMS` 资产，各资产哈希以本表与 Release 正文为准。

增强档正式载荷以 `-ffile-prefix-map` 重映射编译（DWARF/`__FILE__` 构建机路径全部替换为 `/ds-v35-build`），
正式包字节可复现（固定 ZIP 时间戳构建，二次构建逐字节一致）。

> **稳定档载荷构建路径披露（诚实声明）**：稳定档 4 件套中的 `droid_lkm.ko`
> （SHA-256 `8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e`，与 `stable-v1.2.0` **逐字节相同**）
> 由共同作者 @ayyy7128 侧编译，其 `.rodata` 内保留了 3 条 `__bug_table` 引用的 `BUG/WARN` 源文件名
> 形如 `<home>/ayyy/work_k618/src/include/linux/{ucopysize,file_ref,rwsem}.h`。该路径属**已在致谢中公开**的
> 共同作者构建目录（非本机用户目录、非密钥、非交接目录），故作为**已知例外**保留、不改动载荷字节
> （改动会连带变更载荷 SHA-256 与 6 处校验 pin，且无法在禁 adb 前提下重做真机验证）；
> 仓库自身的 `privacy-scan` 断言与 `package-antibrick.py` 的隐私闸门（针对本机用户目录与交接目录名）均 **0 命中**。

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
- **从源码构建**：完整离线编译命令与 ABI / kCFI / BTF / 零路径泄漏验证步骤详见
  **[`docs/BUILD-FROM-SOURCE.md`](docs/BUILD-FROM-SOURCE.md)**。

---

<a id="8-目录结构"></a>
## 8. 目录结构

```
.
├── README.md                     # 本文件（先中文后英文）
├── LICENSE                       # GPL-2.0
├── LICENSES.md                   # 分目录许可证与上游归属矩阵
├── SOURCE-PROVENANCE.md          # 上游基线至 v1.2.6 源码树溯源脉络
├── patches/                      # 上游回馈补丁（-p1 -F0 零 fuzz，0004 → 0005 → 0006 可链式应用）
│   ├── 0001-port618-droid-lkm-mutex.patch
│   ├── 0002-userns-exit-guard-and-ipc-task-assert.patch
│   ├── 0003-fix-load-all-manual.patch
│   ├── 0004-port618-typeid-aware-16b-adrp-stub.patch
│   ├── 0005-userns-rstat-null-guard.patch
│   └── 0006-userns-pidfd-get-user-namespace.patch
├── src/                          # 完整开源内核模块源码与可复现构建脚本（GPL-2.0）
│   ├── Droidspaces-LKM/          # 增强档 droidspaces_ns.ko 完整源码（含 0001–0006 与选择性 DS_KCFI_OPT_OUT）
│   ├── droid_lkm/                # 稳定档 droid_lkm.ko 完整源码（含 deps/ 与 .sdk/）
│   ├── jinghu-adaptation/        # 6.18.21 build-flags.h 与命名空间/入口探针测试
│   ├── jinghu-optional-adaptation/ # 伴随模块源码（devtmpfs / ipv6-nat / macvlan / xt_addrtype）与 QEMU 夹具
│   ├── build-inputs/             # g1d099 参考 .config / Module.symvers / 导入符号表
│   └── tools/                    # build-userns-618.sh / build-stable-618.sh（内置 -ffile-prefix-map）
├── antibrick/                    # 防砖模块工程（纯源码与脚本，无预编译二进制）
│   ├── ds-preflight/             # 8 道预检闸门 C 源码 / Makefile / 测试（test-preflight.sh: 80 passed / 0 failed）
│   ├── modules/stable/           # 稳定档 stable-nouserns-v1.2.6 模块脚本 + bin/（ds-guard、ds-fix-container-systemd；无 action.sh，开机自动加载）
│   ├── modules/userns/           # 增强档 v1.2.6 模块脚本 + bin/（ds-userns-on、ds-guard、ds-fix-container-systemd）
│   │   └── webroot/index.html    # KernelSU 静态只读 WebUI（单文件内联 CSS/JS，零外链 / 零常驻 / 零 reboot）
│   ├── package-antibrick.py      # 打包器（隐私断言 + 零 reboot 断言 + 双档脚本一致断言 + 字节可复现）
│   ├── test-antibrick.sh         # 单测套件（v1.2.6 + stable-nouserns-v1.2.6 实测口径）：① fresh clone 离线自包含 227 passed / 12 skipped / 0 failed；② 外部 LKM 源码树在场、无 dist/ 产物 247 passed / 9 skipped / 0 failed；③ 全量模式（dist/ 产物 + 预编译 .ko + 外部源码树齐全）284 passed / 0 skipped / 0 failed。SKIP＝该环境项不在场，不计 FAIL、不影响退出码
│   └── tools/                    # audit-kcfi.py、ds-exec-directory-fix.sh
└── docs/
    ├── BUILD-FROM-SOURCE.md      # 从源码构建与 ABI / kCFI / BTF 验证指南
    ├── README-v1.2.6.md          # v1.2.6 升级说明与真机验证记录
    ├── README-v1.2.5.md          # v1.2.5 历史封版说明
    └── CHANGELOG.md              # v1.2.0 → v1.2.6 完整演进记录
```

### 完整开源源码树（`src/`）

本仓库现已补充完整内核模块源码与构建脚本（全部遵循 `GPL-2.0`，详见 [`LICENSES.md`](LICENSES.md) 与 [`SOURCE-PROVENANCE.md`](SOURCE-PROVENANCE.md)）：

- `src/Droidspaces-LKM/`：`droidspaces_ns.ko` 增强档完整源码（基于 `Shikochin/Droidspaces-LKM@8c14b35c` 与 `@ayyy7128` 6.18.21 移植，已整合 `patches/0001`–`0006` 及 4 处选择性 `DS_KCFI_OPT_OUT` 注解）；
- `src/droid_lkm/`：`droid_lkm.ko` 稳定档完整源码（基于 `Dere3046/_patchHarmony@7af2f616` 与 `@ayyy7128` 6.18.21 移植，含 `deps/` 与 `.sdk/`）；
- `src/jinghu-adaptation/` 与 `src/jinghu-optional-adaptation/`：6.18.21 `build-flags.h`、伴随模块源码（`ds_devtmpfs`、`ds_ip6table_nat`、`ds_macvlan`、`ds_xt_addrtype`）及 QEMU 分阶段测试夹具；
- `src/build-inputs/` & `src/tools/`：`g1d099` 参考配置/`Module.symvers`/导入表，以及内置 `-ffile-prefix-map` 的通用构建脚本 `build-userns-618.sh` 与 `build-stable-618.sh`（0 宿主机路径泄漏）。

详细编译与 ABI/kCFI/BTF 验证步骤请见 **[`docs/BUILD-FROM-SOURCE.md`](docs/BUILD-FROM-SOURCE.md)**。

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

<a id="10-免责声明"></a>
## 10. ⚠️ 免责声明与风险告知（必读）

> **请务必在下载、编译、安装、加载或参考本仓库任何源码、二进制、脚本、补丁、文档及外部链接之前，完整阅读本免责声明。一旦您获取、使用、传播或依赖本仓库的任意内容，即视为您已充分知悉全部风险、具备相应技术判断能力，并无条件接受本声明的全部条款；如不同意任何一条，请立即停止使用并彻底删除所有相关文件。**

1. **非官方性质与无关联声明**
   本项目纯粹属于个人及社区性质的技术研究、底层学习与开源兼容性实验项目，**与小米集团（Xiaomi）、玄戒（XRING）、ARM、Google、Android、Linux 内核社区、Canonical / Ubuntu、KernelSU、Droidspaces、Anland、酷安及任何软硬件厂商、社区平台或第三方开发者均无任何官方隶属、合作、授权、赞助、认证或背书关系**。文中提及的所有商标、商号、机型名称与软件名称均归各自合法权利人所有。

2. **极高风险操作与软硬件不可逆损坏警示**
   本仓库涉及**运行时加载第三方内核模块（`.ko` / LKM）、内核函数 inline hook / kprobe / syscall 劫持、kCFI / BTI / SCS 底层适配、KernelSU 权限管理、锁 BL 临时 Root 提权环境配合及 Linux 容器运行时底层调整**。此类操作直接作用于操作系统内核态与特权边界，可能引发包括但不限于以下不可逆后果：
   - **设备变砖与无法启动**：包括软砖、无限重启（Bootloop）、触发 AVB / dm-verity 校验失败、无法进入系统甚至无法进入 Fastboot / Recovery 的硬砖（黑砖）；
   - **内核崩溃与系统异常**：Kernel Panic、Oops、kCFI / BTI 异常陷阱、整机冷复位、死机、花屏、黑屏、外设/基带/传感器/Wi-Fi/蓝牙/GPU 失灵；
   - **数据永久丢失**：分区表或文件系统损坏、Android 文件级加密（FBE）密钥失效、容器镜像损坏或系统被迫双清恢复出厂设置，导致个人数据不可恢复；
   - **硬件损耗风险**：异常高负载、调度/温控异常、持续发热或功耗失控导致的电池衰减、屏幕烧屏或硬件寿命缩短甚至物理损坏。

3. **“防砖（Antibrick）”机制的局限性声明（绝不承诺不变砖）**
   本仓库中出现的“防砖”“antibrick”“8 道预检闸门（`ds-preflight`）”“熔断哨兵（`ds-guard`）”“零 `reboot` 铁律”等表述，仅代表开发者在工程实现层面所做的**尽力而为（best-effort）风险缓解与防御性设计**，**绝不构成也不等价于“零风险”“绝对安全”或“保证不会变砖/崩溃”的任何明示或默示保证**。由于设备固件微小差异、未覆盖的内核分支、内存损坏、电量耗尽、其他 KernelSU/Magisk 模块或临时 Root 提权工具冲突、以及使用者误操作等原因，任何防砖机制均可能失效或被绕过。

4. **保修失效、系统更新及风控生态影响**
   获取 Root 权限（含临时 Root / 越狱）、解锁 Bootloader、修改系统或加载第三方内核模块，极有可能导致：**厂商官方保修与售后服务失效、系统 OTA 更新失败或在 OTA 后变砖、TEE / 硬件密钥证明 / Play Integrity / SafetyNet / Widevine L1 降级或失效、以及银行/支付/政务/企业办公（MDM）/反作弊游戏等风控类应用拒绝运行、功能受限或账号被风控封禁**。

5. **第三方提权方案、外部链接与外部组件免责**
   本仓库在说明文档中引用或指向的第三方社区帖子（包括但不限于酷安临时 Root 提权方案链接、酷安原帖）、第三方 APK（如 Anland 兼容版）、第三方内核/容器镜像/工具链及其他开源仓库，均由各自第三方独立发布与维护。**本项目未对任何第三方提权工具、闭源二进制或外链页面的安全性、稳定性、合法性及持续有效性进行审计或担保**；对于外链内容变更、失效、恶意篡改，或因使用第三方提权/软件工具造成的设备损坏、隐私泄露、资金损失或账号风险，本项目及作者不承担任何责任。

6. **安全隔离弱化与生产设备使用禁令**
   Root / 临时 Root、SELinux 规则调整、容器特权模式（如 `noseccomp` / `allow_sandboxing`）以及动态内核补丁均会**不同程度削弱 Android 原生安全沙箱与内核防护边界**。**强烈禁止在主力日常设备、唯一通讯设备、存有未备份重要资料、绑定金融/支付资产或涉及工作商业机密的生产设备上使用本项目。** 动手前请务必自行将全部个人数据及关键分区镜像离线备份至外部存储，并确认自身具备独立救砖与系统恢复能力。

7. **合法合规使用与禁止不当用途**
   本项目仅限用于**合法的个人技术学习、学术研究、开源系统适配与个人合法拥有的设备测试**。**严禁**将本仓库代码、模块或文档用于任何违反使用者所在国家/地区法律法规的活动，严禁用于未授权访问、恶意提权、攻击他人设备、规避数字版权管理（DRM）、绕过反作弊机制、破解软件许可校验或规避任何付费机制。使用者须独自对自身行为的合法性及合规性负责。

8. **按“现状”提供与全面无担保条款（AS IS / NO WARRANTY）**
   在适用法律允许的最大范围内，本仓库提供的全部源代码、补丁、脚本、构建产物、Release 文件、文档、校验值以及作者在 Issues / 讨论区中的任何回复或建议，均严格按**“现状”（AS IS）**及**“现有可用状态”（AS AVAILABLE）**提供，**不附带任何形式的明示、默示或法定担保**，包括但不限于对适销性、特定用途适用性、准确性、完整性、安全性、稳定性、兼容性、无错误/无缺陷、持续可用性及不侵犯第三方权利的担保。作者及贡献者没有义务提供任何技术支持、适配更新、故障排查或救砖协助。

9. **责任完全豁免与全部风险自担**
   在适用法律允许的最大范围内，无论基于合同、侵权（包括过失）、严格责任、产品责任或其他任何法律理论，即便作者及贡献者事先已被告知可能发生此类损害，**作者及所有贡献者均不对因下载、编译、安装、运行、修改、误用、无法使用或依赖本仓库任何内容（及所引用的第三方链接/工具）而直接或间接导致的任何损失承担任何法律或经济赔偿责任**，包括但不限于：设备维修或更换费用、数据丢失或恢复费用、业务或使用中断、利润损失、商誉受损、账号封禁、人身或财产损害以及任何第三方索赔。**使用者的全部操作风险与法律后果完全由使用者本人独立承担。**

10. **知识产权、开源许可与侵权下架通道**
    本仓库自有代码与补丁遵循对应开源许可证，所涉第三方组件与参考资料均遵循其各自上游协议。若任何个人、企业或权利人认为本仓库中的内容、引用链接或衍生描述侵犯其合法权益（包括著作权、商标权或其他合法权利），请通过本仓库 GitHub Issues 提交明确说明与权属证明，我们在核实后将第一时间配合移除或调整。

---

<a id="11-许可证"></a>
## 11. 许可证

本项目以 **GPL-2.0** 发布（与 Linux 内核模块协议一致），详见 [`LICENSE`](LICENSE)、[`LICENSES.md`](LICENSES.md) 与 [`SOURCE-PROVENANCE.md`](SOURCE-PROVENANCE.md)（`LICENSE` 第 11、12 条的「NO WARRANTY / LIMITATION OF LIABILITY」条款同样完全适用）。

---

---

<a id="english"></a>
# XRING O1 Droidspaces No-Flash-Boot Kernel Modules (Antibrick v1.2.6 / Stable stable-nouserns-v1.2.6)

**[中文版本 / Jump to Chinese](#top)**

**Authors: PECABOO & @ayyy7128**

> [!IMPORTANT]
> **⚠️ Temporary-Root / Privilege-Escalation Compatibility Notice (Read First)**
>
> If you are running a **locked-Bootloader / temporary-root** setup (especially on Xiaomi Pad 7 Ultra `jinghu`) and encounter symptoms where starting a container logs `exit code: 0` yet the UI button immediately bounces back to "Start", breaks after a reboot despite working right after reinstall, or requires `noseccomp` only to result in a black desktop screen or broken applications — the cause is typically the **temporary-root privilege-escalation method itself** (e.g., inherited process/seccomp context or incomplete post-reboot module/sepolicy replay) rather than this repository's kernel modules or container image.
>
> Switching to the temporary-root method described in the following community post has been verified to work:
> 👉 **[Coolapk Temporary-Root Method Reference](https://www.coolapk.com/feed/75269099?s=NTllNjM4MWIzYjRkYWRnNmIxYWQ2NTh6a1670)**
>
> *Note: This link points to a third-party community post unaffiliated with this project. All privilege-escalation/rooting tools carry system and security risks — evaluate independently and read the full Disclaimer below before proceeding.*

> [!CAUTION]
> **⚠️ Critical Risk Warning & Disclaimer (Read Before Proceeding)**
>
> This is an **unofficial community research and experimental project** involving **runtime Linux Kernel Module (LKM) injection, inline kernel hooks / kprobes / kCFI stub patching, temporary-root / KernelSU privileges, and low-level container runtime modifications**. **Built-in "antibrick" preflight gates and fuse sentinels are best-effort mitigations only and NEVER guarantee zero risk or immunity from bricking.** Downloading, building, installing, loading, or following anything in this repository or its external links may cause **permanent hardware bricking, bootloops, kernel panics, irreversible data loss, voided warranty, broken OTA updates, broken banking/payment/DRM/anti-cheat apps, and weakened device security**. **You assume 100% of all risks; NEVER use this on a primary/daily-driver device or any device with unbacked-up data.** Using this repository constitutes unconditional acceptance of **[Section 10: Comprehensive Disclaimer](#10-disclaimer)**.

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
  - [10. ⚠️ Comprehensive Disclaimer (Must Read)](#10-disclaimer)
  - [11. License](#11-license)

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
- **T7-3 stable over-the-top upgrade fix (`exit 16` → no longer mis-killed by Gate 7 at install time)**:
  `ds-preflight` Gate 7 (single-backend mutual exclusion) returns `FAIL / DS_E_BACKEND (16)` as soon as
  `/proc/modules` shows `droid_lkm` — yet "old `droid_lkm` still resident → flash the newer stable tier over it"
  *is* the upgrade entry point, and `stable/customize.sh` did not skip that gate at install time, so the
  installer was `abort`ed outright and the user had to reboot first. The install-time preflight now passes
  `--no-backend-check` (the installer never `insmod`s anything — the whole `customize.sh` contains no such
  command), while every other gate (release / BTF / SELinux / panic_on_warn / panic_on_oops / payload digest
  and space) is retained; **`service.sh` is unchanged by a single line**, so the boot-time single-backend gate
  is preserved 100% and both tiers now behave the same way, matching the pre-existing `userns/customize.sh`
  policy. A "the old behaviour must fail" negative regression case pins the bug down;
- **T24 static read-only WebUI (`userns/webroot/index.html`)**:
  a single file with inline CSS/JS (KernelSU exposes an entry as soon as `webroot/index.html` exists).
  Opening it performs **one** read-only query over the `ksu.exec` bridge and queries again only when the
  user presses Refresh. It shows the residency of the 5 `.ko`s, the `armed_seq`/`ok_seq` trip-sentinel verdict,
  `status.txt`/`disable`/`breaker.log`, and the last 40 lines of `preflight.log` with `OK/SKIP/WARN/FAIL/BLOCKED`
  colouring. Its boundaries are statically verifiable: no external CDN, no `setInterval`/`setTimeout` polling,
  zero writes, zero `reboot`/`pkill`/`killall`, and all device-read content is rendered via `textContent`
  (never assembled into `innerHTML`, so it cannot be injected).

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
| `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip` | `780fa8056a2d4948edd7fc7073fde95c77cd77fcca29c4cfd5198009863b9e65` |
| `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip.sha256` | `45fc8c2f4dcaee44574aa5579f5cbb8c01e53307d629e98555ad16f02d41fa8d` (run `sha256sum -c` against the row above) |
| `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip` | `40a813ad3b1b06a4445c73eb57f7e8044de89501d4d14e0fde7e7a0c99c1f652` |
| `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip.sha256` | `35f91f2d63f78f056912c2157f4f6444f535d76ea64ac8c0e90fc62c9386585a` (run `sha256sum -c` against the row above) |
| `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip` (legacy baseline kept) | `3d5abc2a5d339bb307ce5e2fc438d4c35287e14f40989d509e45c5a988ba3e44` |
| `xring-o1-droidspaces-userns-v1.2.6-release-bundle.zip` | `c6975820cb9ecb5e76a4745d67f7e44925e6512fe8ac09bf4d42bdc3f3c4a33c` |

> Note: core payload `droidspaces-ns-o1-fuse-pidref-v35-current.ko` SHA-256 is `4035fd1cb95e974abaffeedc9a6b66c06d53c03a2596a22a918e6c4fe16ad103`. The Release page does **not** publish a separate `SHA256SUMS` asset — the per-asset digests above (matching the Release body) are authoritative.

The enhanced-tier formal payloads are compiled with `-ffile-prefix-map` (all build-machine paths in
DWARF/`__FILE__` remapped to `/ds-v35-build`), and the formal packages are byte-reproducible
(fixed ZIP timestamps; a second build is byte-identical).

> **Stable-tier payload build-path disclosure (honest statement)**: `droid_lkm.ko` — one of the stable
> tier's four payloads (SHA-256 `8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e`,
> **byte-identical** to the one in `stable-v1.2.0`) — was compiled on co-author @ayyy7128's side, and its
> `.rodata` retains three `BUG/WARN` source filenames referenced by `__bug_table`:
> `<home>/ayyy/work_k618/src/include/linux/{ucopysize,file_ref,rwsem}.h`. That path belongs to a co-author
> build directory **already disclosed in the acknowledgements** (it is not a local user directory, not a
> credential, not the hand-off directory), so it is retained as a **known exception** and the payload bytes
> are left untouched (changing them would alter the payload SHA-256 plus 6 verification pins, and no
> on-device re-validation is possible under the no-adb rule). The repository's own `privacy-scan` assertion
> and the `package-antibrick.py` privacy gate (which target the local user directory and the hand-off
> directory name) both report **0 hits**.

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
- **Build from source**: see **[`docs/BUILD-FROM-SOURCE.md`](docs/BUILD-FROM-SOURCE.md)** for
  full reproducible build commands and ABI / kCFI / BTF / zero-path-leak verification steps.

---

<a id="8-repository-layout"></a>
## 8. Repository Layout

```
.
├── README.md                     # this file (Chinese first, then English)
├── LICENSE                       # GPL-2.0
├── LICENSES.md                   # per-directory license & upstream attribution matrix
├── SOURCE-PROVENANCE.md          # upstream-to-v1.2.6 source provenance & lineage
├── patches/                      # upstream-feedback patches (-p1 -F0, zero fuzz; 0004 → 0005 → 0006 chainable)
│   ├── 0001-port618-droid-lkm-mutex.patch
│   ├── 0002-userns-exit-guard-and-ipc-task-assert.patch
│   ├── 0003-fix-load-all-manual.patch
│   ├── 0004-port618-typeid-aware-16b-adrp-stub.patch
│   ├── 0005-userns-rstat-null-guard.patch
│   └── 0006-userns-pidfd-get-user-namespace.patch
├── src/                          # full open-source kernel module tree & reproducible builders (GPL-2.0)
│   ├── Droidspaces-LKM/          # enhanced droidspaces_ns.ko source (0001–0006 + selective DS_KCFI_OPT_OUT)
│   ├── droid_lkm/                # stable droid_lkm.ko source (with vendored deps/ & .sdk/)
│   ├── jinghu-adaptation/        # GKI 6.18.21 build-flags.h & namespace/entry-probe tests
│   ├── jinghu-optional-adaptation/ # companion modules (devtmpfs, ipv6-nat, macvlan, xt_addrtype) & QEMU fixtures
│   ├── build-inputs/             # g1d099 reference .config, Module.symvers & import list
│   └── tools/                    # build-userns-618.sh & build-stable-618.sh (-ffile-prefix-map enabled)
├── antibrick/                    # antibrick module project (sources & scripts only, no prebuilt binaries)
│   ├── ds-preflight/             # 8-gate preflight C sources / Makefile / tests (test-preflight.sh: 80 passed / 0 failed)
│   ├── modules/stable/           # stable-tier stable-nouserns-v1.2.6 module scripts + bin/ (ds-guard, ds-fix-container-systemd; no action.sh, auto-loads at boot)
│   ├── modules/userns/           # enhanced-tier v1.2.6 module scripts + bin/ (ds-userns-on, ds-guard, ds-fix-container-systemd)
│   │   └── webroot/index.html    # KernelSU static read-only WebUI (single file, inline CSS/JS, no CDN / no daemon / no reboot)
│   ├── package-antibrick.py      # packager (privacy + zero-reboot + cross-tier script parity assertions + byte reproducibility)
│   ├── test-antibrick.sh         # unit-test suite (v1.2.6 + stable-nouserns-v1.2.6 counts): (1) fresh offline clone = 227 passed / 12 skipped / 0 failed; (2) external LKM source tree present, no dist/ artifacts = 247 passed / 9 skipped / 0 failed; (3) full mode (dist/ artifacts + prebuilt .ko + external tree) = 284 passed / 0 skipped / 0 failed. SKIP = absent environment item; never a FAIL and never changes exit code
│   └── tools/                    # audit-kcfi.py, ds-exec-directory-fix.sh
└── docs/
    ├── BUILD-FROM-SOURCE.md      # full build & ABI / kCFI / BTF verification guide
    ├── README-v1.2.6.md          # v1.2.6 release notes & on-device verification
    ├── README-v1.2.5.md          # v1.2.5 historical release notes
    └── CHANGELOG.md              # full v1.2.0 → v1.2.6 evolution log
```

### Open-Source LKM Tree (`src/`)

This repository now ships the complete kernel-module source tree and reproducible out-of-tree build scripts (`GPL-2.0`; see [`LICENSES.md`](LICENSES.md) and [`SOURCE-PROVENANCE.md`](SOURCE-PROVENANCE.md)):

- `src/Droidspaces-LKM/`: full `droidspaces_ns.ko` source (`Shikochin/Droidspaces-LKM@8c14b35c` + `@ayyy7128` 6.18.21 port + `patches/0001`–`0006` + 4-TU selective `DS_KCFI_OPT_OUT`);
- `src/droid_lkm/`: full `droid_lkm.ko` source (`Dere3046/_patchHarmony@7af2f616` + `@ayyy7128` 6.18.21 port, including vendored `deps/` and `.sdk/`);
- `src/jinghu-adaptation/` & `src/jinghu-optional-adaptation/`: GKI 6.18.21 `build-flags.h`, companion modules (`ds_devtmpfs`, `ds_ip6table_nat`, `ds_macvlan`, `ds_xt_addrtype`), and staged QEMU VM test fixtures;
- `src/build-inputs/` & `src/tools/`: `g1d099` reference `.config`/`Module.symvers`/import list, plus generalized `-ffile-prefix-map` builders (`build-userns-618.sh`, `build-stable-618.sh`) producing zero host path leaks.

See **[`docs/BUILD-FROM-SOURCE.md`](docs/BUILD-FROM-SOURCE.md)** for full build and ABI/kCFI/BTF verification steps.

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

<a id="10-disclaimer"></a>
## 10. ⚠️ Comprehensive Disclaimer & Risk Disclosure (Must Read)

> **Please read this entire Disclaimer carefully before downloading, compiling, installing, loading, or referencing any source code, binary, script, patch, documentation, or external link in this repository. By accessing, using, redistributing, or relying on any material herein, you confirm that you fully understand all associated risks, possess the technical competence to evaluate them, and unconditionally agree to every term below. If you disagree with any part of this Disclaimer, stop immediately and delete all related files.**

1. **Unofficial Status & Non-Affiliation**
   This repository is an independent, unofficial community research and experimental project. It has **no official affiliation, partnership, authorization, sponsorship, certification, or endorsement from Xiaomi, XRING, ARM, Google, Android, the Linux Kernel community, Canonical / Ubuntu, KernelSU, Droidspaces, Anland, Coolapk, or any hardware/software vendor, platform, or third-party author**. All trademarks, product names, and brand identifiers belong to their respective owners.

2. **Extreme Low-Level Risks & Irreversible Damage**
   This project involves **runtime loading of third-party Linux kernel modules (`.ko` / LKM), inline kernel function hooking, kprobes, syscall interception, kCFI / BTI / SCS low-level adaptation, KernelSU / temporary-root privilege escalation environments, and container runtime modifications**. Operating directly inside kernel space and privilege boundaries can result in severe and irreversible outcomes, including but not limited to:
   - **Permanent bricking / boot failure**: soft bricks, bootloops, AVB / dm-verity verification failures, or hard bricks where even Fastboot / Recovery may become inaccessible;
   - **Kernel crashes & system instability**: Kernel Panics, Oopses, kCFI / BTI traps, sudden cold resets, freezes, black screens, and broken peripherals (modem, sensors, Wi-Fi, Bluetooth, display, GPU);
   - **Permanent data loss**: corrupted partitions or filesystems, invalidated Android File-Based Encryption (FBE) keys, corrupted container images, or forced factory resets causing unrecoverable data loss;
   - **Hardware degradation**: abnormal thermal load, runaway power draw, accelerated battery wear, display burn-in, or permanent hardware damage.

3. **Absolute Limits of "Antibrick" Safeguards (No Guarantee Against Bricking)**
   Terms such as "antibrick", "8 preflight gates (`ds-preflight`)", "fuse sentinel (`ds-guard`)", and "zero-`reboot` iron rule" describe **best-effort defensive engineering mitigations only**. They **do NOT constitute and must NEVER be interpreted as a guarantee of zero risk, total safety, or immunity from bricking or crashes**. Subtle firmware variations, uncovered kernel builds, memory corruption, battery depletion mid-operation, conflicts with other KernelSU/Magisk modules or temporary-root tools, or operator error can bypass any safeguard.

4. **Warranty, OTA, DRM & Banking/Anti-Cheat Impact**
   Rooting (including temporary root), unlocking the Bootloader, modifying system state, or loading third-party kernel modules may **void manufacturer warranty and after-sales service, break OTA system updates (or cause bricks upon OTA), degrade or break TEE / hardware key attestation / Play Integrity / SafetyNet / Widevine L1, and cause banking, payment, government, enterprise MDM, or anti-cheat gaming applications to refuse to run or penalize/ban accounts**.

5. **Third-Party Privilege-Escalation Methods, External Links & Components**
   Any external community posts (including the Coolapk temporary-root reference post and original community threads), third-party APKs (such as Anland compatibility builds), third-party binaries, container images, toolchains, or external repositories linked or mentioned herein are independently created and maintained by their respective third parties. **This project does not audit, control, or endorse the security, legality, integrity, or continued availability of any third-party tool or external link**, and disclaims all responsibility for content changes, link breakage, tampering, device damage, privacy leaks, financial loss, or account penalties resulting from their use.

6. **Weakened Security Boundaries & Production Device Prohibition**
   Root / temporary-root access, SELinux policy adjustments, container privilege flags (such as `noseccomp` or `allow_sandboxing`), and dynamic kernel hooks **significantly reduce Android's native security sandbox and isolation guarantees**. **Do NOT use this project on a primary/daily-driver device, your sole communication device, or any device storing unbacked-up personal data, financial/payment credentials, or confidential work information.** Always maintain complete offline backups of personal data and critical partitions, and ensure you have the capability to independently recover/unbrick your device before proceeding.

7. **Lawful Use & Prohibition of Circumvention**
   This project is intended solely for **lawful personal learning, academic research, open-source compatibility testing, and experimentation on hardware you legally own**. You **must NOT** use any code, module, or documentation herein for unlawful activities, unauthorized access or privilege escalation, attacking third-party devices, circumventing Digital Rights Management (DRM), bypassing anti-cheat protections, or defeating software licensing/payment mechanisms. You are solely responsible for complying with all applicable local laws and vendor terms of service.

8. **Provided "AS IS" — Complete Disclaimer of Warranties**
   TO THE MAXIMUM EXTENT PERMITTED BY APPLICABLE LAW, ALL SOURCE CODE, PATCHES, SCRIPTS, PREBUILT ARTIFACTS, RELEASES, DOCUMENTATION, CHECKSUMS, AND ANY COMMENTS OR SUGGESTIONS IN ISSUES/DISCUSSIONS ARE PROVIDED STRICTLY **"AS IS"** AND **"AS AVAILABLE"**, **WITHOUT WARRANTY OF ANY KIND, EXPRESS, IMPLIED, OR STATUTORY**, INCLUDING BUT NOT LIMITED TO IMPLIED WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE, ACCURACY, COMPLETENESS, SECURITY, STABILITY, COMPATIBILITY, FREEDOM FROM DEFECTS, CONTINUOUS AVAILABILITY, OR NON-INFRINGEMENT. THE AUTHORS AND CONTRIBUTORS HAVE NO OBLIGATION TO PROVIDE TECHNICAL SUPPORT, UPDATES, BUG FIXES, OR UNBRICKING ASSISTANCE.

9. **Complete Limitation of Liability & Assumption of Risk**
   TO THE MAXIMUM EXTENT PERMITTED BY APPLICABLE LAW, IN NO EVENT SHALL THE AUTHORS OR ANY CONTRIBUTORS BE LIABLE UNDER ANY LEGAL THEORY (WHETHER IN CONTRACT, TORT INCLUDING NEGLIGENCE, STRICT LIABILITY, PRODUCT LIABILITY, OR OTHERWISE), EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGES, FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, PUNITIVE, OR CONSEQUENTIAL DAMAGES OR LOSSES ARISING OUT OF OR IN CONNECTION WITH THE DOWNLOAD, COMPILATION, INSTALLATION, EXECUTION, MODIFICATION, MISUSE, INABILITY TO USE, OR RELIANCE ON THIS REPOSITORY OR ANY REFERENCED THIRD-PARTY LINKS/TOOLS — INCLUDING BUT NOT LIMITED TO DEVICE REPAIR OR REPLACEMENT COSTS, DATA LOSS OR RECOVERY COSTS, DOWNTIME, LOST PROFITS, REPUTATIONAL HARM, ACCOUNT BANS, PERSONAL OR PROPERTY DAMAGE, OR THIRD-PARTY CLAIMS. **YOU ASSUME ALL RISKS AND FULL LEGAL AND FINANCIAL RESPONSIBILITY FOR YOUR OWN ACTIONS.**

10. **Intellectual Property, Licensing & Takedown Requests**
    Original code and patches in this repository are licensed under their stated open-source license, and all third-party components or references remain governed by their respective upstream licenses. If any rights holder believes that any material or external reference in this repository infringes their legitimate rights, please contact us via GitHub Issues with clear identification and supporting details, and we will promptly investigate and remove or adjust the relevant content.

---

<a id="11-license"></a>
## 11. License

Released under **GPL-2.0** (consistent with the Linux kernel module licensing), see [`LICENSE`](LICENSE), [`LICENSES.md`](LICENSES.md), and [`SOURCE-PROVENANCE.md`](SOURCE-PROVENANCE.md) (whose "NO WARRANTY" and "LIMITATION OF LIABILITY" clauses in `LICENSE` apply in full alongside Section 10 above).
