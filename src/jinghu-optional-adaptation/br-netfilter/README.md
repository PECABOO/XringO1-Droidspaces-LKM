<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# `ds_br_netfilter.ko` (Optional Companion Module, T54-2)

Out-of-tree adaptation of Linux 6.18.21 bridge netfilter (`GPL-2.0-only`) for Android 17 / GKI `6.18.21` kernels built with `CONFIG_BRIDGE_NETFILTER=n` and `CONFIG_NETFILTER_FAMILY_BRIDGE=n`.

## Key ABI Adaptations

1. **Bounded hash side-table instead of `SKB_EXT_BRIDGE_NF`**: stock `g284` only defines `SKB_EXT_SEC_PATH` in `enum skb_ext_id`; `br_nf_ext.h` tracks bridge-nf metadata in a module-local 1024-bucket hash table (capped at 4096 entries, freed on `module_exit`) without touching `vmlinux` `skb_ext`.
2. **`struct net_bridge` layout preservation**: keeps `CONFIG_BRIDGE_NETFILTER=n` at build time so `struct net_bridge` matches `g284-vmlinux.btf` byte-for-byte, dropping dst safely on non-DNAT paths instead of accessing absent `fake_rtable` fields.
3. **`struct netns_nf` layout preservation**: gates `hooks_bridge[]` and `NFPROTO_BRIDGE` hooks behind `#ifdef CONFIG_NETFILTER_FAMILY_BRIDGE` while registering IPv4/IPv6 `ip_sabotage_in`, `nf_br_ops`, `net/bridge/bridge-nf-*` sysctls, and pernet callbacks.
4. **Strict kCFI & fail-closed symbol resolution**: all 19 unexported kernel symbols (16 functions + 3 data pointers) are resolved in `.init.text` via `KallRecon` into `__ro_after_init` pointers (`symbols.c` / `symbols.h`). Zero `__nocfi` opt-outs.

## Dependencies

This directory intentionally does **not** vendor a duplicate copy of `KallRecon`. `build.sh` links against `src/droid_lkm/deps/KallRecon` by default (override with `DS_KALLRECON_DIR`).

## Reproducible Build

```bash
DS_KERNEL_SRC=/path/to/kernel-src \
DS_KERNEL_BUILD=/path/to/kbuild \
DS_GENERATED_INC=/path/to/generated-inc \
DS_LLVM_SUFFIX=-21 \
./build.sh
```

Environment variables:

- `DS_KERNEL_SRC` (required): prepared GKI `6.18.21` kernel source tree
- `DS_KERNEL_BUILD` (required): matching `O=` kernel build directory
- `DS_KALLRECON_DIR` (optional): path to `KallRecon` (default: `src/droid_lkm/deps/KallRecon`)
- `DS_GENERATED_INC` (optional): extra generated header include directory (e.g. `asm/unistd_64.h`)
- `DS_OUT_DIR` (optional): output directory for `ds_br_netfilter.ko` and build log (default: `./out`)
- `DS_LLVM_SUFFIX` (optional): LLVM toolchain suffix (default: `-21`)

## Offline Verification

```bash
bash scripts/strip-ko.sh out/ds_br_netfilter.ko
bash scripts/verify-ko-gki618.sh out/ds_br_netfilter.ko --symvers /path/to/Module.symvers
```

## License

- Kernel-derived files (`Makefile`, `br_netfilter_hooks.c`, `br_netfilter_ipv6.c`, `br_nf_ext.h`, `br_private.h`, `symbols.c`, `symbols.h`): `GPL-2.0-only` / `GPL-2.0-or-later` (Linux 6.18.21 upstream headers preserved).
- Original build script and documentation (`build.sh`, `README.md`): `LicenseRef-MITNC-1.0`.
