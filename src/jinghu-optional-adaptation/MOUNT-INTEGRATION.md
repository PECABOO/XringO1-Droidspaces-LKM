# 6.18.21 mount namespace 接入边界

本文件对应 `<kernel-src>`（6.18.21 准备树）的实际输入，不使用 6.12 参考代码替代。
2026-12-01 的 `userns-mntlife`、`userns-mnttree` 和 `userns-mntanon` 先以 VM-only
夹具验证了限定范围。2026-12-02 又从同一 6.18.21 准备树移植 `copy_mnt_ns`、
`put_mnt_ns`、`namespace_unlock`、被动引用/RCU 释放与 statmount/listmount 清理，
并接入实体实验模块的全局入口替换。dijun 设备 BTF 原型审计通过；SELinux Enforcing
下的 Alpine 容器 init 探针通过映射、DAC 拒绝、nested/fork/exec 和私有 tmpfs。
该结果仍不覆盖完整 daemon run、长时稳定性或完整 Linux USER_NS 等价性。

## 已生成的空对象实现

从 `fs/namespace.c` 提取 `alloc_mnt_ns`、`inc_mnt_namespaces`、
`dec_mnt_namespaces`、`free_mnt_ns`、`mnt_ns_tree_remove`、
`mnt_ns_release_rcu`、`mnt_ns_release`。仅私有符号重命名、必要的夹具可见性和
分配/最终释放计数。原生输入哈希见 `userns-mntlife/mntlife-origin.json`。

测试夹具不发布 namespace tree，不安装 task，不创建挂载 root。主动引用归零
后验证空对象不含 root/挂载节点，再进入原生 post-emptying free；这是生命周期
原语测试，不能据此声称验证过真实 `put_mnt_ns`/umount_tree 的行为。

## 已验证的真实拓扑夹具

`userns-mnttree` 在私有实验模块中重新编译原生 `copy_mnt_ns`、`put_mnt_ns`、
`namespace_unlock`、树插入/遍历及完整 `statmount/listmount` 区域。所有树操作复用
宿主 `namespace_sem`、`mount_lock`、`unmounted`、`ex_mountpoints`、`emptied_ns`、
`notify_list` 和通知函数。私有 ops 只用于夹具对象，安装回调拒绝 setns。夹具覆盖
多挂载复制、root/pwd 引用迁移、跨 owner slave/locked 规则、配额失败、完整复制后
tree 发布前回滚、nsfs owner FD，以及 stat/listmount 在创建者 cred/mm 离开后持有
最后一个被动引用的清理分支。两次冷启动每轮各 24 次真实树套件通过，ABI 为
43 layouts / 73 prototypes。

验收记录为 `artifacts/userns-progress-20261201-mnttree.json`。严格范围和未覆盖项列于
`MOUNTTREE-STATUS.md`。

匿名树阶段 `userns-mntanon` 从同一准备树精确提取 `get_detached_copy`、
`open_detached_copy` 和 `dissolve_on_fput`。在真实 task 仍位于初始 mount namespace
时，新建子 user namespace 后递归复制两层 tmpfs，owner 按内核原生语义继续来自
`current->nsproxy->mnt_ns->user_ns`。关闭 O_PATH FD 触发 `FMODE_NEED_UNMOUNT`，
共享宿主锁和清理状态卸载 anonymous tree，extra passive 引用延迟 owner 的最终释放。
私有 hook 只分派自己的 ops，其余调用继续进内核原函数。两轮加强回归见
`artifacts/userns-progress-20261201-mntanon.json`。

## 全局入口集成与剩余边界（2026-12-02）

| 实际准备树路径 | 必须保留或补齐的行为 |
| --- | --- |
| `alloc_mnt_ns`、`copy_mnt_ns` | 已接入全局 hooks；复用宿主 mount tree、locks 和 rollback。实机多 namespace clone 与子 mount namespace 创建通过。 |
| `put_mnt_ns`、`namespace_unlock`、`free_mnt_ns` | 已接入完整主动引用、umount_tree、清理队列和 owner 回收路径；直接 clone/fork/退出及 Alpine probe 通过。 |
| `mnt_ns_release`、`mnt_ns_release_rcu`、`mnt_ns_tree_remove` | 已接入共享 host namespace tree 与 passive/RCU 生命周期；10 个入口函数原型与设备 BTF 匹配。 |
| `get_detached_copy`、`open_detached_copy`、`dissolve_on_fput` | VM anonymous-tree 夹具仍通过；实际容器的 detached O_PATH/FUSE 工作负载尚未覆盖。 |
| `mount_subtree`、`fsmount`、attach/detach | fs_context/superblock 路径已全局接入且 legacy tmpfs mount 通过；fsmount FD 所有权、mount attach/detach 组合仍未完整验收。 |
| `grab_requested_mnt_ns`、`statmount`、`listmount`、`__free_klistmount_free` | 完整 native query 区域已接到 statmount/listmount syscall hooks，current/ID/FD 路径沿用。实机并发及 32-bit 路径仍未覆盖。 |
| `kernel/nsproxy.c` | clone/unshare/setns/free_nsproxy 的入口已与 USER_NS 实现成组替换；直接逐项 setns 和子 PID fork/exec 通过。 |
| `fs/mount.h` | 使用该树的 cached first/last rbtree 节点、passive 字段和 ns_common 布局，不套用旧版本结构。 |

## 还需完成的验收

空对象阶段已完成两次完整冷启动，既有回归和新 mntlife 用例均通过，namespace
与私有对象归零，初始引用保持 3，无内核异常。此前的回收失败已定位到原生
lazy TLB 保留退出 mm，现通过测试进程在各 CPU 的用户态切换驱动原生释放，
不修改内核引用计数。参见 `USERNS-STATUS.md` 的历史故障说明。

实机已验证一个 user namespace 内的私有 tmpfs mount/unmount，直接 namespace clone
和逐项 setns 后的 fork/exec；仍需压力覆盖多挂载失败回滚、匿名 FD/跨 owner 传播、
创建者退出、stat/listmount 并发查询和所有被动引用最终关闭。初始 namespace 原生
API 回归通过，只能说明宿主路径未被破坏，不能替代子 namespace 长时生命周期测试。

超级块 owner、VFS 身份转换和 SELinux 检查已有全局接入，并在实机子 user namespace
tmpfs 上通过基础权限回归；未覆盖 idmapped mount、所有文件系统类型、FUSE daemon、
完整 bubblewrap/Docker 及长期压力。Droidspaces `run` 子命令后的 AP coldboot 仍待定位；
pstore 为空，设备 modem external ASSERT 同期持续出现，因此尚不能判定原因。USER_NS
setns/namespace ID 和 Android 32-bit ABI 仍需单独验证。
