# 6.18.21 macvlan 外部模块适配

2026-12-01，当前小米 15S Pro（dijun）实机通过，随 KernelSU v1.1.0 发布。

## 实现

使用准备树 `<kernel-src>/drivers/net/macvlan.c` 的原生驱动，
原文件 SHA256 为 `b731d6cd5a5e752961c29344660d8171dd427aceaf777648816c83580b125aff`。
该树的 build release 为 `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`；
实机为 `6.18.21-android17-5-g284297031c53-abogki553682993-4k`。

没有修改内核配置、重编整颗内核或刷写分区。变更仅包括两个完整 release 的加载门槛、
模块版本，以及通过 KallRecon 解析七个内核中存在但未导出的原生函数。原生收发包
逻辑保持不变；三处回调在注册驱动前填入，操作表在初始化后只读，不安装内核函数 hook。

外部模块 `ds_macvlan.ko` 的 SHA256：
`f9c81d48e75168c27660f786228af8f0f92ae0a29e7425e75d2f796659f606cb`。

审计比较 21 个布局、79 个可比导入函数原型、7 个动态函数原型，并核对所有直接导入
的导出符号。审计范围不是所有可能网络环境或完整 ABI 的证明。

## 验收

- bridge、private、vepa、passthru：隔离网络中的 IPv4/IPv6 UDP 双向通信。
- bridge 同级互通；private 同级隔离；无反射交换机时的 vepa 同级隔离。
- 每轮七个场景共 56 次 macvlan 接口创建、启用、删除，含 MTU/MAC 修改和跨 namespace 清理。
- Droidspaces 7.2.0 的四种 macvlan 容器模式：真实 IPv4/IPv6 通信和正常停止。
- 删除并重建容器父接口后，monitor 自动恢复 eth0，再次通过双栈通信。
- 普通 rmmod、重新装载、KSU 刷入即加载、同版重复刷入、重启后自动加载。
- 新模块在场时的 PID/IPC、SEM_UNDO、mqueue、clone/clone3、devtmpfs 热插拔和 IPv6 NAT 回归。

所有测试链路均为新建网络 namespace 内的 veth，没有把 Android 的 wlan0 或默认路由
用于上述测试。Wi-Fi 驱动、AP、交换机、DHCP 和上游是否允许多个源 MAC，仍需要相应
实际网络验证；内核支持 macvlan 不保证任意无线接入点可用。

Android 自带的 `iproute2-ss171113` 在修改 MAC 时输出 `Deficit 44, rta_len=0`，
已在不使用 macvlan 的原生 veth 操作上复现；操作成功，通信、回收和内核错误检查通过。
容器测试去掉了 Alpine BusyBox ip 不支持的 `nodad` 参数，并等待 IPv6 DAD 完成。

## 复现

```sh
python3 jinghu-optional-adaptation/prepare-macvlan.py
bash jinghu-optional-adaptation/build-wsl.sh macvlan
```

审计入口为 `audit-macvlan.py`；网络测试为 `macvlan-test.c`，Droidspaces 容器测试
为 `macvlan-container-test.sh`，后者要求通过 `unshare -n` 执行。测试载荷不进入发布 ZIP。
准备过程保留原作者和许可证，转换来源见 `macvlan/origin.json`。

实机与发布验收记录：`artifacts/dijun-acceptance-20261201-v1.1.0.json`。
