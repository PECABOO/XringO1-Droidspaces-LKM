# PaeoniaOS/gki-sdk (formerly UniOHOS/gki-sdk, vendored subset)

- **Upstream**: <https://github.com/PaeoniaOS/gki-sdk> (migrated from <https://github.com/UniOHOS/gki-sdk>)
- **Pinned vendored commit**: `084f767eecdd876c3140e7596518bd19b4844c1e`
- **Upstream sync check**: `PaeoniaOS/gki-sdk` `886845f` (2026-12-27) — the 3 vendored files below have **zero code changes** relative to our vendored copies.
- **License**: MIT (`Copyright (c) 2026 UniOHOS Contributors`), see [`LICENSE`](LICENSE).

## Vendored files

| File | Upstream path | Purpose |
| :--- | :--- | :--- |
| `_elfmod.py` | `gki_porting_sdk/tools/_elfmod.py` | Pure-Python ELF64 `.ko` parser with Linux 6.18 `EXTENDED_MODVERSIONS` (`__version_ext_crcs` / `__version_ext_names`) and classic `__versions` support |
| `kcfi-ko-gate.py` | `gki_porting_sdk/tools/kcfi-ko-gate.py` | GKI 6.18 ARM64 `.ko` gate: `.gnu.linkonce.this_module == 0x680`, zero GOT relocations (`311/312` and related), zero weak undefined symbols, optional `__kcfi_typeid_*` cross-check |
| `abi-gate.py` | `gki_porting_sdk/tools/abi-gate.py` | Offline ABI gate: kernel/module symbol CRC drift and unresolved-import audit |

The files are verbatim upstream copies with one added attribution line
(`# Copyright (c) 2026 UniOHOS Contributors`) after the existing SPDX header.
The upstream MIT `LICENSE` is preserved unmodified.

## Offline security audit (performed before vendoring)

- Pure Python standard library only (`argparse`, `glob`, `json`, `os`, `struct`,
  `subprocess`, `sys`); Python `>= 3.9`.
- Zero network access: no `socket`, `urllib`, `http`, `requests`, or URL fetching.
- Read-only on inputs: `_elfmod.KoElf` and the gates only open `.ko`,
  `Module.symvers`, and arm64 `vmlinux` files for reading. The only writes are
  optional explicit report outputs passed via `--json` / `--out`.
- `subprocess` is used solely for `nm --defined-only <vmlinux>` when the operator
  explicitly passes `--vmlinux` to `kcfi-ko-gate.py`; no shell execution.
- `kcfi-ko-gate.py` sets `sys.dont_write_bytecode = True`; our wrapper invokes
  Python with `-B` so no `__pycache__` is written.

## Not vendored

The remaining upstream tools (`btf-diff.py`, `dtbo-extract.py`,
`export-mod-symvers.py`, `fdtdiff.py`, `kmi-check.py`, `mkdtboimg.py`,
`module-inventory.py`, `cli.py`, and `scripts/check_hygiene.py`) are outside the
minimal GKI 6.18 ELF/kCFI/CRC anti-brick gate scope and are intentionally not
copied into this repository.
