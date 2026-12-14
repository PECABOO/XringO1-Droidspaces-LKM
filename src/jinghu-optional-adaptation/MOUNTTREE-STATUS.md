# USER_NS 真实挂载树夹具（VM-only）

此目标为 `userns-mnttree`，从已验收的 `userns-mntlife` 派生。是否验收通过以
`artifacts/userns-progress-20261201-mnttree.json` 及其两份冷启动日志为准；没有该
验收记录时，只能称为实现/待测，不能当作实体设备支持或可用沙箱。

## 实现边界

- 从实际准备树 `fs/namespace.c` 提取挂载 namespace 分配、复制、树发布、
  最后主动引用释放、unmount 和 RCU/被动引用回收流程。
- 所有真实拓扑操作共用宿主 `namespace_sem`、`mount_lock`、`unmounted`、
  `ex_mountpoints`、`emptied_ns` 和 `notify_list`；没有复制私有挂载锁/队列。
- 使用原生 `copy_tree` / `umount_tree`。夹具创建的是有实际 root、多个 mount
  和 namespace tree ID 的对象，绝非上一阶段的空对象。
- 夹具用专用 namespace operations 释放主动引用，`.install` 始终拒绝。
  可以创建真实 nsfs FD 并通过 ID/FD 查询，但不能用 `setns` 安装到 task。
- 设备 kallsyms 不含 `prepare_kstatmount` 等内联辅助函数，所以重编整个原生
  statmount/listmount 查询区间及所有 cleanup，保留 current / ID / FD 三种选择。
  只在 VM 中替换 AArch64 查询 syscall，不声称兼容 32 位路径已覆盖。
- 子 user namespace 的 mount、chroot、CLONE_NEWNS 等原有限制继续保留。

## 新增验证项目

1. 同 owner 复制保留 shared 关系；跨 user owner 复制应用 CL_SLAVE、锁定子挂载
   和 atime；复制后的私有 fs_struct 中 root/pwd 都指向新树，原 task 不安装它。
2. 原生 mount quota 拒绝，以及完整 copy_tree 成功后、namespace tree 发布前
   注入 ENOMEM，验证真实新拓扑经原生 unmount/宿主清理队列回滚。
   这不是 copy_tree 内部的部分分配失败覆盖。
3. 创建者退出、pthread、普通 exec FD 保留、SCM_RIGHTS、dup/最终关闭。
   主动引用归零清空真实树；额外被动引用仍持有对象及 user owner，最后关闭归零。
4. 真实新树的 statmount/listmount ID/FD 查询、错误缓冲区、无效选择组合、
   子 namespace 与初始 root 的 setns 拒绝。
5. 测试暂停已持有被动引用的查询，在此期间释放最后主动引用并排空 RCU。
   此时没有夹具额外被动引用，必须由 syscall 的正常/错误 cleanup 最后回收。
6. 复测已有身份、fork/线程、普通 exec、fscontext、nsfs、空 mount lifetime；
   初始 mountinfo 不变，结束必须 userns/private/mount_objects/tree_objects 全为 0。

## 复现

在 WSL 的 adaptation 目录中顺序执行，不能同时构造多个 VM initramfs：

```sh
python3 prepare-userns-mnttree.py
bash build-wsl.sh userns-mnttree
pahole --btf_encode_detached=artifacts/userns-mnttree-build.btf vm/experiments/ds_userns_mnttree_test.ko
python3 audit-userns-task.py artifacts/userns-mnttree-build.btf --mnttree
python3 vm/run-tests.py userns-mnttree --fscontext-runs 3 --handle-runs 3
```

使用设备原始 Image，SELinux 只在 VM 中禁用；模块保持 VM/完整 release 限制。
VM 装载器通过 kallsyms 重定位未导出符号，因此 VM 可加载不等于实体普通
insmod 可用。不写入日常 KernelSU ZIP，不向实体设备推送或加载本实验。

## 后续

真实进程的 mount namespace/nsproxy 安装、全局原生及内联生命周期接入、
anonymous/fsmount/detach/attach、超级块 owner、VFS 身份转换、其他 namespace
所有者、PID/IPC hook 整合、keys/socket/FUSE 和真实 Bubblewrap 仍待处理。
