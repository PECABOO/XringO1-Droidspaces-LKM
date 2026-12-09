# 变更日志 / CHANGELOG

**Authors: PECABOO & @ayyy7128**

记录玄戒 O1 Droidspaces 免刷 boot 内核模块工程从 `v1.2.0`（稳定档基线）到 `v1.2.6`（防砖增强档）的完整演进。
所有版本均在真机（原厂 `boot_b`，`panic_on_oops=1` 不作弊）上验证。

---

## stable-nouserns-v1.2.6（2026-12-09，稳定档对齐更新 · 纯脚本零内核改动）

**目标**：在不触碰稳定档 4 个 `.ko`（`droid_lkm` 等逐字节不变、仍仅 15 个内核 hook 且开机自动加载）的前提下，让稳定档也能自带一键修复全新 Ubuntu 26.04（systemd 259）`233/RUNTIME_DIRECTORY` 报错的工具，并同步版本号至 `stable-nouserns-v1.2.6`（`versionCode=1260`）。

- **内置 `bin/ds-fix-container-systemd`**：从增强档同步逐字节一致的修复脚本（幂等、`--revert` 可逆），打包器与单测均新增跨档 `cmp` 一致性断言防分叉；
- **补齐 `stable/common.sh` 中的 `ds_droidspaces()`**：支持自动探测运行中容器并执行 `systemd-tmpfiles --create` 与 `systemctl daemon-reload`；
- **修复 `stable/customize.sh` 权限位与提示文案**：在 `set_perm_recursive` 之后为 `bin/ds-guard` 与 `bin/ds-fix-container-systemd` 补齐 `chmod 0755` + `set_perm 0 0 0755`，修正原提示误写 `ds-guard` 仅增强档提供的问题；
- **打包与测试门禁**：`package-antibrick.py` 输出 `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip`（`4,686,103 B`，字节可复现 SHA-256 `67ac2140…561cb37d`），不再与历史封版 `stable-v1.2.0-antibrick` 产生哈希漂移；`test-antibrick.sh` 全量口径通过 **`250 passed / 0 skipped / 0 failed`**（原地无 `dist/` `216/9/0`，fresh clone `196/12/0`）。

## v1.2.6-antibrick（2026-12-09，内核层根治 systemd 259 `233/RUNTIME_DIRECTORY`）

**里程碑**：在 LKM 内核层放行 `PIDFD_GET_USER_NAMESPACE`（cmd 9），彻底消除 Ubuntu 26.04 / systemd 259 容器内所有 `RuntimeDirectory=` / `StateDirectory=` / `CacheDirectory=` / `LogsDirectory=` / `ConfigurationDirectory=` unit 的 `status=233/RUNTIME_DIRECTORY` 报错，官方上游 rootfs 开箱即用，**不再需要手动执行 `ds-fix-container-systemd`**。

- **根治补丁（`patches/0006-userns-pidfd-get-user-namespace.patch`，`-p1 -F0` 零 fuzz）**
  - 根因：systemd v259 `setup_exec_directory()` → `is_idmapping_supported()` → `pidfd_get_namespace(pidfd, PIDFD_GET_USER_NAMESPACE)`。原厂 `CONFIG_USER_NS=n` 内核返回 `-EOPNOTSUPP`，systemd 显式将其翻译为 `-ENOPKG`，不满足 `ERRNO_IS_NEG_NOT_SUPPORTED()` 判据，导致 `/proc/<pid>/ns/user` 回退分支根本不触发；
  - `src/port618/pidfd.c` 两处最小改动（均包裹在 `#ifdef DS_USERNS_LIVE` 下，非 USERNS 构建指令流零变化）：
    1. 将 `PIDFD_GET_USER_NAMESPACE`（cmd 9）纳入 `ds_pidfd_ioctl()` 拦截集合（反汇编分发掩码由 `0x19` 增至 `0x99`，仅新增 bit 7）；
    2. 对已有 `case PIDFD_GET_USER_NAMESPACE:` 的 `get_user_ns()` 返回值增加 NULL 守卫，防止归一化失败时 `to_ns_common(NULL)`（非零偏移 `+0xd8`）击穿末尾 `!ns_common` 保护。
  - **静态与安全门禁**：`0 error / 0 warning`；`__kcfi_typeid_ds_pidfd_ioctl`（`0x2af6cdbb`）、全部 189 个 kCFI typeid、744 个导入符号、`vermagic` 与 `v1.2.5` 完全一致；DWARF 与字符串宿主路径泄漏 0/0（补齐 `KCFLAGS` 与 `KAFLAGS` 前缀映射）；`ds-preflight` 8/8 闸门 `RESULT: OK`。
- **真机全链路实测（原厂 `boot_b`，`panic_on_oops=1`）**：
  - `ksud module install` 刷入实验包重启后，`v1.2.6` 载荷（SHA-256 `4035fd1c…ad103`）通过 30 s 宽限后 L0 预检并干净卸载（`entry preflight passed: 155 functions`）；
  - `ds-userns-on` 一次载入 5/5 模块（`stop_machine transaction returned 0`），`droidspaces check` **35/35 = 100%**；
  - 容器内对 PID 1 调用 `ioctl(pidfd, 0xff09, 0)` 返回有效 userns fd、`NS_GET_NSTYPE=0x10000000`（`CLONE_NEWUSER`）、`owner=0`，连续 50 次开/关无异常；`unshare -Ur` 子 userns 连续 20 次开/关无异常；
  - 新建无任何 drop-in 的 5 目录探针 unit（同时声明 `Runtime/State/Cache/Logs/ConfigurationDirectory=`）直接 `ActiveState=active / Result=success / ExecMainStatus=0`；
  - 执行 `ds-fix-container-systemd ubuntu2604 --revert`（彻底移除旧版 15 个 drop-in 与 tmpfiles）并冷重启容器：`DROPIN_COUNT=0`、`TMPFILES_EXISTS=NO`、`systemctl --failed` 为 **0 units**、`journalctl -b` 零 `233/RUNTIME_DIRECTORY` / `238/STATE_DIRECTORY` / `Package not installed` 报错，原有全部 15 个依赖执行目录的系统服务均 `Result=success ExecMainStatus=0`；
  - `dmesg` 真实 `CFI failure` / `Oops` / `BUG:` / `gpu fault` / `0xc070803a` / `sync_file` AVC / `segfault` / `oom` **全 0**，`rstat guard` 正常拦截 935 次 `pos_released_css`（`oops suppressed`）。
- 载荷 `droidspaces-ns-o1-fuse-pidref-v35-current.ko` SHA-256 `4035fd1cb95e974abaffeedc9a6b66c06d53c03a2596a22a918e6c4fe16ad103`（11,703,144 B）。
- `bin/ds-fix-container-systemd` 继续保留在模块内作为回退手段与旧容器 `--revert` 清理工具。
- 已知说明：本次构建环境未装 `pahole`，未单独重生成旁路 `module.btf`；ABI 一致性由 744 导入符号全等 + 189 kCFI typeid 全等 + 反汇编结构体偏移（`0x900`/`0x90`/`0xd8`）三重证据验证。

## v1.2.5-antibrick（2026-12-08，正式封版）

**里程碑**：把上游 6.18 偶发 `css_rstat_flush` 空指针冷复位从"无法处理的内核 bug"变成"可拦截、可计数、可存活"的事件。

- **修复 B（`patches/0005`）：LKM 层 `css_rstat_flush` / `css_rstat_updated` NULL 防护**
  - v35 typeid-aware inline hook 引擎新增两条入口替换（hook 表 153 → 155）；
  - 替换体严格对照 6.18 原生 `kernel/cgroup/rstat.c` 转录，正常路径逐语义一致；
  - 对 `flush(css==NULL)` / `updated(css==NULL)` / `!css->rstat_cpu`（CSS_RELEASED）/
    backlog 节点 `owner==NULL`（候选 B）/ `->updated_children` 链 `*nextp==NULL`（候选 A）/
    `css_rstat_push_children` NULL 链接 / flush 走到的已释放 `pos` 全部安全拦截，
    `pr_warn_ratelimited` + 原子计数，**绝不解引用 0x20**；
  - flush 根不入拦截（`css_release_work_fn` 先置 CSS_RELEASED 再 flush，拦根会破坏正常释放路径）；
  - 导入符号 731 → 744（+13），设备 `/proc/kallsyms` 全解析 0 missing；
  - `compare-btf.py`：模块 BTF vs 设备 `g284-vmlinux.btf`，863 个聚合结构全等、0 差异。
- **修复 A：`ds_userns_free_cgroup_ns()` 释放顺序与原生 6.18 对齐**
  - 先 `ns_tree_remove(ns)`，再 `put_css_set` → `dec_ucounts` → `put_user_ns` →
    `ns_common_free` → `kfree_rcu`，消除并发 nstree 消费者观察到半拆除状态的窗口。
- **真机定向压测**：120 轮 host 侧 cgroup 建删 + USER_NS 创建销毁 + 30 批容器侧 churn
  （`systemd-run --scope` ×91、容器内 `unshare -Ur` ×90、`bwrap --unshare-user` ×30），
  **0 Oops、0 CFI failure、0 冷复位**；停容器 + 30 秒静置观测仍 0 复位；
  防护计数压测期 `pos_released_css` 拦截 3119 次。
- 携带 v1.2.4 全部能力零删减；`test-antibrick.sh` 201 passed / 0 failed
  （口径：**v1.2.5 封版快照**含 `dist/` 正式产物 + 预编译 `.ko` 载荷 + 外部 LKM 源码树的全量跑法；
  外部源码树在场但无 `dist/` 产物时 191 passed / 7 skipped / 0 failed；fresh clone 离线
  自包含跑法 176 passed / 9 skipped / 0 failed；产物/外部树相关用例计 SKIP，不计 FAIL）。
- 载荷 `droidspaces-ns-o1-fuse-pidref-v35-current.ko` SHA-256 `1dd6bf86…8a2934`。
- 上游回馈：`patches/0004` + `patches/0005` 在 `Droidspaces-LKM` 树根 `-p1 -F0` 零 fuzz，
  0004 → 0005 可链式应用；`patches/0005` 同时附上游内核侧根治 hunk 供评估合入。

## v1.2.4-antibrick（2026-12-08，正式封版）

**里程碑**：根治 v1.2.3 下"容器内进程一访问 `/proc/sys/user/*` 就整机冷复位"的 kCFI typeid 覆盖缺陷。

- **`patches/0004`：6.18 kCFI typeid 感知 16 字节 `adrp` 桩**
  - 20 字节打桩保留被 hook 函数自身的 `-4` typeid，`patch_limit(size) = size - 4`
    保证紧邻符号 typeid 完好；真机 Oops 寄存器证据闭环，修复后 0 次 CFI 失败。
- **GNOME 50 横屏桌面真机点亮**：mutter 50.1 / `wayland-0` / 3200×2136 横屏
  （12800 字节 stride 天然满足 Panfrost 64B 对齐）+ Native Gallium Panfrost（`libgallium-26.3.0` 直驱 kbase）。
- **发现并记录**上游 6.18 `css_rstat_flush` NULL+0x20 两次语义完全一致的冷复位现场（15:12 / 16:49），
  `last_kmsg` 取证闭环，留待 v1.2.5 在 LKM 层拦截。
- 载荷更新：`droidspaces-ns-o1-fuse-pidref-v35-current.ko` SHA-256 `0bcf981e…04b95d`；
  zip `be546927…3d873d51`。

## v1.2.3-exp（2026-12-08，实验档）

三点最小修复（并入 v1.2.4 正式档）：

- kCFI opt-out 精准化（只对必要符号豁免，收窄侵入面）；
- FUSE arity 交回原生（不再覆盖原生回调签名）；
- 移除 `__scm_send` 导入（消除不必要的 kabi 依赖）。

## v1.2.2-antibrick（2026-12-08，正式档）

**里程碑**：完整防砖框架落地，稳定性可自证。

- `ds-preflight` **8 道硬闸门**（C 源码 `antibrick/ds-preflight/`）：安装时与每次加载前
  逐项核对内核 / vermagic / 符号原型 / 载荷 SHA-256 / 双档互斥（Gate 7），任一不通过直接中止；
- `post-fs-data` **零 `insmod` 熔断哨兵**（`bin/ds-guard`）：异常下次开机自动禁用自己，绝不二次黑砖；
- **三态 `action.sh`** 一键激活：未激活→激活 / 已激活→只报状态 / 已熔断→只报原因与恢复命令；
- `bin/ds-fix-container-systemd`：修复容器 systemd `233/RUNTIME_DIRECTORY`
  （15 个 unit patch + 21 条 tmpfiles，幂等可逆，`--revert` 后 `systemctl --failed` = 0）；
- 全部脚本零 `reboot` / `svc power reboot` / `setprop ctl.restart`（打包器 + 单测双重断言）；
- `test-antibrick.sh` 单测体系建立（后续版本演进至 201 项全量口径；fresh clone 离线自包含口径
  为 176 项通过 + 9 项 SKIP）；
- zip `ea274bf7…64be92`。

## v1.2.1-antibrick（2026-12-08，过渡档）

- USER_NS v35 载荷初步定型（`droidspaces-ns-o1-fuse-pidref-v35-current.ko` 前身）；
- 安装器逐字节 SHA-256 校验；zip `a78d9736…830692`。

## v1.2.0-antibrick（2026-12-08，稳定档基线）

**稳定档 `xring_o1_droidspaces` 首发**：只补 Docker / 容器网络，求稳。

- 载荷 4 件套：`droid_lkm` + `ds_devtmpfs` + `ds_ip6table_nat` + `ds_macvlan`；
- 与增强档共用同一套防砖框架（8 道闸门 + 熔断哨兵 + 三态 action，零删减）；
- `ds-preflight` Gate 7 双向互斥：两档不可同时启用（单后端规则）；
- 默认 `mode=l0`：开机 `boot_completed` 后做一次预检加载并立即卸载，不驻留；
- zip `3d5abc2a…88ba3e44`（本仓库 Release `stable-v1.2.0-antibrick` 资产与该构建逐字节一致）。

---

## 发布物索引

| 版本 | 资产 |
|---|---|
| [`stable-nouserns-v1.2.6`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.6-antibrick) | `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip`（`67ac2140…561cb37d`）+ `.sha256`（`14c33f87…71da7ca`，纯脚本升级零内核改动） |
| [`v1.2.6-antibrick`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.6-antibrick) | `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip`（`2ad3d5bd…1f03a3`）+ `.sha256`（`ba08bdea…d4a7fcf`） |
| [`v1.2.6-antibrick`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.6-antibrick) | `xring-o1-droidspaces-userns-v1.2.6-release-bundle.zip`（`2f0733f4…d88de42`，可直接转发的完整包） |
| `v1.2.5-antibrick` | `xring-o1-droidspaces-userns-v35-v1.2.5-antibrick.zip`（`7d95ab50…b356e`）+ `.sha256` |
| `v1.2.5-antibrick` | `xring-o1-droidspaces-userns-v1.2.5-release-bundle.zip`（可直接转发的完整包） |
| `stable-v1.2.0-antibrick` | `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip`（`3d5abc2a…ba3e44`） |

预编译 `.zip` / `.ko` 不进 git，统一发布在 GitHub Release。

## 兼容内核

- `6.18.21-android17-5-g284297031c53-abogki553682993-4k`
- `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`
