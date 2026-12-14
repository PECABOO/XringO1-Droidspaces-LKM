# jinghu / XRING O1 / 6.18.21 Droidspaces LKM 适配

2026-11-28 实机验证，基础 Linux 容器路径已打通。使用准备好的 6.18.21 内核树
`$DS_KERNEL_TREE/{src,build}`，只重新编译外部模块，没有编译或刷入整颗内核。

目标设备：`jinghu`，型号 `25032RP42C`，Android 17，4 KiB 页，KernelSU LKM。
运行内核：`6.18.21-android17-5-g284297031c53-abogki553682993-4k`。
本轮 boot ID：`772177f6-352e-4266-8ac8-bfe75513b273`。
ADB 操作始终显式选择平板序列号，没有操作同时在线的 `dijun` 手机。

## 结果与使用范围

原版 Droidspaces 7.2.0 在本机返回：

```json
{"pid_ns":1,"ipc_ns":1,"requirements_met":1}
```

这是完整检查结果中的三个字段，完整 JSON 在 evidence 记录中。没有改 Droidspaces
二进制、跳过检查或启用 `degrade=1` / `no_fake_ns=1`。

| 已执行项目 | 结果 |
| --- | --- |
| 最小探针：unshare / msgget 接管、原函数透传、卸载 | 通过 |
| 完整模块：基础运行时 BTF 字段 | 63/63 校验通过 |
| 构建与设备 task_struct / thread_info 字段偏移 | 已比较的 222 / 5 个具名字节字段无差异 |
| 外部依赖符号 | 205/205 存在于设备导出表 |
| unshare(CLONE_NEWPID)、fork、两级 PID namespace | 子 namespace 的 init 实际为 PID 1，普通子进程为 PID 2 |
| clone / clone3 的 NEWPID + NEWIPC | 实际 PID 1 / PPID 0 |
| init 退出清理仍存活后代 | 后代宿主 PID 消失 |
| SysV 消息队列、信号量、共享内存 | 不同 IPC namespace 同 key 隔离，宿主数据保持 |
| SEM_UNDO | 子进程退出后信号量恢复 |
| POSIX mqueue | 创建、发送、接收、优先级及 namespace 隔离通过 |
| Droidspaces Alpine 3.22.0 容器 | start、run、stop 通过，网络模式为 none |
| SELinux | 始终 Enforcing |

这是针对上述设备的实验性适配，验证范围是基础 Linux 容器。长期运行、并发压力、32 位
用户态 ABI、NAT、systemd 全套服务、Docker/Podman、硬件/GPU 功能尚未验证。
User namespace、devtmpfs、macvlan 等原先缺失的功能仍未补齐；Droidspaces 普通容器使用
tmpfs /dev，所以本次启动不需要 devtmpfs。此模块不提供 XNU/macOS 支持。

## 核心修改

上游 phDroid 原包能完成初始化和 BTF 校验，但在写 syscall table 时返回 EFAULT。
新增 `syscall_entry=1`：只读系统调用表，取每个槽的原函数地址，通过 kprobe 重定向到模块。
共用地址只装一个探针，再按原系统调用号和 32/64 位 ABI 分发，未接管的调用透传原函数。
每个不同地址使用独立 wrapper/返回探针，避免多个返回探针对同一次调用重复归还模块引用。

补齐了原函数地址发布、部分初始化失败清理、直接安装探针的退出路径，以及 ready 状态发布。
保留原来的 syscall table 模式为默认选项，本机显式使用 `syscall_entry=1 route=2`。
`route=2` 本身不替代 syscall table 接管，必须与新参数配合。

准备树的配置没有启用 shadow call stack，而设备已启用，thread_info 相差 16 字节。
首个完整模块版本虽然通过了上游的 63 项字段检查，但内联 get_task_struct 仍使用了错的
usage 偏移，在 IPC 退出时触发 refcount 告警。该版本已正常卸载并保留记录，未作为成品提供。
最终版本在独立编译头中补齐 CONFIG_SHADOW_CALL_STACK，并保留 x18；task_struct、
thread_info 的上述字段比较及后续退出测试均通过。63 项运行时校验不能代替对内联访问的审计。

构建保留 KCFI、整数类型规范化、PAC/BTI，并确保 __nocfi 注解在这棵准备树配置下生效。
没有修改内核的全局 CFI、SELinux 或探针黑名单。

## 文件

- `artifacts/droid_lkm.ko`：实机验证的最终模块，约 6.6 MB，包含调试信息。
- `load-manual.sh`：检查设备、内核 release 和模块哈希的手动加载脚本。
- `build-wsl.sh`、`build-flags.h`：本机 WSL 构建步骤。
- `entry-probe/`、`entry-test.c`、`namespace-test.c`：探针与实机功能测试源码。
- `jinghu-entry-hooks.patch`：相对上游 7af2f616 的源码补丁。
- `droid-lkm-source.tar.gz`：包括锁定依赖的源码快照，已应用补丁。
- `SHA256SUMS`：交付文件校验和。
- `evidence/`：主要实机检查和容器测试记录的副本。

同级的 `jinghu-6.18.21-droidspaces-lkm-tested.zip` 是普通交付压缩包，包含上述文件，
不是可在 KernelSU 中安装的模块 ZIP。包内保留本目录结构；手动加载前，将
`artifacts/droid_lkm.ko` 与 `load-manual.sh` 复制到设备同一目录。

上游源码：[Dere3046/_patchHarmony](https://github.com/Dere3046/_patchHarmony)，基线提交
`7af2f616a90ba87adfd5214632bcbe8017eab5a2`。SDK 为
`c5f987c769877b13e9608ddcbcf821c09d6c3aa0`；KallRecon `861480f`，Type_info `7182dae`，
KernCall `cdec722`，HooKern `fb54100`，vendorcompat 来自 SDK。源码和依赖保留原许可证。

## 手动加载与回退

当前平板已经加载完整模式，测试容器已停止。无需再次加载。
没有安装 KernelSU 模块 ZIP 或设置开机加载，没有刷分区或重启。

完整模式的 /proc namespace 接口按上游设计持有永久模块引用，因为打开的 nsfs 对象可能
保留模块中的回调。**当前完整模式不能安全 rmmod；下次重启后本次手动加载失效。**
不要强制卸载。诊断参数 `proc_ns=0` 关闭该接口与永久引用，已验证能正常卸载，但
Droidspaces 的检查会因缺少 /proc namespace 路径失败，它不是日常使用模式。

下次需要手动加载时，将 `load-manual.sh` 与最终 `droid_lkm.ko` 放到设备同一目录，执行：

```sh
su -c 'sh /data/local/tmp/droidspaces-jinghu-adapt/load-manual.sh'
su -c 'DS_NO_PROXY=1 /data/local/Droidspaces/bin/droidspaces --json check'
```

**加载后如 App 仍显示“内核不支持”，在 Droidspaces 的主页下拉刷新。** App 按开机 ID
和后端版本缓存能力检查，同一次开机内加载模块不会自动让旧结果失效，仅重新打开 App
仍可能复用旧缓存。2026-11-28 已复现实机缓存中 pid_ns、ipc_ns、requirements_met 为 0，
通过主页下拉刷新后均变为 1，容器页恢复显示已停止的 ds-jinghu-smoke 和启动按钮。
无需清除应用数据或重装，详见 `evidence/app-cache-refresh.md`。

等价加载命令：

```sh
insmod /data/local/tmp/droidspaces-jinghu-adapt/droid_lkm.ko syscall_entry=1 route=2
```

最终模块 SHA-256：
`8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e`。
当前手动脚本锁定此哈希；重新构建后需要重新审计，不能直接替换哈希视为同一已测版本。

## 复现构建

源码目录在 `<repo-root>/src/droid_lkm`。
快照已自带 `.sdk` 和 `deps`，无需重新运行 `fetch-deps`。
使用现有准备树：

```sh
export DS_KERNEL_TREE=/path/to/work_k618
bash src/jinghu-adaptation/build-wsl.sh probe
bash src/jinghu-adaptation/build-wsl.sh main
bash src/jinghu-adaptation/build-wsl.sh tests
```

脚本复制到独立 `$DS_STAGE`（默认 `/tmp/droidspaces-jinghu-adaptation`）构建，生成缺失的 `unistd_64.h`
到独立目录，编译缺失的 `gendwarfksyms` 主机工具到独立目录，选择目标实际具备的
`do_vmi_munmap` 适配单元。没有修改 `$DS_KERNEL_TREE/src` 的配置或用户其他模块工程。
原 Module.symvers 只覆盖部分导出项，因此 modpost 有未列符号警告；本次另行核对了设备
完整导出表且所有 205 个依赖存在，并由普通 insmod 完成真实加载，没有使用 force 选项。
这不是对任意 6.18 设备的 ABI 保证。

## 实机测试根目录

`/data/local/tmp/droidspaces-jinghu-adapt/alpine-rootfs` 保留独立测试 Alpine，
`ds-jinghu-smoke` 保留为已停止的测试容器。自定义 init 仅用于启动/进入/停止验证，
没有安装完整发行版服务。可复测：

```sh
DS_NO_PROXY=1 /data/local/Droidspaces/bin/droidspaces -n ds-jinghu-smoke start
DS_NO_PROXY=1 /data/local/Droidspaces/bin/droidspaces -n ds-jinghu-smoke run -- 'cat /etc/alpine-release; ps'
DS_NO_PROXY=1 /data/local/Droidspaces/bin/droidspaces -n ds-jinghu-smoke stop
```

完整实机记录在研究目录的 `evidence/jinghu-20261128`，其中
`custom-main-proc-enabled.txt`、`custom-task-prefix-audit-2.txt`、
`custom-export-audit.txt`、`custom-lifecycle-final-suite.txt`、
`droidspaces-smoke-start-1.txt`、`droidspaces-smoke-run-stop-1.txt`、
`custom-final-state.txt` 是主要证据，并附在交付包的 `evidence/` 中。
