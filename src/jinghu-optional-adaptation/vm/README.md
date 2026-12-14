# 同内核 QEMU 输入

本地 inputs 中的 active-boot.img 来自当前实体设备 boot_b 的只读复制。
extract-kernel.py 读取 Android v4 header，提取原始 ARM64 Image，未改镜像。
inputs.json 记录其 SHA256。当前 Image SHA256：
`1a971c836ff10b7f237adb01e2a0e30bfe72e43fb4fe7f460e7a9ad8067c267d`。

boot image 和内核输入不随交付 ZIP 分发。按需在已确认 jinghu 和 _b 的机器复制：

```sh
dd if=/dev/block/by-name/boot_b of=/data/local/tmp/droidspaces-jinghu-adapt/vm-active-boot.img bs=1048576 count=96
```

通过 adb pull 将此普通临时文件拉取到 inputs/active-boot.img，再删除设备临时副本。
不能把该命令反向执行，也无需刷写任何分区。

QEMU 使用 Debian arm64 busybox-static，设备自带的 Android BusyBox 没有可独立
启动此 VM 的 shell。当前使用 Huawei Debian 镜像：

```text
https://repo.huaweicloud.com/debian/pool/main/b/busybox/busybox-static_1.35.0-4+deb12u1+b1_arm64.deb
DEB SHA256 732c9135564fc71337e0e05fb4da4d11e6c28c1834bce3e405e575afef2a52f5
busybox SHA256 61781806ad3650b0b9d2b3fc6971e2bffdca967af1a95375abd0578bafff14fb
```

用 `dpkg-deb -x` 解压到 `$DS_VM_STAGE/busybox-static`（默认 `src/jinghu-optional-adaptation/vm/busybox-static`）。
还需 qemu-system-aarch64、aarch64-linux-gnu-gcc、Python 3。
run-tests.py 自动构造含设备节点的 cpio，无需以 root 在 WSL mknod。

```sh
python3 jinghu-optional-adaptation/vm/extract-kernel.py
python3 jinghu-optional-adaptation/vm/run-tests.py devtmpfs
python3 jinghu-optional-adaptation/vm/run-tests.py userns-core
```

devtmpfs 测试要求设备节点/热插拔通过，并验证普通卸载拒绝。
userns-core 只验证隔离对象，不启用真实沙箱。

## 2026-12-01 USER_NS 实验目标

以下目标始终只允许 `linux,dummy-virt` 和原始设备完整 kernel release，载荷
只保存到 `experiments/`，不放入 KernelSU 日常 ZIP，也不能加载到实体机器。

| 目标 | 已验证范围 | 仍拒绝的范围 |
| --- | --- | --- |
| userns-core | 隔离的 namespace、映射和计数 | 不接真实任务 |
| userns-task | 真实任务凭据、映射和身份切换 | 子 namespace 的 fork/exec 和其他 namespace |
| userns-fork | 普通 fork、pthread、降权继承 | 子 namespace 的 exec 和其他 namespace |
| userns-exec | 普通 exec、mm 引用和 native capability 计算 | set-ID/file-capability exec、其他 namespace |
| userns-fscontext | native fs_context 创建/复制/释放、跨进程 owner 引用 | 子 namespace 的真实文件系统、11 个挂载/切根入口 |
| userns-nsfs | proc user 句柄、owner 查询、FD/引用生命周期 | USER_NS setns 和 ID、子 namespace 的真实文件系统和 12 个挂载/切根入口 |
| userns-mntlife | 原生空 mount namespace 分配/配额/主动及被动引用/RCU 释放，两次冷启动通过，ABI 38/65 | 不发布对象、不接真实挂载树/任务；子 namespace 的挂载和其他 namespace 仍拒绝 |
| userns-mnttree | 真实多挂载 copy/publish/unmount、root/pwd、跨 owner slave/locked、回滚、nsfs owner FD、stat/listmount 被动末引用，两次加强冷启动通过，ABI 43/73 | 不安装 task/nsproxy；子 namespace 的 mount/chroot 入口仍拒绝；anonymous detached/fsmount 与 superblock/VFS owner 未接通 |
| userns-mntanon | native recursive get_detached_copy、O_PATH `FMODE_NEED_UNMOUNT` FD close/dissolve、passive 最终 owner 回收，两次加强冷启动通过，ABI 43/74 | fsmount/superblock owner、attach/detach 和 task/nsproxy 安装未接通；子 namespace 的 mount syscall 仍拒绝 |

从项目根目录，在 Linux / WSL Ubuntu 中依次执行：

```sh
python3 jinghu-optional-adaptation/prepare-userns-fork.py
bash jinghu-optional-adaptation/build-wsl.sh userns-fork
python3 jinghu-optional-adaptation/vm/run-tests.py userns-fork
python3 jinghu-optional-adaptation/prepare-userns-exec.py
bash jinghu-optional-adaptation/build-wsl.sh userns-exec
python3 jinghu-optional-adaptation/vm/run-tests.py userns-exec
python3 jinghu-optional-adaptation/prepare-userns-fscontext.py
bash jinghu-optional-adaptation/build-wsl.sh userns-fscontext
pahole --btf_encode_detached=jinghu-optional-adaptation/artifacts/userns-fscontext-build.btf jinghu-optional-adaptation/vm/experiments/ds_userns_fscontext_test.ko
python3 jinghu-optional-adaptation/audit-userns-task.py jinghu-optional-adaptation/artifacts/userns-fscontext-build.btf --fscontext
python3 jinghu-optional-adaptation/vm/run-tests.py userns-fscontext
python3 jinghu-optional-adaptation/prepare-userns-nsfs.py
bash jinghu-optional-adaptation/build-wsl.sh userns-nsfs
pahole --btf_encode_detached=jinghu-optional-adaptation/artifacts/userns-nsfs-build.btf jinghu-optional-adaptation/vm/experiments/ds_userns_nsfs_test.ko
python3 jinghu-optional-adaptation/audit-userns-task.py jinghu-optional-adaptation/artifacts/userns-nsfs-build.btf --nsfs
python3 jinghu-optional-adaptation/vm/run-tests.py userns-nsfs
```

fork/exec 以八轮身份检查、48 次子进程、pthread 和降权回归作为阶段验收。
fscontext 目标还运行八轮所有权、复制失败、legacy、日志共享、跨 exec FD 和
SCM_RIGHTS 退出后持有测试；同时执行初始 namespace 的真实新旧挂载 API，
验证子 namespace 不能操作继承的宿主上下文。私有对象和 namespace 最终均须为 0。

测试 runner 会拒绝含 BUG/WARNING/Oops/panic 的日志；一次函数返回成功或 uid=0
不能作为通过依据。普通编译的 modpost 未导出符号告警由 VM 专用装载器在 VM
中按 kallsyms 重定位处理，不能因此认为这个实验 ko 可由实体设备普通 insmod 加载。

所有 VM 测试共用 WSL 暂存可执行文件，必须顺序运行。QEMU 默认限时 180 秒，
`userns-mnttree` 加强回归可使用 `--timeout 600`。正常结尾由 init 打印
`DS_<TARGET>_VM_RESULT=0` 后关机。
详细边界、历史故障和后续工作见 `../USERNS-STATUS.md`。

2026-12-01 的 fscontext 最终版本已完成两次独立冷启动。验收记录为
`../artifacts/userns-progress-20261201-fscontext.json`，包含源码、模块与日志哈希。
两次运行各八轮通过，最终 namespace 和私有上下文对象计数均为零。

nsfs 最终版本也已完成两次独立冷启动，各八轮句柄、跨线程/exec、SCM_RIGHTS、
owner 映射和拒绝路径检查通过，最终 namespace 归零，初始引用计数保持 3。
初始 namespace 的 mount/net setns 和原生 namespace ID 查询仍可用；USER_NS
setns（含 root 调用及 type=0）和 ID 查询明确拒绝。新增 syscall 467 的负向测试。
验收记录为 `../artifacts/userns-progress-20261201-nsfs.json`。

`userns-mntlife` 从同树提取 native mount namespace 分配、配额、
free、被动引用和 RCU 释放实现，仅操作未发布的空对象。测试还包含初始 namespace
的 statmount/listmount current/ID/FD 查询；这不等于接通子 namespace 的真实挂载。
首轮曾因 namespace=1 失败。引用观测定位为 lazy TLB 保留已退出 mm
（users=0/count=1），增加等待到 5 秒仍不能解决。共享 helper 现于零对象检查时
让当前测试进程在每个允许 CPU 运行用户态，再恢复 affinity，让原生调度器释放
lazy mm；不提前释放内核引用。仍以单调时钟 5 秒为重试上限，超时明确失败。

修正后两次独立冷启动通过，每次 fscontext/nsfs/mntlife 各五套八轮，最终
namespace、私有上下文和 mount 对象全部为 0，初始引用保持 3。该目标仍不能加入
日常 ZIP，不能写成真实子 namespace 挂载或完整沙箱支持。

从项目根目录顺序执行：

```sh
python3 jinghu-optional-adaptation/prepare-userns-mntlife.py
bash jinghu-optional-adaptation/build-wsl.sh userns-mntlife
pahole --btf_encode_detached=jinghu-optional-adaptation/artifacts/userns-mntlife-build.btf jinghu-optional-adaptation/vm/experiments/ds_userns_mntlife_test.ko
python3 jinghu-optional-adaptation/audit-userns-task.py jinghu-optional-adaptation/artifacts/userns-mntlife-build.btf --mntlife
python3 jinghu-optional-adaptation/vm/run-tests.py userns-mntlife
python3 jinghu-optional-adaptation/vm/run-tests.py userns-mntlife --fscontext-runs 5 --handle-runs 5
```

最终日志：`../artifacts/userns-mntlife-vm-run1.txt` 与 `userns-mntlife-vm-run2.txt`；
验收记录：`../artifacts/userns-progress-20261201-mntlife.json`。
历史失败、引用观测和中途 pending 记录均保留；详见 `../USERNS-STATUS.md`。

真实挂载树复制目标 `userns-mnttree` 从上述 nsfs 阶段派生。初始 namespace 中
创建三层 tmpfs 树，测试多挂载复制、传播属性、失败回滚并核对夹具运行前后的
mountinfo 完全一致。两次冷启动每次 fscontext、nsfs、mntlife、mnttree 各 24 轮，
另测三类查询 syscall 在创建者 cred/mm 消失后的最后被动引用释放。结束时 namespace、
fs_context、空 mount 和真实 mount 对象均归零。

```sh
python3 jinghu-optional-adaptation/prepare-userns-mnttree.py
bash jinghu-optional-adaptation/build-wsl.sh userns-mnttree
pahole --btf_encode_detached=jinghu-optional-adaptation/artifacts/userns-mnttree-build.btf jinghu-optional-adaptation/vm/experiments/ds_userns_mnttree_test.ko
python3 jinghu-optional-adaptation/audit-userns-task.py jinghu-optional-adaptation/artifacts/userns-mnttree-build.btf --mnttree
python3 jinghu-optional-adaptation/vm/run-tests.py userns-mnttree --fscontext-runs 3 --handle-runs 3 --timeout 600
```

验收日志为 `../artifacts/userns-mnttree-vm-run1.txt` 与
`../artifacts/userns-mnttree-vm-run2.txt`，每份各有对应的 `-inputs.json`。哈希和
范围记录在 `../artifacts/userns-progress-20261201-mnttree.json`。当前目标仍没有 task
安装或对子 namespace 开放挂载 syscall。

匿名 detached tree 目标 `userns-mntanon` 由已验收的 real-tree 阶段派生，使用同一棵
6.18.21 准备树中的原生 `get_detached_copy`、`open_detached_copy`、
`dissolve_on_fput`。在子 user namespace 中递归复制嵌套 tmpfs，验证 native owner
遵循继承的 mount namespace、真实 O_PATH FD 关闭 dissolve，以及额外 passive 引用
最终关闭后的释放。首次验证发现 `fget()` 排斥 `FMODE_PATH`，现在以 `fget_raw()`
安全读取 O_PATH FD。两次加强冷启动各执行 24 次完整匿名树关闭测试。

```sh
python3 jinghu-optional-adaptation/prepare-userns-mntanon.py
bash jinghu-optional-adaptation/build-wsl.sh userns-mntanon
pahole --btf_encode_detached=artifacts/userns-mntanon-build.btf vm/experiments/ds_userns_mntanon_test.ko
python3 audit-userns-task.py artifacts/userns-mntanon-build.btf --mntanon
python3 vm/run-tests.py userns-mntanon --fscontext-runs 3 --handle-runs 3 --timeout 600
```

具体日志和输入哈希 receipt 位于 `../artifacts/userns-mntanon-vm-run{1,2}.txt` 及
对应 JSON，验收记录为 `../artifacts/userns-progress-20261201-mntanon.json`。这个目标
尚未覆盖 fsmount superblock owner、attach/detach 或 task/nsproxy 安装。
