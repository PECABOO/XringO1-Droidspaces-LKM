# Optional T54 patches — integrated as built-in opt-in since `v1.3.2-antibrick`

SPDX-License-Identifier: LicenseRef-MITNC-1.0

This directory keeps the two independently reviewed T54 patch files for
historical reference and upstream review:

| Patch | Feature | Module parameter (bool, `0444`) | Default |
|---|---|---|---|
| `t54-fuse-passthrough-optin.patch` | T54-1: FUSE passthrough in child user namespaces with zero-TOCTOU backing-open checks | `ds_fuse_child_passthrough` | `false` / `0` |
| `t54-overlayfs-userxattr-optin.patch` | T54-3: userxattr-only native overlayfs mounts in child user namespaces | `ds_userns_overlayfs` | `false` / `0` |

## Status in `v1.3.2-antibrick`

Both patches are **built into the main kernel module source** under
`src/Droidspaces-LKM/` (applied with `patch -p1 --fuzz=0`, zero fuzz). They
remain disabled by default: when both module parameters are `0`/`false`, the
kernel executes the same strict fail-closed child-userns behavior as
`v1.3.1-antibrick` with zero runtime overhead.

Because the changes are already part of `src/Droidspaces-LKM/`, re-applying
these patch files to `v1.3.2-antibrick` will report "Reversed (or previously
applied) patch". The files are retained as reference diffs against the
pre-`v1.3.2` baseline; any future source change should be diffed against the
integrated tree.

## Opt-in at activation time

`bin/ds-userns-on` keeps the safe defaults (`ds_userns_idmap_binds=1`,
`ds_fuse_child_passthrough=0`, `ds_userns_overlayfs=0`). An operator can opt in
explicitly at activation:

```sh
sh $M/bin/ds-userns-on --fuse-passthrough
sh $M/bin/ds-userns-on --overlayfs
sh $M/bin/ds-userns-on --fuse-passthrough --overlayfs
# equivalent environment variables:
DS_FUSE_PASSTHROUGH=1 DS_USERNS_OVERLAYFS=1 sh $M/bin/ds-userns-on
```

`service.sh` always loads the boot-time L0 preflight payload with both opt-in
parameters set to `0`. Under `mode=standby`, when an opt-in flag is requested,
`ds-userns-on` unloads the hook-free L0 payload before arming the sentinel and
performs a traditional `insmod activate=1` with the requested parameters,
because the module parameters are read-only (`0444`) after load.

## Safety summary

- **T54-1 (`ds_fuse_child_passthrough`)**: default off strips
  `FUSE_PASSTHROUGH` from child-userns `FUSE_INIT` replies and requests, and
  `ds_userns_fuse_backing_open()` fails closed with `-EPERM` for every child
  user namespace. Opt-in adds zero-TOCTOU validation on a single `fget_raw()`
  reference (`fc->passthrough`, `ns_capable`, matching user namespace, mount
  namespace containment, regular file, no FUSE-on-FUSE nesting, stack depth).
- **T54-3 (`ds_userns_overlayfs`)**: default off rejects child-userns overlay
  mounts with `-EOPNOTSUPP`. Opt-in permits only `userxattr` overlays, requires
  matching child `user_ns` and `CAP_SYS_ADMIN`, rejects `metacopy`, `nfs_export`,
  `index` and explicit non-`NOFOLLOW` redirect settings, and re-validates
  `sb->s_xattr` / `creator_cred` ownership after the native `ovl_fill_super()`.
  Initial-user-namespace overlay mounts are untouched.

Both features preserve strict kCFI (no `DS_KCFI_OPT_OUT` added) and are covered
by the offline gates documented in `docs/BUILD-FROM-SOURCE.md`.
