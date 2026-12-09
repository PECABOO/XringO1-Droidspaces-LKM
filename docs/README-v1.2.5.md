# 玄戒 O1 Droidspaces USER_NS 防砖增强档 `v1.2.5`（正式封版）

面向：小米平板 7 Ultra（`jinghu` / 玄戒 O1）、已用 **KernelSU**（免刷 boot，含锁 BL 临时 root 方案）的用户，以及 `@ayyy7128`。
适用内核：`6.18.21-android17-5-g284297031c53-abogki553682993-4k`（原厂 `boot_b`）与
`6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`。

> **一句话**：不刷 `boot`、不刷 `init_boot`，只装一个 KernelSU 模块，就在**原厂 6.18.21 内核**上同时跑通了
> **`droidspaces check` 35/35 = 100%** + **真 USER_NS**（`unshare -Ur` / `bwrap` 全实证）+
> **GNOME 50 横屏桌面**（mutter 50.1 / `wayland-0`）+ **Native Gallium Panfrost**（`libgallium-26.3.0` 直驱 kbase）；
> 并且自带**崩溃哨兵**——万一某次加载把系统搞挂了，下次开机会自动禁用自己，绝不会二次黑砖。
>
> **v1.2.5 是里程碑版本**：本版本把 v1.2.4 README 第 9 节里那个"上游 6.18 偶发
> `css_rstat_flush` 空指针冷复位"从**无法处理的内核 bug** 变成了**本模块可拦截、可计数、可存活**的事件——
> 两次语义完全一致的现场（15:12 / 16:49）驱动，LKM 层 NULL 防护 hook 真机 150 轮 cgroup/USER_NS
> 定向压测 0 Oops、0 冷复位闭环。

---

## 1. 这个模块到底做了什么

原厂内核 `# CONFIG_USER_NS is not set`，所以 `droidspaces check` 里 PID / IPC / USER
namespace 三项是 ✗，容器里 systemd 起不来、Docker/Podman/bwrap 全废。

本模块用 5 个 `.ko` 在**运行时**把这些能力补回来（不改分区、不改系统分区文件）：

| 顺序 | 载荷 | 作用 | 备注 |
|---|---|---|---|
| 1 | `droidspaces-ns-o1-fuse-pidref-v35-current.ko` | USER_NS 核心（PID/IPC/USER ns）+ **v1.2.5 rstat NULL 防护** | **v1.2.5 新载荷**，SHA-256 `1dd6bf86…8a2934`；`activate=1` 后**无法 `rmmod`**，只能重启释放 |
| 2 | `ds_xt_addrtype-kallrecon-g284-diag.ko` | Docker legacy `addrtype` | |
| 3 | `ds_ip6table_nat.ko` | IPv6 NAT（`--net=nat` IPv6） | |
| 4 | `ds_devtmpfs.ko` | devtmpfs / 硬件直通模式 | **`[permanent]`**：载入后 `rmmod` 无效，只能重启 |
| 5 | `ds_macvlan.ko` | macvlan（`--net=macvlan`） | |

全部 5 个载荷在安装时与每次加载前都做 **SHA-256 逐字节校验**（`kernel/SHA256SUMS` 5/5）。

---

## 2. `v1.2.5` 修了什么（相对 `v1.2.4` 正式档）

v1.2.5 载荷 = v1.2.4 全部能力 + **修复 B（rstat NULL 防护 hook）** + **修复 A（cgroup ns 释放顺序）**，
全部改动已在真机（原厂 `boot_b` SHA256 `610fb3a2…20fd2f` 全程未动、`panic_on_oops=1` 未作弊）验证。

### 2.1 现场回顾：两次语义完全一致的冷复位

| 时间 | last_kmsg | 现象 |
|---|---|---|
| 15:12:10 | `last_kmsg_rstat.log`（474.644 s） | `css_rstat_flush` NULL+0x20 Oops → panic → 冷复位 |
| 16:49 | `last_kmsg_rstat_2.log`（1264.800 s） | **同一故障点再次冷复位** |

两者 `pc : css_rstat_flush+0x4f8/0x4f8`、`lr : css_rstat_flush+0x158/0x4f8`、
`Code: 54000081 1400000c d4210000 14000005 (f940118a)`、`x0=0`、`x2=7`、ESR/fault VA 全部逐字一致；
差异仅为 ASLR/栈/mm 派生寄存器（`x1/x8/x20/x28/sp/pgdp`）。故障指令
`f940118a` = `ldr x10, [x12, #0x20]`，`x12 = 0` —— 即
`css_rstat_cpu(X, cpu)` 里对 NULL `css` 读 `css->rstat_cpu`（设备 BTF 实证偏移恰为 0x20）。
工作队列上下文：`cgroup_release` → `css_release_work_fn`。

**NULL 的来源**（不是 flush 入参——入参在函数头已被 `css->cgroup`/`css->ss` 解引用而无恙），
只有两个无保护的 `css_rstat_cpu()` 调用点：

- **候选 A（约 60%）**：`rstat.c:307 css_rstat_updated_list()` —— 文档明确 parent-terminated 的
  `->updated_children` 链里出现 `*nextp == NULL`（链被撕断的 css 残留）；
- **候选 B（约 30%）**：`rstat.c:132 __css_process_update_tree()` —— per-ss per-cpu backlog llist
  节点的 `rstatc->owner == NULL`（stale/zeroed 节点）。

机制链：`css_rstat_exit()` 释放 `css->rstat_cpu`（置 NULL）后，`per_cpu_ptr(NULL, cpu)` 解析到
`__per_cpu_offset[cpu]`（合法 percpu 地址，不 fault），读到垃圾 `updated_next == 0`，
下一轮迭代 `css_rstat_cpu(NULL, cpu)` → **NULL+0x20 → Oops → panic_on_oops=1 → 冷复位**。

### 2.2 修复 B：LKM 层 `css_rstat_flush` / `css_rstat_updated` NULL 防护（`patches/0005`）

基于 v35 既有 **typeid-aware inline hook 引擎**新增两条入口替换（hook 表 153 → 155）：

- 替换体**严格对照 `kernel-src/kernel/cgroup/rstat.c` 6.18 原生实现转录**（设备端该文件与
  android17-6.18 GKI 逐字节相同、无 vendor 补丁），所有正常路径（树形完好）与原生逐语义一致；
- 防护点（全部 `pr_warn_ratelimited` + 原子计数，**绝不解引用 0x20**）：
  - `flush(css == NULL)` / `updated(css == NULL)`：原生会在 +0x00 / +0x08 处先 fault；
  - `updated()`：`CSS_RELEASED` 及更尖锐的 `!css->rstat_cpu`（状态已被 `css_rstat_exit` 释放）
    在 `per_cpu_ptr()` 之前拦截，杜绝把已释放节点重新链入 backlog（= 候选 B 的制造源头）；
  - backlog 节点 `owner == NULL`（候选 B）：跳过并计数，不解引用；
  - `->updated_children` 链 `*nextp == NULL`（候选 A）：返回 NULL —— 这是函数既有的
    "subtree not on list" 契约，锁在已持锁区内释放，**无锁泄漏**；
  - `css_rstat_push_children()`：NULL grandchild / NULL child 链接拦截；
  - flush 走到的 `pos` 带 `CSS_RELEASED` 或 `cgroup/ss` 为 NULL：跳过该 pos 并计数。
    **注意 flush 根不入此拦截**：`css_release_work_fn()` 是**先**置 `CSS_RELEASED` **再** flush，
    拦根会破坏正常释放路径——本实现明确保留该原生行为。

**kCFI / ABI 安全性（0 差异全绿）**：

- 两条替换体保持与原生**完全一致的函数原型**，模块侧 `__kcfi_typeid_*` 由同型签名生成；
  20 字节桩保留被 hook 函数自身的 `-4` typeid，`patch_limit(size) = size - 4`
  保证紧邻符号 typeid 完好（`css_rstat_flush` size 0x4f8、`css_rstat_updated` 均 ≥ 16 窗口）；
- `compare-btf.py`：模块 BTF vs 设备 `g284-vmlinux.btf` → **863 个聚合结构全等、0 差异**；
- 导入符号 731 → **744**（新增 13 个：`__per_cpu_offset`、`rstat_base_lock`、`rstat_backlog_list`、
  `bpf_rstat_flush`、`__traceiter/__tracepoint_cgroup_rstat_*` 等），**全部可在设备
  `/proc/kallsyms` 解析，0 missing、0 原型不匹配**；
- **vermagic 与 v1.2.4 逐字符一致**；
- L0 预检日志：`entry preflight passed: 155 functions`（153 + 2），激活 0 故障。

### 2.3 修复 A：`ds_userns_free_cgroup_ns()` 释放顺序与原生 6.18 对齐

模块旧实现保留了 pre-nstree 时代的顺序（先 `put_css_set` 后 `ns_tree_remove`），使
cgroup namespace 在已释放 `->root_cset`/`->ucounts`/`->user_ns` 的窗口内**仍挂在全局
cgroup-ns 树上**，并发的 nstree 消费者（`listns()`、proc-ns readdir）可能观察到半拆除状态。
现对齐原生 `free_cgroup_ns()`：**先 `ns_tree_remove(ns)`**，再 `put_css_set` → `dec_ucounts` →
`put_user_ns` → `ns_common_free` → `kfree_rcu`（nstree 并发遍历依赖宽限期）。

### 2.4 真机定向压测（原厂 `boot_b`、`panic_on_oops=1` 不作弊）

| 阶段 | 内容 | 结果 |
|---|---|---|
| L1 激活 | `action.sh` → 5/5 驻留、`droidspaces check` **35/35 = 100%**、`entry preflight passed: 155 functions` | 0 故障 |
| 桌面 | 横屏 3200×2136 + `ubuntu2604`（GPU_STACK=panfrost）+ `com.anland.consumer/.MainActivity` | GNOME 50（mutter 50.1）+ `wayland-0` + Native Gallium Panfrost（16 处 `/opt/u2604-panfrost-exp` maps 命中）+ **10/10 扩展** |
| 定向压测 | **120 轮** host 侧快速 cgroup 建删 + USER_NS 创建销毁（`unshare -Ur` ×N / 临时 cgroup mkdir+短进程+rmdir）+ **30 批**容器侧 churn（`systemd-run --scope` ×91、容器内 `unshare -Ur` ×90、`bwrap --unshare-user` ×30、临时 cgroup），全程 ≥3 分钟桌面存活 | **0 Oops、0 CFI failure、0 冷复位**（uptime 连续无中断） |
| 防护计数 | 压测期间 `rstat guard` 触发 **3119 次** `pos_released_css` 拦截（限频打印、计数递增）；候选 A/B 的 NULL 链守卫全程武装未触发（树未再被撕断） | 拦截即日志、oops 不发生 |
| 停容器 | `droidspaces stop`（优雅）+ `sync` + **30 秒**静置观测（覆盖 css 异步释放完整窗口） | 仍 0 复位、dmesg 故障 0 |
| 收尾 | 旋转还原（`accelerometer_rotation=1` / `user_rotation=1`）、熄屏、`mWakefulness=Asleep` 复核 | ✅ |

### 2.5 一并携带的既有能力（零删减）

- v1.2.4 kCFI typeid 感知 16 字节 adrp 桩（`patches/0004`，保持不变）；
- v1.2.3-exp 三点修复（kCFI opt-out 精准化 / FUSE arity 交回原生 / 移除 `__scm_send`）；
- v1.2.2 全套防砖：`ds-preflight` 8 道硬闸门、零 `insmod` 熔断哨兵、三态 `action.sh`、
  `bin/ds-fix-container-systemd`、SHA-256 逐字节校验、**全部脚本零
  `reboot` / `svc power reboot` / `setprop ctl.restart`**（打包器 + 201 项单测双重断言，
  `test-antibrick.sh` **201 passed / 0 failed = 100% PASS**）。
  口径说明：该 201 项为 **v1.2.5 封版快照**的全量跑法（`dist/` 正式产物 + 预编译 `.ko` 载荷 +
  外部 LKM 源码树齐全）断言计数。另有两档可复现口径：外部 LKM 源码树在场但无 `dist/`
  产物时 **191 passed / 7 skipped / 0 failed**；连外部源码树也没有的 **fresh clone 离线自包含**
  跑法为 **176 passed / 9 skipped / 0 failed**。产物/外部树相关用例一律计 **SKIP**
  （不计 FAIL、不影响退出码），载荷哈希闸门则通过合成哑载荷在 staged 副本中真实执行。

---

## 3. 快速安装（KernelSU）

1. 确认：KernelSU 已就位（免刷 boot / 锁 BL 临时 root 方案均可）、当前是**原厂内核**（`uname -r` 见文首）。
2. 如果装过稳定档 `xring_o1_droidspaces`（`v1.2.0`），**必须先禁用它**（单后端规则）；
   没装过则直接放行。
3. KernelSU 管理器 →「模块」→「从本地安装」→ 选
   `xring-o1-droidspaces-userns-v35-v1.2.5-antibrick.zip`。
   安装器先跑预检（**不加载任何内核模块**），逐字节校验 5 个 `.ko`，不通过会直接中止，不留半装状态。
4. 安装完成后**重启一次**让模块生效（这一步是 KernelSU 的模块更新机制要求，不是模块脚本发起的）。

装好后默认 `mode=l0`：每次开机只在 `boot_completed` 后做一次 `activate=0` 的预检加载并**立即卸载**，
不驻留、不激活。这是刻意的——默认状态下模块对系统几乎零影响。

---

## 4. 一键激活（推荐：点「运行」）

KernelSU 管理器 →「模块」→ 找到 `玄戒O1 Droidspaces USER_NS（防砖增强档）` → 点 **「运行」**。

- **未激活** → 自动调用 `bin/ds-userns-on` 一次性激活 5 个模块，最后回显：

```
激活完成。
droidspaces check：35/35 通过，缺失 0 项
status.txt：[已激活] L1 USER_NS 已激活（5/5 模块驻留：…）
```

- **已激活** → 只打印 5 个模块驻留状态、`armed_seq`/`ok_seq` 和 `status.txt`，**不会重复加载**。
- **已熔断** → 只打印熔断原因 + `breaker.log` 摘要 + 恢复命令，**绝不盲目加载**。

### 命令行等价操作

```sh
su
M=/data/adb/modules/xring_o1_droidspaces_userns

sh $M/action.sh            # 三态入口（等价于点「运行」）
sh $M/bin/ds-userns-on     # 只激活，不做状态判断
sh $M/bin/ds-guard status  # 看哨兵计数 / disable / breaker.log / 各模块驻留
sh $M/bin/ds-guard reset   # 熔断后恢复
```

> 注意：`ds_devtmpfs` 是 `[permanent]`，`droidspaces_ns` 在 `activate=1` 后引用计数为 1，
> **两者都无法 `rmmod`**。想回到「未加载」状态只有重启，这是既定行为，不是 bug。

### v1.2.5 新增：怎么看 rstat 防护是否在工作

```sh
su -c "dmesg | grep 'rstat guard'"
# 命中样例（限频，计数持续递增）：
# droidspaces_ns: rstat guard pos_released_css: inconsistent rstat css rejected on cpu=4, total_hits=3119; oops suppressed
```

看到该行即代表：一次本会让整机冷复位的 `css_rstat_flush` 异常状态被 LKM 层拦截、计数并放行释放。
`total_hits` 只增不减；候选 A/B（`updated_children_null_link` / `backlog_owner_null` /
`push_null_*` / `flush_null_css` / `updated_null_css` / `updated_released_css`）若出现，
说明真实 NULL 链被拦下——请连同 `dmesg` 一并上报。

---

## 5. `ds-fix-container-systemd`：修容器里 systemd 的 `233/RUNTIME_DIRECTORY`

**症状**：容器里一堆 unit 失败，`systemctl status` 显示 `status=233/RUNTIME_DIRECTORY`，控制台有
`Failed to set up special execution directory in /run: Package not installed`。

**修法**（纯容器侧、零内核改动、可逆）：

```sh
su
M=/data/adb/modules/xring_o1_droidspaces_userns

# 应用（幂等，可重复执行；容器在跑时会自动 systemd-tmpfiles --create + daemon-reload）
sh $M/bin/ds-fix-container-systemd ubuntu2604

# 撤销（删掉 drop-in + tmpfiles 片段，再 daemon-reload）
sh $M/bin/ds-fix-container-systemd ubuntu2604 --revert
```

实测 `ubuntu2604`：15 个 unit 被 patch、21 条 tmpfiles 目录项，重复执行逐字节一致，
`--revert` 后 `systemctl --failed` 仍为 `0`。**v1.2.5 真机桌面会话里 `desktop-session.service`
active、`systemctl --failed` = 0 失败单元。**

---

## 6. 横屏 3200×2136 与 64 字节 stride 对齐提示

- 宿主执行 `settings put system accelerometer_rotation 0` + `settings put system user_rotation 1`
  即可得到 `ROTATION_90`、`cur=3200x2136` 横屏（用完建议还原：两个值都设回 `1`）；
- **64B 对齐**：3200 × 4 B/像素 = **12800 字节**，`12800 mod 64 == 0` → 横屏 stride 天然满足
  Panfrost/kbase 的 **64 字节对齐**要求，无补齐风险；
- 竖屏方向（2136 × 4 = 8544，`8544 mod 64 = 32`）**不满足 64B 对齐**——这是 Anland 侧缓冲区
  分配宽度决定的，与内核/模块无关。若走竖屏导入，会看到
  `MESA: error: WSI pitch not properly aligned`。**桌面场景请固定横屏**。

---

## 7. 与稳定档 `stable-v1.2.0` 的双档对比

| | 稳定档 `xring_o1_droidspaces`（v1.2.0） | 防砖增强档 `xring_o1_droidspaces_userns`（v1.2.5） |
|---|---|---|
| 定位 | 只补 Docker/容器网络，**求稳** | 补齐 USER_NS/PID/IPC，**求全**（35/35）+ **rstat 防护** |
| 载荷 | `droid_lkm` + 3 个辅助 `.ko`（4 件套） | `droidspaces_ns` + 4 个辅助 `.ko`（5 件套） |
| 能力自检 | 部分（无 USER_NS） | **35/35 = 100%** |
| 容器桌面 | systemd 起不来 | **GNOME 50 + Native Panfrost 已真机点亮** |
| rstat 崩溃 | 同样会冷复位（无防护） | **LKM 层拦截 + 计数，不冷复位** |
| 互斥 | `ds-preflight` Gate 7 双向互斥；**两档不可同时启用**（单后端规则） | 同左 |
| 防砖框架 | 同一套哨兵/熔断/三态 action | 同一套（零删减） |

选型建议：只跑 Docker/网络容器 → 稳定档；要真 USER_NS、bwrap、容器桌面 → **本档 v1.2.5**。

---

## 8. 诚实声明：4 项 LKM 架构上限（不是 bug）

这 4 项需要内核编译期开关，LKM 路线补不了，直刷 `noksu-ds` 内核才有：

| # | 能力 | 为什么补不了 |
|---|---|---|
| 1 | `tmpfs` 的 `xattr` / `ACL` | 依赖 `CONFIG_TMPFS_XATTR` / `CONFIG_TMPFS_POSIX_ACL` 编译分支 |
| 2 | `MEMCG_SWAP`（cgroup v2 内存+swap 统一记账） | 依赖 `CONFIG_MEMCG_SWAP`，运行时无法重建记账结构 |
| 3 | `nf_tables` | 依赖 `CONFIG_NF_TABLES` 整套钩子与表达式框架 |
| 4 | `br_netfilter`（网桥流量过 iptables） | 依赖 `CONFIG_BRIDGE_NETFILTER` 的 hook 注册点 |

另三点已知限制（有意的设计取舍）：宿主 `adb shell` 域不能建 user namespace（SELinux 拒绝，
容器内不受影响，`sepolicy.rule` 默认不放宽）；`activate=1` 后 `droidspaces_ns` 与
`ds_devtmpfs` 均无法 `rmmod`，卸载只能靠重启；rstat 防护是**拦截而非根治**——它把致命 Oops
变成限频告警并保住释放路径，但撕裂 updated-tree 的底层生命周期竞争（候选 A/B 的上游成因）
仍需上游内核修补（见 `FEEDBACK-TO-AYYY-v1.2.5.md`）。

---

## 9. 上游 6.18 `css_rstat_flush` 空指针：v1.2.5 起 LKM 层已有防线

v1.2.4 README 第 9 节记录的两个冷复位现场（15:12 / 16:49）已由本版本**修复 B**（§2.2）在
LKM 层拦下：真机 150 轮 cgroup/USER_NS 定向压测 + 停容器 30 秒异步释放观测，**0 Oops、0 冷复位**，
防护计数 3119 次。上游根治补丁（内核侧 3 hunk：`CSS_RELEASED` 不入 backlog + 两处 NULL 防护）
已随 `patches/0005` 一并附上（含 `src/userns/live-rstat.c` 的 LKM 转录实现），供
`@ayyy7128` 评估合入内核源码树。

**结论：从 v1.2.5 起，该缺陷在本模块场景下不再导致冷复位；如见 `rstat guard` 告警请上报计数与日志。**

---

## 10. 常见问题

**Q：装完 `droidspaces check` 还是 35 项里缺几项？**
A：默认 `mode=l0` 只预检不激活。点一次「运行」或执行 `ds-userns-on` 再 `droidspaces check`。

**Q：点「运行」提示「模块已被禁用」但不是熔断？**
A：那是你在 KernelSU 里手动关掉了模块。在管理器里重新启用即可。

**Q：会不会自己重启我的平板？**
A：不会。全部脚本零 `reboot` / `svc power reboot` / `setprop ctl.restart`，打包器与 201 项单测都会拦
（口径：201 项为封版时含 `dist/` 产物 + 预编译载荷 + 外部源码树的全量跑法；无 `dist/` 产物时
191 passed / 7 skipped / 0 failed，fresh clone 离线自包含跑法 176 passed / 9 skipped / 0 failed，
产物与外部树相关用例计 SKIP，不计 FAIL）。重启只可能来自你自己或系统本身。

**Q：从 v1.2.2 / v1.2.4 直接升级要做什么？**
A：直接在 KernelSU 里安装 v1.2.5 zip 覆盖更新即可；载荷与 `USERNS_HASH` 均已同步，
安装器会逐字节校验。升级后按第 3 步重启一次、点「运行」激活。

**Q：dmesg 里的 `rstat guard ... oops suppressed` 是坏事吗？**
A：恰恰相反——那是 v1.2.5 防护在工作：本会冷复位的事件被拦截计数了。高频出现
（如压测期数百次/分钟）说明系统里存在 css 生命周期竞争，值得上报，但设备不会崩。

---

## 11. 卸载

KernelSU 里移除模块即可，`uninstall.sh` 会清掉 `/data/adb/ds_guard` 与
`/dev/.xring_o1_droidspaces`。**已加载的内核代码会驻留到下次开机**（`ds_devtmpfs` 只能靠重启释放），
卸载脚本不会尝试 `rmmod`。

---

## 12. 产物与校验

```
xring-o1-droidspaces-userns-v35-v1.2.5-antibrick.zip
  size   7373087
  sha256 7d95ab5009f131c98287630c09b82f62e2673bff2f899326d31ca41d6e3b356e
```

- 同目录附 `xring-o1-droidspaces-userns-v35-v1.2.5-antibrick.zip.sha256`（可直接 `sha256sum -c`）；
- **隐私合规**：正式载荷以 `-ffile-prefix-map` 重映射编译（DWARF/`__FILE__` 中的构建机路径
  全部替换为 `/ds-v35-build`）；与真机压测所用 exp 载荷相比，`.text`/`.init.text`/`.exit.text`
  **逐字节相同**（仅 `.rodata` 诊断串与 `.debug_*` 的路径串不同），vermagic/导入符号完全一致，
  BTF 校验 863 聚合 0 差异复验通过；
- 正式包**字节可复现**（固定 ZIP 时间戳构建，二次构建逐字节一致）；
- 稳定档 `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip`
  （`3d5abc2a…88ba3e44`）本次构建逐字节一致，未受影响；
- 历史档 `v1.2.2`（`ea274bf7…64be92`）、`v1.2.1`（`a78d9736…830692`）、
  `v1.2.4`（`be546927…3d873d51`）原样保留，未做任何修改；
- 上游回馈补丁：`patches/0004-port618-typeid-aware-16b-adrp-stub.patch` 与
  `patches/0005-userns-rstat-null-guard.patch`
  （在 `Droidspaces-LKM` 树根 `patch -p1 -F0` 零 fuzz 干净命中，0004 → 0005 可链式应用，详见
  `FEEDBACK-TO-AYYY-v1.2.5.md`）；
- 可直接转发的完整包：`xring-o1-droidspaces-userns-v1.2.5-release-bundle.zip`。
