#!/usr/bin/env python3
"""Static KCFI audit for an arm64 kernel module.

Answers three questions with numbers instead of opinions:

  1. does the object carry KCFI type identifiers, and where do they live?
  2. is every function entry 4-byte aligned, i.e. is a 32-bit type hash placed
     immediately before the entry always aligned?
  3. is every indirect call site preceded by the KCFI check sequence that a
     CFI-enabled kernel would emit?

    python3 tools/audit-kcfi.py <module.ko> [--json]
"""
from __future__ import annotations

import json
import re
import subprocess
import sys

READELF = "aarch64-linux-gnu-readelf"
OBJDUMP = "aarch64-linux-gnu-objdump"


def run(*args: str) -> str:
    return subprocess.run(args, capture_output=True, text=True, check=True).stdout


def sections(ko: str) -> list[dict]:
    out = run(READELF, "-SW", ko)
    result = []
    for line in out.splitlines():
        m = re.match(r"\s*\[\s*(\d+)\]\s+(\S+)\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)", line)
        if not m:
            continue
        name = m.group(2)
        if name.startswith(".") is False and not name.startswith("__"):
            continue
        tail = line[m.end():].split()
        # tail: flags link info align [entsize]
        align = None
        for token in reversed(tail):
            if re.fullmatch(r"[0-9a-f]+", token):
                # readelf prints the section alignment in decimal
                align = int(token, 10)
                break
        result.append({
            "index": int(m.group(1)),
            "name": name,
            "type": m.group(3),
            "addr": int(m.group(4), 16),
            "offset": int(m.group(5), 16),
            "size": int(m.group(6), 16),
            "align": align,
            "flags": " ".join(tail[:-3]) if len(tail) >= 3 else "",
        })
    return result


def symbols(ko: str) -> list[dict]:
    out = run(READELF, "-sW", ko)
    result = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) < 8 or not parts[0].rstrip(":").isdigit():
            continue
        result.append({
            "value": int(parts[1], 16),
            "size": int(parts[2], 16),
            "type": parts[3],
            "bind": parts[4],
            "vis": parts[5],
            "ndx": parts[6],
            "name": parts[7],
        })
    return result


def disassemble(ko: str) -> dict[str, list[tuple[int, str]]]:
    out = run(OBJDUMP, "-d", "--no-show-raw-insn", ko)
    current = None
    lines: dict[str, list[tuple[int, str]]] = {}
    for line in out.splitlines():
        m = re.match(r"^Disassembly of section (\S+):", line)
        if m:
            current = m.group(1)
            lines[current] = []
            continue
        m = re.match(r"^\s*([0-9a-f]+):\s+(.*)$", line)
        if m and current:
            lines[current].append((int(m.group(1), 16), m.group(2).strip()))
    return lines


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        raise SystemExit(__doc__)
    ko = argv[1]
    as_json = "--json" in argv

    secs = sections(ko)
    syms = symbols(ko)
    dis = disassemble(ko)

    code_sections = {s["name"] for s in secs if any("X" in t for t in s["flags"].split())}
    funcs = [s for s in syms if s["type"] == "FUNC" and s["value"]]
    misaligned = [s for s in funcs if s["value"] % 4]
    typeids = [s for s in syms if s["name"].startswith("__kcfi_typeid_")]
    typeids_in_code = [s for s in typeids if s["ndx"] not in ("ABS", "UND")]

    # Indirect call sites and their KCFI guard.
    blr_sites = []
    guarded = 0
    unguarded = []
    for name, insns in dis.items():
        if name not in code_sections:
            continue
        for i, (addr, text) in enumerate(insns):
            if not re.match(r"^blr\s+x\d+", text):
                continue
            window = [t for _, t in insns[max(0, i - 6):i]]
            has_typeid_load = any(re.search(r"ldur\s+w\d+, \[x\d+, #-4\]", t) for t in window)
            has_compare = any(re.match(r"^cmp\s+w\d+, w\d+", t) for t in window)
            has_branch = any(re.match(r"^b\.ne", t) for t in window)
            blr_sites.append(addr)
            if has_typeid_load and has_compare and has_branch:
                guarded += 1
            else:
                unguarded.append((name, addr, text))

    # A function at the very start of a code section has no room for a
    # 32-bit type hash at entry-4, which is the only structural KCFI hazard
    # that can exist in a relocatable object.
    at_section_start = [s for s in funcs if s["value"] == 0]

    report = {
        "module": ko,
        "code_sections": sorted(code_sections),
        "section_alignment": {s["name"]: s["align"] for s in secs if s["name"] in code_sections},
        "function_symbols": len(funcs),
        "misaligned_functions": len(misaligned),
        "misaligned_examples": [s["name"] for s in misaligned[:10]],
        "functions_at_section_start": len(at_section_start),
        "functions_at_section_start_names": [s["name"] for s in at_section_start[:10]],
        "kcfi_typeid_symbols": len(typeids),
        "kcfi_typeid_in_code_sections": len(typeids_in_code),
        "indirect_calls": len(blr_sites),
        "indirect_calls_with_kcfi_check": guarded,
        "indirect_calls_without_kcfi_check": len(unguarded),
        "unguarded_examples": [f"{n}+0x{a:x} {t}" for n, a, t in unguarded[:10]],
    }

    if as_json:
        print(json.dumps(report, indent=2))
        return 0

    print(f"module: {ko}")
    print(f"code sections: {', '.join(sorted(code_sections))}")
    print(f"section alignment: {report['section_alignment']}")
    print(f"function symbols: {len(funcs)}")
    print(f"function entries not 4-byte aligned: {len(misaligned)}")
    if misaligned:
        for s in misaligned[:10]:
            print(f"  {s['name']} @ 0x{s['value']:x}")
    print(f"functions at a code section start (no room for a preamble): "
          f"{len(at_section_start)}")
    for s in at_section_start[:10]:
        print(f"  {s['name']}")
    print(f"__kcfi_typeid_* symbols: {len(typeids)} (in code sections: {len(typeids_in_code)})")
    print(f"indirect calls (blr): {len(blr_sites)}")
    print(f"  preceded by a KCFI check: {guarded}")
    print(f"  without a KCFI check:     {len(unguarded)}")
    for n, a, t in unguarded[:10]:
        print(f"    {n}+0x{a:x}: {t}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
