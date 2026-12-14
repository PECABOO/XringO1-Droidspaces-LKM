# 玄戒O1 Droidspaces支持

KernelSU LKM 模块，作者 `@ayyy7128`。当前版本自动加载已经在玄戒 O1 设备上验证的
Droidspaces PID/IPC、IPv6 NAT、devtmpfs 和 macvlan 内核模块。

## 适用范围

- ARM64，Android 17，内核 release 完整匹配以下之一：
  - `6.18.21-android17-5-g284297031c53-abogki553682993-4k`
  - `6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k`

安装脚本、开机脚本和 devtmpfs 内核模块均不校验机型、设备代号或设备树。
兼容性白名单仅保留以上两条完整内核串；保留模块哈希校验、KernelSU 要求及
PID/IPC 模块的内核 BTF 布局检查。不能只凭 `6.18.21` 短版本号判断兼容性。

实测记录：小米 15S Pro（`dijun`）的本版验收结果见发布报告；
小米 Pad 7 Ultra（`jinghu`）有此前适配实测记录；小米 Pad 7s Pro（`violin`）尚未实机验收。
移除机型限制不代表所有相同内核串的设备均已实测。

## 安装

在 KernelSU 管理器中安装 ZIP，安装过程会立即调用与开机自启动相同的加载脚本。
若提示“四个内核模块均已就绪”，直接打开 Droidspaces，在首页下拉刷新能力状态
后启动容器，无需重启。以后每次开机仍会自动加载。

首次安装且本次开机没有同名模块驻留时，可以即时生效；同一载荷重复刷入会跳过
已加载模块。若本次开机已有旧版或来源未记录的同名模块，则仅保存安装文件并明确
提示重启一次，不会强制卸载或假称新版已生效。加载记录保存在 `/dev`，重启清除。

查看模块目录 `load.log` 可了解结果；若即时加载失败，先不要启动容器，并保留日志。
安装文件会保留用于下次开机加载，部分已驻留模块需要通过重启清除。

PID/IPC 和 devtmpfs 内核模块加载成功后会固定驻留到本次开机结束。卸载或禁用
模块后需要重启才能清除已加载代码；安装包不会刷写 boot/vendor 分区，也不会改写
Droidspaces 的能力检测。

## 当前限制

- macvlan 支持 bridge、private、vepa、passthru；需要相应二层网络支持。已验收
  隔离 veth 网络和 Droidspaces 容器路径，不代表手机 Wi-Fi/AP 已支持多个源 MAC。
- USER_NS 沙箱没有在实体设备启用；`user_ns=0`，Ubuntu 的 `allow_sandboxing` 应保持关闭。
- 本包不修改 Anland APK，也不包含 Anland X11 桥接；此前 Anland 5.24 桌面适配只在
  jinghu 平板验收。
- IPv6 NAT 已通过隔离网络中的双向 UDP/MASQUERADE 测试；不代表任意网络的公网 IPv6 已验证。
- 容器默认 seccomp 策略会对 clone3 返回 ENOSYS；宿主 clone3 已通过，这不是缺少内核入口。
- 只包含 PID/IPC、IPv6 NAT、devtmpfs 和 macvlan 的内核模块，不加载 VM USER_NS 实验模块。
