# 变更日志 / CHANGELOG

**Authors: PECABOO & @ayyy7128**

记录玄戒 O1 Droidspaces 免刷 boot 内核模块工程从 `v1.2.0`（稳定档基线）到 `v1.3.2`（T54-1/T54-3 内置 opt-in 增强档）的完整演进。
所有已封版版本均在真机（原厂 `boot_b`，`panic_on_oops=1` 不作弊）上验证；`v1.2.9-antibrick` 的 T55 真机 L0+L1 行为待协调者验证（本轮打包不触碰平板）。

---

## v1.3.2-antibrick（2026-01-02，T54-1 FUSE passthrough + T54-3 overlayfs userxattr 内置 opt-in 集成）

**范围**：仅增强档（`src/Droidspaces-LKM/`、`antibrick/modules/userns/`、`antibrick/package-antibrick.py`、`antibrick/test-antibrick.sh`、文档与 `patches/optional/` 说明）；稳定档载荷与脚本零改动。已本地打包（未推送、未触碰平板）。

- **T54-1 / T54-3 直接集成进主源码**：`patches/optional/t54-fuse-passthrough-optin.patch` 与 `t54-overlayfs-userxattr-optin.patch` 以 `-p1 --fuzz=0` 零 fuzz 应用于 `src/Droidspaces-LKM/`，新增 `src/userns/live-overlayfs.c` / `overlayfs-original.S` 与 `HOOK_ORIGINAL("ovl_fill_super", ...)`。
  - **默认关闭、零运行时开销**：两个只读 bool 模块参数 `ds_fuse_child_passthrough`（`0444`）与 `ds_userns_overlayfs`（`0444`）均为 BSS 零初始化（`false`/`0`）；关闭时保持 `v1.3.1` 完全一致的 fail-closed 行为（子 userns `FUSE_PASSTHROUGH` 被剥离且 `backing_open` 返回 `-EPERM`；子 userns overlayfs 挂载返回 `-EOPNOTSUPP`）。
  - **opt-in 接口**：`bin/ds-userns-on` 默认保持 `ds_userns_idmap_binds=1`、两个 T54 参数为 `0`，并新增 `--fuse-passthrough` / `--overlayfs` 与 `DS_FUSE_PASSTHROUGH=1` / `DS_USERNS_OVERLAYFS=1`（支持 0/1/true/false 归一化，非法值 fail-closed；`--help` 可用）；`service.sh` 的 L0 预检显式固定两参数为 `0`；`mode=standby` 下若请求 opt-in，`ds-userns-on` 先卸载零 hook 驻留载荷，再在哨兵 arm 后以 `activate=1` 携带请求参数重载（默认无 opt-in 仍走原地晋升）。
- **版本与载荷**：`module.prop` 升级为 `version=v1.3.2-antibrick` / `versionCode=1320`；重建 `droidspaces_ns.ko`（GKI `6.18.21`、clang-21、严格 kCFI、PAC+BTI、`-ffixed-x18`、`-ffile-prefix-map`/`-fmacro-prefix-map`、`nice -n 19 -j4`），`strip-ko.sh` 后 691,152 B，SHA-256 `b3cb1735aa92b1cfe387c90bea7aba1c3194443f0097f56a82fd3c3452e64b9a`，`vermagic` 与 g1d099 参考逐字符一致；新增导入仅 `ovl_free_fs`、`ovl_xattr_handlers`（748→750）。
- **离线门禁**：`verify-ko-gki618.sh`（新载荷 + 4 个伴随模块）全部 PASS（`this_module=0x680`、`got_relocs=0`、`weak_undef=0`、`typeids_in_code=0`、`crc_mismatch=0`、`missing_symvers=0`）；`audit-kcfi.py` 0 misaligned / 0 typeids_in_code；`audit-ko-relocs.sh` clean；`btf-ota-audit.py --baseline g284-vmlinux.btf --ko ...` `drifts=0`（`structs=27 fields=894 funcs=56`，`ovl_free_fs`/`ovl_xattr_handlers` 在 g284 BTF 中匹配）；隐私扫描 0 宿主机路径泄漏；单测 `test-preflight.sh`、`test-antibrick.sh`、`test-verify-ko-gki618.sh`、`test-t53-btf-engine.sh`、`test-strip-ko.sh`、`test-audit-ko-relocs.sh` 全部通过（详见 `V132-BUILD-REPORT.md`）。
- **产物（本地）**：`xring-o1-droidspaces-userns-v35-v1.3.2-antibrick.zip`、`.zip.sha256` sidecar 与 `SHA256SUMS`（3 资产，未发布）。

---

## v1.2.9-antibrick（2026-12-25，T55 启动与热补丁优化：L0→L1 原地晋升、stop_machine 窗口收敛、`fini_seq_pidns` 审计）

**范围**：仅增强档（`antibrick/modules/userns` + `src/Droidspaces-LKM/src/port618`）；稳定档 4 件套与 v1.2.8 逐字节一致。已打包并提交本地 `main`（未推送，待协调者统一发布 `v1.2.9-antibrick` / `stable-nouserns-v1.2.9`，`versionCode=1290`）；真机 L0+L1 行为未在本轮验证（本轮不触碰平板）。

- **`fini_seq_pidns` 保持 kprobe（审计结论：12 字节 < 20 字节）**
  - 用目标 g284 的代码生成条件（6.18.21 源码、`CONFIG_PID_NS=n`、clang 21 `-O2 -mbranch-protection=pac-ret+bti`、无 `CONFIG_FUNCTION_TRACER`）实测编译 `kernel/bpf/task_iter.o`：`fini_seq_pidns` 的函数体只有 `bti c; ret` **8 字节**（`put_pid_ns()` 在无 PID_NS 时是空内联）；g284 kallsyms 中紧随其后的是经 `task_seq_ops` 取址的 `task_seq_start`，其 4 字节 kCFI typeid 被 kallsyms 折入前一个符号，故 `sprint_symbol()` 报告 **12 字节**，`patch_limit(12)=8`——20 字节字面量桩（需 20）与 16 字节 adrp/add/br 桩（需 16）都放不下，只有 8 字节 `bti c; b` 短桩能放下且会顶掉原生 fini。**结论：不转换，保留 kprobe**；结论以注释形式写入 `hooks.c`。
  - 旁证：真机 BTF 含 93 个 `kasan_*` 类型、kallsyms 含 `report_cfi_failure`/`cfi_brk_handler` 且无 `__kcfi_typeid_*`（typeid 是 ABS 符号，不进 kallsyms），与本地 g1d099 构建树配置一致（KASAN=y、CFI 在本地树未开）。
- **`stop_machine` 窗口收敛（`hooks.c`）**
  - 6.18.21 `aarch64_insn_patch_text_nosync()` 每次调用 = `patch_lock` + fixmap 映射（TLBI）+ 写 4 字节 + fixmap 解除（TLBI）+ D-cache clean；`aarch64_insn_patch_text()` 批量接口内部仍是逐字调用同一原语并自带 `stop_machine`，不可嵌套，无收益；`aarch64_insn_copy()` 会**静默忽略写失败**（`text_poke_memcpy` 不检查返回值），不满足 fail-closed；`set_memory_rw()` 等均非 `Module.symvers` 导出符号，且会把整段内核 text 改为可写，比 fixmap 更危险。**保留现有原语**。
  - 实际改动：trampoline（模块 text，12 个 × 10 字 = 120 次写）在 hook 入口替换前不可达，移到 `stop_machine` **之前**写入（`prepare_trampolines()`，失败回填 `brk #0`），事务窗口只承载内核 text 入口替换与 namespace 表更新；回滚路径语义不变。
- **L0→L1 原地晋升（`main.c`）**
  - `activate` 改为 `0600` root-only 自定义 `module_param_cb`：`get` 报告 `standby | active | failed`；insmod 命令行 `activate=0/1`（含无值形式）走传统 init 路径不变。
  - 运行时写 `1`：`capable(CAP_SYS_MODULE)` 门禁 → `mutex` 串行 → `try_module_get()` 钉住模块（rmmod 竞态得 `-EBUSY`，正在卸载的模块拒绝 `-ENODEV`）→ 对已驻留符号表**重新逐项校验**全部 hook 入口（内存表遍历，非二次 KallRecon 扫描）→ PID/IPC 后端初始化 + 核心自测 → `ds_hooks_install()`（内部 `__module_get` 钉住至重启）→ 状态置 `active`。任何失败：后端按 init 失败路径回收、状态锁存 `failed`、模块仍可 rmmod，供脚本层回退到传统 `insmod activate=1`。
  - 新增导入仅 2 个：`kstrtobool`、`try_module_get`（均 `EXPORT_SYMBOL`、`Module.symvers` 有 CRC、g284 kallsyms 存在）；两个回调的 kCFI 前导 typeid 字节级等于真机已验证的 `ds_userns_trace_pid_set/get`（`0xdcf05a8a` / `0x38f99aad`）。
- **脚本层（`common.sh` / `service.sh` / `ds-userns-on` / `action.sh` / `customize.sh`）**
  - 新增可选 `mode=standby`：开机 L0 预检通过后**保留**零 hook 载荷驻留（可直接 rmmod），`status.txt` 显示 `[待命]`；默认仍为 `mode=l0`（加载→卸载），`off` 不变。
  - `ds-userns-on`：载荷 `standby` 时 `armed_seq` 先 arm → 写 `1` → 校验内核报 `active` **且** `/proc/modules` 引用计数 ≥ 1（已钉住）→ 继续 `insmod` 其余 4 个模块 → `ok_seq` 确认；`failed`/旧版 `N`/未知 → 先 rmmod（零 hook，内核对已激活模块会以 EBUSY 拒绝）再走传统 `insmod activate=1`；`active` → 拒绝。写成功但状态未变（旧载荷无回调）同样判失败，哨兵保持 armed。
  - `action.sh`：「运行」区分 `L0 待命`（走原地晋升）与 `已激活`；`service.sh` 对残留驻留载荷按状态处理（active 不动、standby 在 l0 模式下卸载、其余卸载后走正常流程）。
- **离线门禁**：`verify-ko-gki618.sh` 6/6 PASS（`this_module=0x680`、`got_relocs=0`、`weak_undef=0`、`typeids_in_code=0`、`crc_mismatch=0`、`missing_symvers=0`，CRC 197→199）；`llvm-nm -u` 对比 `d8339aa`：仅新增 `kstrtobool`、`try_module_get`，无移除；用 `src/tools/build-userns-618.sh`（clang-21、`-fsanitize=kcfi`、PAC+BTI）重建 `droidspaces_ns.ko`（11,718,320 B，`a8b677e4e2669f1ef1dc1d4c5522d97a0c1d89c23d7e8f749680c99df3ecbbce`），`src/tools/build-stable-618.sh` 重建 5 个伴随 `.ko` 与 v1.2.8 逐字节一致（证明构建可复现）；`test-preflight.sh` 87/87；`test-antibrick.sh` 全量载荷+ZIP 模式 390 passed / 4 skipped / 0 failed（SKIP 为历史归档包不在场；补齐历史归档后 398 passed / 0 skipped / 0 failed）；`test-verify-ko-gki618.sh` 16 passed / 0 skipped / 0 failed（预置 6 模块真实 `.ko` 冒烟；未预置时 15 passed / 1 skipped / 0 failed）。
- **产物**：`xring-o1-droidspaces-userns-v35-v1.2.9-antibrick.zip`（7,392,192 B，`2964c4754f9537437eab21e0d8145ed18380c5c4e470b12ea81b8779ec9d6ab1`）、`xring-o1-droidspaces-stable-nouserns-v1.2.9-antibrick.zip`（4,687,870 B，`24333c02f399fdb8535aa55645c9b61462bd3cceb9540a0ae1b2ddb576407cb4`），附 `.zip.sha256` sidecar 与 `SHA256SUMS`（2/2 OK）。

---

## v1.2.7-prep（文档与离线门禁升级，载荷字节零改动）

- **集成 `UniOHOS/gki-sdk`（MIT）离线 GKI 6.18 防砖门禁**：在 `scripts/gki-sdk/` 仅内置经逐行审计的纯 Python 最小工具集（`_elfmod.py` 支持 Linux 6.18 `EXTENDED_MODVERSIONS` / `__version_ext_crcs`，`kcfi-ko-gate.py` 校验 `.gnu.linkonce.this_module == 0x680`、零 GOT `311/312` 等重定位与零未定义弱符号，`abi-gate.py` 做离线 CRC/导入符号回归），保留上游 MIT `LICENSE` 与版权声明；新增 `scripts/gki-extmodversions-gate.py` 与统一入口 `scripts/verify-ko-gki618.sh`，同时运行原有 `antibrick/tools/audit-kcfi.py` 与新门禁。
- **6 个模块全部通过离线门禁**：`droidspaces_ns.ko`、`droid_lkm.ko`、`ds_devtmpfs.ko`、`ds_ip6table_nat.ko`、`ds_macvlan.ko`、`ds_xt_addrtype.ko` 均满足 `this_module=0x680`、`got_relocs=0`、`weak_undef=0`、`EXTENDED_MODVERSIONS` 结构完整且对 `Module.symvers` CRC 零漂移。
- **README 拆分**：`README.md` 改为简体中文默认版，`README.en.md` 为英文版，顶部仅保留一处安全警告/免责声明（含锁 BL/不刷分区前提、KernelSU `android17-6.18` `kg5`（玄戒 `6.18.21`）与 `kg6`（`6.18.65`）严格不可混刷、`v1.2.6-antibrick` 双级保护），删除全文重复警告与冗余说明。
- **署名与许可证审计**：确认共同作者为 `PECABOO` 与 `@ayyy7128`；补全 `Shikochin/Droidspaces-LKM`（GPL-2.0）、`Dere3046/_patchHarmony`（GPL-2.0）、`misaka5202/droidspaces-lkm`、`ravindu644/Droidspaces-OSS`（GPL-3.0）、`tiann/KernelSU`（GPL-3.0）、`UniOHOS/gki-sdk`（MIT）、`Hi-Jiajun/xiaomi-dijun-devicetree`（GPL-2.0）等归属；新增 `THIRD-PARTY-LICENSES.md` 并更新 `LICENSES.md`、`LICENSE` 项目声明头与 `SOURCE-PROVENANCE.md`。
- **测试**：`test-preflight.sh` 80/80；`test-antibrick.sh` 全量 284/284（fresh clone 227 passed / 12 skipped / 0 failed）；新增 `scripts/tests/test-verify-ko-gki618.sh` 14/14 并通过 6/6 实际 `.ko` 冒烟。

---

## stable-nouserns-v1.2.6 补丁集（T7-3 + T24，稳定档覆盖升级修复 / 静态只读 WebUI）

**目标**：修复稳定档"旧版 `droid_lkm` 仍在运行 → 覆盖刷入新版"被 Gate 7 误判为双后端冲突而 `exit 16` 中止的问题；并为增强档新增 KernelSU 静态只读状态面板。**载荷字节与内核 hook 面零变化**（稳定档 4 件套与 `stable-v1.2.0` 逐字节相同，增强档 5 件套摘要不变）。

- **T7-3 稳定档覆盖升级 `exit 16` 修复**（`antibrick/modules/stable/customize.sh`）
  - 根因：`ds-preflight` Gate 7（单后端互斥）在 `/proc/modules` 看到 `droid_lkm` 即 `FAIL / DS_E_BACKEND (16)`。安装期本身从不加载模块（`customize.sh` 全文件无 `insmod`），互斥判定真正有意义的时机是"即将加载的那一刻"，即开机 `service.sh`；原实现却让安装期也被该闸门拦死，用户只能先重启再刷；
  - 修复：安装期预检命令行补 `--no-backend-check`，其余闸门（release / BTF / SELinux / `panic_on_warn` / `panic_on_oops` / payload 摘要与空间）全部保留；
  - **`service.sh` 未做任何改动**：其预检调用仍不带该跳过开关，开机加载前的单后端互斥闸门 100% 保留；两档行为就此一致（`userns/customize.sh` 早已采用"安装期跳过 + 开机判定"策略）。
- **T7 回归用例**（`test-antibrick.sh` 7b，3 组 16 项断言）
  - `stable-upgrade-install-preflight`：用最小 KernelSU 安装器宿主真跑 `customize.sh`，`/proc/modules` 预置 `droid_lkm` 时退出 0、捕获真实 argv 断言含 `--no-backend-check`、`preflight.log` 记录 `backend SKIP`、且安装器仍未加载任何模块；
  - `stable-upgrade-gate7-regression`：同一 mock 状态下去掉该开关，**必须** `exit 16` 并输出 `droid_lkm is resident` / `BLOCKED (exit 16)`（把被修的 bug 钉死；实测删掉开关后 5 项立即 FAIL）；
  - `stable-boot-gate7-retained`：开机态预置竞争后端，`service.sh` 退出 0、日志 `ds-preflight refused the load (exit 16)`、`status.txt` 出现"已拦截"、无 `insmod`、无 `disable`，并静态断言 `service.sh` 不含 `--no-backend-check`。
- **T24 KernelSU 静态只读 WebUI**（`antibrick/modules/userns/webroot/index.html`，新增 455 行单文件）
  - 内联 CSS + 内联 JS，无构建步骤、无 npm 依赖；KernelSU 检测到 `webroot/index.html` 即提供 WebUI 入口；
  - 打开时经 `ksu.exec` 桥发起**一次**只读查询，之后仅在用户点"刷新"时再查一次：5 个 `.ko` 驻留状态（同时看 `/proc/modules` 与 `/sys/module/<name>`）、熔断哨兵 `armed_seq`/`ok_seq` 判定（`armed > ok` 判红）、`status.txt` 首行 / `disable` 存在性 / `breaker.log` 首行、`preflight.log` 末 40 行按 `OK/SKIP/WARN/FAIL/BLOCKED` 着色；附带内核版本、模块目录、`ksud -V`、`mode`；
  - 安全边界（全部静态可验证）：零外部 CDN（无 `http(s)://`、`<script src>`、`<link href>`、`@import`）、零后台常驻（无 `setInterval(` / `setTimeout(` / 轮询 / Web Worker）、只读（查询仅 `grep/cat/head/tail/test/uname`）、**绝不含 `reboot` / `svc power` / `setprop ctl` / `pkill` / `killall`**、不改防黑砖核心（不读写哨兵计数、不碰 `disable`、不调 `ds-guard`）、不可注入（回读内容一律 `textContent`，不拼 `innerHTML`）。
- **打包与用例门禁**：`package-antibrick.py` 新增 `check_webui()`（webroot 只允许 `index.html` 单文件、无 CRLF、必需字段齐全、禁用词 0 命中）与归档内 `webroot/index.html` **0644** 断言；`test-antibrick.sh` 新增 7c（14 项静态断言）并让 `no-restart-commands` 覆盖 webroot；`.gitignore` 补 `**/bin/ds-preflight`、`**/bin/ds-preflight-host`（原规则仅锚定仓库根，打包时 staged 的预编译二进制会漏网）。
- **门禁结果**：`test-antibrick.sh` **284 passed / 0 skipped / 0 failed**（基线 217/8/0；三档口径：fresh clone 227/12/0、外部源码树在场无 `dist/` 247/9/0、全量 284/0/0）；`test-preflight.sh` **80 passed / 0 failed**（`ds-preflight` 源码未改动）。
- **产物**：`xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip`（4,686,625 B，`40a813ad…99c1f652`）、`xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip`（7,380,885 B，`780fa805…863b9e65`），release-bundle 以新增强档 ZIP 重打（`c6975820…f3c4a33c`）；两个归档均二次独立重建 `cmp` 逐字节一致。
- **历史稳定档载荷说明**：旧版预编译 `droid_lkm.ko` 的构建路径披露已从主文档移除；当前 `src/tools/build-stable-618.sh` 默认启用 `-ffile-prefix-map`，重新构建的载荷经检查为 0 宿主机路径泄漏。Release 载荷字节保持不变。

## stable-nouserns-v1.2.6（2026-12-09，稳定档对齐更新 · 纯脚本零内核改动）

**目标**：在不触碰稳定档 4 个 `.ko`（`droid_lkm` 等逐字节不变、仍仅 15 个内核 hook 且开机自动加载）的前提下，让稳定档也能自带一键修复全新 Ubuntu 26.04（systemd 259）`233/RUNTIME_DIRECTORY` 报错的工具，并同步版本号至 `stable-nouserns-v1.2.6`（`versionCode=1260`）。

- **内置 `bin/ds-fix-container-systemd`**：从增强档同步逐字节一致的修复脚本（幂等、`--revert` 可逆），打包器与单测均新增跨档 `cmp` 一致性断言防分叉；
- **补齐 `stable/common.sh` 中的 `ds_droidspaces()`**：支持自动探测运行中容器并执行 `systemd-tmpfiles --create` 与 `systemctl daemon-reload`；
- **修复 `stable/customize.sh` 权限位与提示文案**：在 `set_perm_recursive` 之后为 `bin/ds-guard` 与 `bin/ds-fix-container-systemd` 补齐 `chmod 0755` + `set_perm 0 0 0755`，修正原提示误写 `ds-guard` 仅增强档提供的问题；
- **打包与测试门禁**：`package-antibrick.py` 输出 `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip`（首版 `4,686,103 B`；含 T7-3 修复后为 `4,686,625 B`，字节可复现 SHA-256 `40a813ad…99c1f652`），不再与历史封版 `stable-v1.2.0-antibrick` 产生哈希漂移；`test-antibrick.sh` 全量口径通过 **`250 passed / 0 skipped / 0 failed`**（首版口径；T7-3 + T24 加入后升至 `284/0/0`，见上方补丁集条目）。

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
| [`stable-nouserns-v1.2.6`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.6-antibrick) | `xring-o1-droidspaces-stable-nouserns-v1.2.6-antibrick.zip`（`40a813ad…99c1f652`）+ `.sha256`（`35f91f2d…9386585a`，纯脚本升级零内核改动） |
| [`v1.2.6-antibrick`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.6-antibrick) | `xring-o1-droidspaces-userns-v35-v1.2.6-antibrick.zip`（`780fa805…863b9e65`）+ `.sha256`（`45fc8c2f…2d41fa8d`） |
| [`v1.2.6-antibrick`](https://github.com/PECABOO/XringO1-Droidspaces-LKM/releases/tag/v1.2.6-antibrick) | `xring-o1-droidspaces-userns-v1.2.6-release-bundle.zip`（`c6975820…f3c4a33c`，可直接转发的完整包） |
| `v1.2.5-antibrick` | `xring-o1-droidspaces-userns-v35-v1.2.5-antibrick.zip`（`7d95ab50…b356e`）+ `.sha256` |
| `v1.2.5-antibrick` | `xring-o1-droidspaces-userns-v1.2.5-release-bundle.zip`（可直接转发的完整包） |
| `stable-v1.2.0-antibrick` | `xring-o1-droidspaces-stable-v1.2.0-antibrick.zip`（`3d5abc2a…ba3e44`） |

预编译 `.zip` / `.ko` 不进 git，统一发布在 GitHub Release。

## 兼容内核

- `6.18.21-android17-5-g284297031c53-abogki553682993-4k`
- `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`
