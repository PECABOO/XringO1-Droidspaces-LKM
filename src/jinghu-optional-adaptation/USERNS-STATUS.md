# USER_NS 交接索引

当前验收、构建说明和继续验证的顺序见 [交接说明](../README-交接.md)。本目录的 VM 和挂载阶段文档记录各自实验时点。之后的真机进展见 [dijun v35 两轮回归](../evidence/device-dijun-v35-userns-fuse-docker-acceptance-20261203.md) 和 [Docker bridge/NAT 回归](../evidence/device-dijun-docker-bridge-wan-acceptance-20261203.md)。

历史故障包括挂载路径异常重启和停止外层容器时的 PID namespace 引用下溢。现有 v35 通过针对 FUSE 和 Docker 生命周期的两轮回归。维护时仍需关注引用获取与释放是否配对、初始 namespace 是否保持原生行为，以及拒绝的 seccomp 和跨 namespace 操作是否仍然拒绝。
