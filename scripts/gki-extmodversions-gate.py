#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# SPDX-License-Identifier: GPL-2.0-only
"""Offline Linux 6.18 EXTENDED_MODVERSIONS gate for arm64 GKI `.ko` modules.

Uses the vendored MIT `_elfmod.py` parser from `scripts/gki-sdk/` to verify:

  1. Linux 6.18 EXTENDED_MODVERSIONS sections are present and structurally valid
     (`__version_ext_crcs` is a multiple of 4 bytes, `__version_ext_names` holds
     exactly one NUL-terminated name per CRC, no empty/duplicate names);
  2. classic `__versions` (when present) has a 64-byte-multiple size;
  3. `.modinfo` vermagic carries `modversions` and `aarch64` tokens (and an
     optional kernel release prefix, e.g. `6.18.`);
  4. optional `--symvers FILE`: every versioned symbol is present in
     `Module.symvers` and its expected CRC matches exactly.

The tool is read-only on all inputs and writes only an explicitly requested
`--json` report path.
"""
from __future__ import annotations

import argparse
import json
import os
import sys

sys.dont_write_bytecode = True


def _load_koelf():
    here = os.path.dirname(os.path.abspath(__file__))
    vendor = os.path.join(here, "gki-sdk")
    if vendor not in sys.path:
        sys.path.insert(0, vendor)
    from _elfmod import KoElf
    return KoElf


def load_symvers(path: str) -> dict[str, int]:
    table: dict[str, int] = {}
    with open(path, encoding="utf-8", errors="replace") as fh:
        for line in fh:
            cols = line.strip().split()
            if len(cols) < 2 or not cols[0].startswith("0x"):
                continue
            try:
                table[cols[1]] = int(cols[0], 16)
            except ValueError:
                continue
    return table


def audit_one(path: str, KoElf, symvers: dict[str, int] | None,
              allow_classic: bool, kernel_prefix: str) -> dict:
    errors: list[str] = []
    elf = KoElf(path)

    crcs_present = "__version_ext_crcs" in elf.by_name
    names_present = "__version_ext_names" in elf.by_name
    crcs_bytes = elf.section_bytes("__version_ext_crcs")
    names_bytes = elf.section_bytes("__version_ext_names")

    extended = crcs_present and names_present
    crc_count = 0
    name_count = 0
    versions: dict[str, int] = {}

    if crcs_present != names_present:
        errors.append(
            "incomplete EXTENDED_MODVERSIONS sections: "
            "__version_ext_crcs=%s __version_ext_names=%s"
            % (crcs_present, names_present)
        )
    elif extended:
        if not crcs_bytes or not names_bytes:
            errors.append("empty EXTENDED_MODVERSIONS section")
        if len(crcs_bytes) % 4:
            errors.append(
                "__version_ext_crcs size %d is not a multiple of 4" % len(crcs_bytes)
            )
        crc_count = len(crcs_bytes) // 4
        if names_bytes:
            if not names_bytes.endswith(b"\0"):
                errors.append("__version_ext_names is not NUL-terminated")
            parts = names_bytes.split(b"\0")
            # Linker alignment may leave trailing NUL padding after the final
            # name; accept it, but reject empty names between real entries.
            while parts and parts[-1] == b"":
                parts = parts[:-1]
            name_count = len(parts)
            if any(not part for part in parts):
                errors.append("__version_ext_names contains an empty symbol name")
        if crc_count != name_count:
            errors.append(
                "__version_ext_crcs entries %d != __version_ext_names entries %d"
                % (crc_count, name_count)
            )
        versions = elf.versions()
        if len(versions) != crc_count:
            errors.append(
                "parsed EXTENDED_MODVERSIONS entries %d != CRC entries %d "
                "(duplicate or malformed names)" % (len(versions), crc_count)
            )

    classic_bytes = elf.section_bytes("__versions")
    classic_present = "__versions" in elf.by_name
    classic_count = 0
    if classic_present:
        if len(classic_bytes) % 64:
            errors.append(
                "__versions size %d is not a multiple of 64" % len(classic_bytes)
            )
        classic_count = len(classic_bytes) // 64

    if not extended:
        if allow_classic and classic_present and classic_count:
            versions = elf.versions()
        else:
            errors.append(
                "missing Linux 6.18 EXTENDED_MODVERSIONS sections "
                "(__version_ext_crcs / __version_ext_names)"
            )

    vermagic = elf.modinfo_first("vermagic")
    tokens = vermagic.split()
    if not vermagic:
        errors.append("missing .modinfo vermagic")
    else:
        if "modversions" not in tokens:
            errors.append("vermagic lacks 'modversions' token")
        if "aarch64" not in tokens:
            errors.append("vermagic lacks 'aarch64' token")
        if kernel_prefix and not vermagic.startswith(kernel_prefix):
            errors.append(
                "vermagic does not start with required kernel prefix %r: %r"
                % (kernel_prefix, vermagic)
            )

    crc_mismatches: list[dict] = []
    missing_symvers: list[str] = []
    imports = elf.imports()
    if symvers is not None:
        unversioned_imports = sorted(
            s for s in imports if s != "module_layout" and s in symvers and s not in versions
        )
    else:
        unversioned_imports = sorted(
            s for s in imports if s != "module_layout" and s not in versions
        )
    if unversioned_imports:
        errors.append(
            "unversioned strong imported symbols=%d (%s)"
            % (len(unversioned_imports), ", ".join(unversioned_imports[:10]))
        )

    if symvers is not None:
        for sym, expect in sorted(versions.items()):
            if sym not in symvers:
                missing_symvers.append(sym)
            elif symvers[sym] != expect:
                crc_mismatches.append({
                    "symbol": sym,
                    "expect": "0x%08x" % expect,
                    "symvers": "0x%08x" % symvers[sym],
                })
        if missing_symvers:
            errors.append(
                "versioned symbols missing from Module.symvers=%d" % len(missing_symvers)
            )
        if crc_mismatches:
            errors.append(
                "EXTENDED_MODVERSIONS CRC mismatches=%d" % len(crc_mismatches)
            )

    return {
        "module": os.path.basename(path),
        "path": path,
        "extended_modversions": extended,
        "classic_versions": classic_count if classic_present else 0,
        "ext_crc_entries": crc_count,
        "ext_name_entries": name_count,
        "version_entries": len(versions),
        "vermagic": vermagic,
        "symvers_checked": symvers is not None,
        "unversioned_imports": len(unversioned_imports),
        "unversioned_import_symbols": unversioned_imports,
        "symvers_crc_mismatch": len(crc_mismatches),
        "symvers_missing": len(missing_symvers),
        "symvers_mismatches": crc_mismatches,
        "symvers_missing_symbols": missing_symvers,
        "errors": errors,
        "passed": not errors,
    }


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(
        description="Verify Linux 6.18 EXTENDED_MODVERSIONS on arm64 GKI .ko modules"
    )
    ap.add_argument("modules", nargs="+", help=".ko file path(s)")
    ap.add_argument("--symvers", help="optional Module.symvers for CRC verification")
    ap.add_argument("--allow-classic", action="store_true",
                    help="accept classic __versions when EXTENDED_MODVERSIONS is absent")
    ap.add_argument("--require-kernel-prefix", default="",
                    help="required vermagic prefix, e.g. 6.18.")
    ap.add_argument("--json", help="optional JSON report output path")
    args = ap.parse_args(argv[1:])

    KoElf = _load_koelf()
    symvers = load_symvers(args.symvers) if args.symvers else None
    results = []
    failed = 0

    for path in args.modules:
        if not os.path.isfile(path):
            ap.error("missing .ko file: %s" % path)
        try:
            res = audit_one(path, KoElf, symvers, args.allow_classic,
                            args.require_kernel_prefix)
        except Exception as exc:  # noqa: BLE001 - report malformed ELF cleanly
            res = {
                "module": os.path.basename(path),
                "path": path,
                "extended_modversions": False,
                "classic_versions": 0,
                "ext_crc_entries": 0,
                "ext_name_entries": 0,
                "version_entries": 0,
                "vermagic": "",
                "symvers_checked": symvers is not None,
                "symvers_crc_mismatch": 0,
                "symvers_missing": 0,
                "symvers_mismatches": [],
                "symvers_missing_symbols": [],
                "errors": ["failed to parse ELF: %s" % exc],
                "passed": False,
            }
        results.append(res)
        status = "PASS" if res["passed"] else "FAIL"
        print(
            "%s  %-28s extmodversions=%s crcs=%d names=%d classic=%d "
            "crc_mismatch=%d missing_symvers=%d"
            % (
                status,
                res["module"],
                "yes" if res["extended_modversions"] else "no",
                res["ext_crc_entries"],
                res["ext_name_entries"],
                res["classic_versions"],
                res["symvers_crc_mismatch"],
                res["symvers_missing"],
            )
        )
        if not res["passed"]:
            failed += 1
            for err in res["errors"]:
                print("      ERROR: %s" % err, file=sys.stderr)

    summary = {
        "total": len(results),
        "failed": failed,
        "passed": failed == 0,
        "symvers": args.symvers,
        "modules": results,
    }
    if args.json:
        parent = os.path.dirname(os.path.abspath(args.json))
        os.makedirs(parent, exist_ok=True)
        with open(args.json, "w", encoding="utf-8") as fh:
            json.dump(summary, fh, ensure_ascii=False, indent=2)
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
