# Docker legacy `addrtype` matcher test module

This optional module supplies the upstream Linux `xt_addrtype` IPv4/IPv6 match
for the tested Xring O1 kernel, where `CONFIG_NETFILTER_XT_MATCH_ADDRTYPE` is
disabled. A plain external build cannot load because the kernel does not export
`xt_register_matches`, `xt_unregister_matches`, `inet_dev_addr_type`,
`ipv6_chk_addr`, or `__nf_ip6_route`. The glue resolves those entry points with
the repository's KallRecon library and keeps the upstream match implementation.

Build it with `bash jinghu-optional-adaptation/build-wsl.sh xt-addrtype`.
The output is experimental and is not part of the current KernelSU release ZIP.
It has been loaded, used by Docker 28.3.3 with Alpine 3.22 and the legacy
iptables backend, and cleanly unloaded on dijun running
`6.18.21-android17-5-g284297031c53-abogki553682993-4k`. That single-device
test does not qualify it for other kernels or a release package.

`xt_addrtype-upstream.c` is derived from Linux `net/netfilter/xt_addrtype.c`
and retains its GPL-2.0-only license. KallRecon source and its license are
included in the project dependency tree.
