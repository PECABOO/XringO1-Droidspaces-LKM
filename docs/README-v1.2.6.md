# 玄戒 O1 Droidspaces USER_NS 防砖增强档 `v1.2.6`

**Authors: PECABOO & @ayyy7128**

面向**小米平板 7 Ultra（`jinghu` / 玄戒 O1）**、原厂 Android 17 / GKI `6.18.21` 内核的
Droidspaces `USER_NS` 防砖增强档 `v1.2.6`。本版本继承 `v1.2.5` 全部能力（真 `USER_NS`、
16 字节 kCFI 桩、`css_rstat_flush` 空指针防护与八道防砖闸门），并新增 **`patches/0006`**
在内核层根治 Ubuntu 26.04 / systemd 259 的 `233/RUNTIME_DIRECTORY` 报错。

---

## 1. `v1.2.6` 相对 `v1.2.5` 修了什么

### 1.1 根因：为何 systemd 259 的 `/proc` 回退救不了 `233/RUNTIME_DIRECTORY`

在原厂 `CONFIG_USER_NS=n` 内核上，systemd v259 对每个声明 `RuntimeDirectory=` /
`StateDirectory=` / `CacheDirectory=` / `LogsDirectory=` / `ConfigurationDirectory=`
的服务都会走以下探测链：

```text
setup_exec_directory()
  -> is_idmapping_supported(target_dir)
     -> userns_acquire_self_root()
        -> pidref_namespace_open_by_type()
           -> pidfd_get_namespace(pidfd, PIDFD_GET_USER_NAMESPACE)
              -> ioctl(0xff09) = -EOPNOTSUPP -> 翻译为 -ENOPKG
```

`-ENOPKG` 不满足 systemd 的 `ERRNO_IS_NEG_NOT_SUPPORTED()` 判据，导致 `/proc/<pid>/ns/user`
回退分支根本不触发，服务直接以 `status=233/RUNTIME_DIRECTORY` 中止。

### 1.2 内核层最小修复（`patches/0006-userns-pidfd-get-user-namespace.patch`）

`droidspaces_ns` 本身已接管 `pidfd_ioctl()`（`ds_pidfd_ioctl()`）且 `src/port618/pidfd.c`
已写好 `case PIDFD_GET_USER_NAMESPACE:`，`v1.2.6` 仅在 `#ifdef DS_USERNS_LIVE` 下做两处最小改动：

1. 将 `PIDFD_GET_USER_NAMESPACE`（cmd 9）纳入 `ds_pidfd_ioctl()` 拦截集合（反汇编分发掩码由
   `0x19` 变为 `0x99`，仅多出 bit 7，不扩大其他 ioctl 攻击面）；
2. 对 `get_user_ns()` 返回值增加 NULL 检查，避免归一化失败时 `to_ns_common(NULL)`（非零偏移
   `+0xd8`）绕过末尾的 `if (!ns_common) return -EOPNOTSUPP;` 守卫。

放行后，systemd 拿到合法的 userns fd，在随后 `mount_setattr(..., MOUNT_ATTR_IDMAP)` 探测时
从原厂内核安全收到 `-EPERM` / `-EINVAL` 并自动优雅回退为普通目录创建，**所有官方上游 rootfs
（Ubuntu 26.04、Fedora 等）开箱即用，无需再手动跑 `ds-fix-container-systemd`**。

### 1.3 静态只读 WebUI（`webroot/index.html`）

本包内含 KernelSU 静态只读状态面板：`webroot/index.html` 单文件（内联 CSS + 内联 JS，无构建步骤、
无 npm 依赖），KernelSU 检测到该文件即为模块提供 WebUI 入口。打开时经 `ksu.exec` 桥发起**一次**
只读查询，之后仅在用户点"刷新"时再查一次，展示：

- 5 个 `.ko` 的驻留状态（`droidspaces_ns` / `ds_xt_addrtype` / `ds_ip6table_nat` / `ds_devtmpfs` / `ds_macvlan`）；
- 熔断哨兵 `armed_seq` / `ok_seq` 计数与判定（`armed > ok` 判红"上次开机中断，post-fs-data 会熔断"）；
- `status.txt` 首行、`disable` 存在性、`breaker.log` 首行；
- `preflight.log` 末 40 行，按 `OK/SKIP/WARN/FAIL/BLOCKED` 着色。

边界（静态可验证）：零外部 CDN、零 `setInterval`/`setTimeout` 轮询、零写操作、
**零 `reboot` / `pkill` / `killall`**，回读内容一律以 `textContent` 渲染（不拼 `innerHTML`）；
页面不读写哨兵计数、不碰 `disable`、不调用 `ds-guard`，恢复路径仍以文档中的 `ds-guard reset` 为准。

---

## 2. 载荷与校验

| 顺序 | 载荷 | 作用 | SHA-256 |
|---|---|---|---|
| 1 | `droidspaces-ns-o1-fuse-pidref-v35-current.ko` | USER_NS 核心 + `rstat` 防护 + **`v1.2.6` `PIDFD_GET_USER_NAMESPACE`** | `4035fd1cb95e974abaffeedc9a6b66c06d53c03a2596a22a918e6c4fe16ad103` |
| 2 | `ds_xt_addrtype-kallrecon-g284-diag.ko` | Docker legacy `addrtype` | `7d14cced4bbaf8eea00834fbed9fc749dcbe159c2abd8ea15af64beb14888e56` |
| 3 | `ds_ip6table_nat.ko` | IPv6 NAT | `bce12832bdad01c20443b924527de71673a4606d935e512b36dbe1f20b120279` |
| 4 | `ds_devtmpfs.ko` | devtmpfs（`[permanent]`） | `db51aec1d59e26d6b0850d70e063282c7089abaeecbef955782a0ea071f00e13` |
| 5 | `ds_macvlan.ko` | macvlan | `f9c81d48e75168c27660f786228af8f0f92ae0a29e7425e75d2f796659f606cb` |

---

## 3. 真机实测验证记录（2026-12-09）

- **测试平台**：原厂 `boot_b`（`6.18.21-android17-5-g284297031c53-abogki553682993-4k`），`panic_on_oops=1` 未关闭；
- **L0 / L1 激活**：安装重启后 L0 预检通过并干净卸载（`entry preflight passed: 155 functions`）；`ds-userns-on` 一次加载 5/5 模块（`stop_machine transaction returned 0`），`droidspaces check` **35/35 = 100%**；
- **内核 `ioctl(0xff09)` 压测**：容器内对 systemd（PID 1）调用 `PIDFD_GET_USER_NAMESPACE` 返回有效 fd、`NS_GET_NSTYPE=0x10000000`（`CLONE_NEWUSER`）、`owner=0`，连续 50 次开/关无异常；`unshare -Ur` 子 userns 连续 20 次开/关无异常；
- **五类目录探针**：无任何 drop-in 的 `ds-v126-probe.service` 同时声明 `Runtime/State/Cache/Logs/ConfigurationDirectory=`，启动即 `ActiveState=active / Result=success / ExecMainStatus=0`；
- **旧容器撤销 drop-in 冷启**：执行 `ds-fix-container-systemd ubuntu2604 --revert`（移除 15 个旧 drop-in 与 tmpfiles）并重启容器后，`systemctl --failed` 为 **0 units**，`journalctl -b` 零 `233/RUNTIME_DIRECTORY` / `238/STATE_DIRECTORY` / `Package not installed` 报错，15 个系统服务全部 `Result=success ExecMainStatus=0`；
- **内核健康**：`dmesg` 真实 `CFI failure` / `Oops` / `BUG:` / `gpu fault` / `0xc070803a` / `sync_file` AVC / `segfault` / `oom` **全 0**；`rstat guard` 正常拦截 935 次 `pos_released_css`（`oops suppressed`）。

---

## 4. 从 `v1.2.5` 升级与旧容器清理

1. 在 KernelSU 管理器中安装 `v1.2.6` 模块包并重启一次；
2. 点击「运行」或执行 `sh /data/adb/modules/xring_o1_droidspaces_userns/bin/ds-userns-on` 激活；
3. 若此前曾对旧容器跑过 `ds-fix-container-systemd`，现在可安全撤销旧 drop-in 并重启容器，恢复原生 systemd 行为：

```sh
su -c "/data/adb/modules/xring_o1_droidspaces_userns/bin/ds-fix-container-systemd <容器名> --revert"
```

> `bin/ds-fix-container-systemd` 仍随模块保留，作为旧容器清理（`--revert`）与极端兼容场景的应急回退工具。
