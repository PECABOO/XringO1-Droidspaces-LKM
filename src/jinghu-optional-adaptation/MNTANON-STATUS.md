# USER_NS 匿名 detached mount tree 夹具

2026-12-01 新增的 `userns-mntanon` 在设备原始 6.18.21 Image 上完成两次独立
冷启动。详细验收范围、模块和输入哈希列于
`artifacts/userns-progress-20261201-mntanon.json`。

夹具从同一准备树精确提取 `get_detached_copy`、`open_detached_copy` 和
`dissolve_on_fput`。前两个静态内核 helper 不在设备 BTF 中，生成器校验准备树
快照 SHA256 后提取并编译原始函数体。公共 `dissolve_on_fput` 的函数原型纳入
设备 BTF 审计。ABI 审计通过 43 个结构布局和 74 个可比函数原型。

匿名树采用现有 `ds_mtt_alloc_mnt_ns` 及私有 namespace operations，但 detached
拓扑由原生 `__do_loopback`、mount clone/copy helpers 创建。真实树操作共用宿主
`namespace_sem`、`mount_lock`、`emptied_ns`、`ex_mountpoints`、`unmounted` 和通知
状态。模块对 `dissolve_on_fput` 做窄分派，只有自有 anonymous ops 的对象进入提取
的原生 dissolve 和共享状态清理路径，其余对象调用内核原函数。额外 passive 引用
在 FD 关闭后保持 namespace owner，最后关闭该引用后对象必须归零。

VM 在宿主 mount namespace 中创建 nested tmpfs，再由已进入子 user namespace 的
进程递归复制两层匿名 mount tree。按 Linux 原生规则，该树 owner 取当前
`nsproxy->mnt_ns->user_ns`。测试进程只新建了 user namespace，仍继承宿主 mount
namespace，所以匿名树由初始 user namespace 持有。夹具核对 root mount、设备号、
无 namespace ID / tree 发布、owner 和引用数。关闭 O_PATH FD 触发真实
`FMODE_NEED_UNMOUNT` 释放，再释放 fixture 的 passive owner reference。每轮
`tree_objects` 必须归零。

首轮检查器用 `fget()` 读取 O_PATH mount FD 时失败，因为内核 `fget()` 排除
`FMODE_PATH`。现已改成 `fget_raw()` 临时持有该 FD，并核实 `fcntl(F_GETFD)` 与
测试 ABI 对齐。当前两份最终冷启动日志各通过 24 轮 fscontext、nsfs、空 mount
lifetime、真实拓扑和匿名树用例，另有 48 次普通 exec、24 个真实树 FD 传递测试，
及 9 个 statmount/listmount 末引用路径。匿名 tree FD 关闭与 passive 最终回收
合计 24 轮。所有 namespace、fs_context、mount 和匿名对象最终归零，初始 mountinfo
一致，无内核异常，QEMU 正常关机。

最终日志为 `artifacts/userns-mntanon-vm-run1.txt` 和
`artifacts/userns-mntanon-vm-run2.txt`，各自配有输入源码、模块、Image、initrd 和
日志哈希 receipt。

从 WSL adaptation 目录复现：

```sh
python3 prepare-userns-mntanon.py
bash build-wsl.sh userns-mntanon
pahole --btf_encode_detached=artifacts/userns-mntanon-build.btf vm/experiments/ds_userns_mntanon_test.ko
python3 audit-userns-task.py artifacts/userns-mntanon-build.btf --mntanon
python3 vm/run-tests.py userns-mntanon --fscontext-runs 3 --handle-runs 3 --timeout 600
```

该目标验证 detached `open_tree` clone 的原生匿名 owner 与 FD close/dissolve。它没有
创建 child-owned `fs_context` superblock，也没有验证 `fsmount`、attach/detach、
task/nsproxy 安装、VFS UID/GID 转换或真正子 namespace mount syscall。完整安全沙箱
仍未形成，不能包装进实体 KernelSU 模块。
