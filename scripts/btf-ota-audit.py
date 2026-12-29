#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""
btf-ota-audit.py - Cross-OTA BTF struct layout & function signature auditor.

Uses only Python 3 stdlib + bpftool + readelf (zero third-party dependencies).
Extracts critical kernel struct sizes/field offsets/bitfields/types and key
function prototype signatures from a baseline vmlinux.btf and compares them
against a target OTA vmlinux.btf (or a synthetic JSON snapshot for CI testing).

Any drift in struct size, field offset, bitfield layout, field type, missing
struct/field, or critical function signature fails closed with exit code 10.
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import re
import subprocess
import sys
from pathlib import Path
from typing import Any

# Critical kernel structs required by droidspaces_ns.ko and droid_lkm.ko, mapped
# to the B-repo source areas affected if their layout drifts across an OTA.
CRITICAL_STRUCTS: dict[str, list[str]] = {
    "task_struct": [
        "src/Droidspaces-LKM/src/userns/",
        "src/droid_lkm/src/native/kernel/fork.c",
        "src/jinghu-adaptation/namespace-test.c",
    ],
    "nsproxy": [
        "src/Droidspaces-LKM/src/userns/",
        "src/Droidspaces-LKM/src/userns/compat/linux/user_namespace_618.h",
    ],
    "user_namespace": [
        "src/Droidspaces-LKM/src/userns/compat/linux/user_namespace_618.h",
        "src/Droidspaces-LKM/src/userns/",
    ],
    "cred": [
        "src/Droidspaces-LKM/src/userns/",
        "src/Droidspaces-LKM/src/userns/compat/linux/user_namespace_618.h",
    ],
    "ucounts": [
        "src/Droidspaces-LKM/src/userns/compat/linux/user_namespace_618.h",
    ],
    "ns_common": [
        "src/Droidspaces-LKM/src/userns/compat/linux/user_namespace_618.h",
    ],
    "mount": [
        "src/Droidspaces-LKM/src/userns/live-mount-618.c",
        "src/Droidspaces-LKM/src/userns/live-mount.c",
    ],
    "mnt_namespace": [
        "src/Droidspaces-LKM/src/userns/live-mount-618.c",
    ],
    "super_block": [
        "src/Droidspaces-LKM/src/userns/live-mount-618.c",
        "src/Droidspaces-LKM/src/userns/",
    ],
    "inode": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "file": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "dentry": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "net": [
        "src/Droidspaces-LKM/src/userns/",
        "src/jinghu-optional-adaptation/",
    ],
    "sock": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "sk_buff": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "pid": [
        "src/Droidspaces-LKM/src/compat/main.c",
        "src/Droidspaces-LKM/src/userns/",
    ],
    "pid_namespace": [
        "src/Droidspaces-LKM/src/userns/",
        "src/droid_lkm/src/",
    ],
    "uts_namespace": [
        "src/Droidspaces-LKM/src/userns/utsname.c",
    ],
    "ipc_namespace": [
        "src/Droidspaces-LKM/src/userns/",
        "src/droid_lkm/src/native/ipc/util.c",
    ],
    "cgroup_namespace": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "time_namespace": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "fs_struct": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "files_struct": [
        "src/Droidspaces-LKM/src/userns/",
    ],
    "mm_struct": [
        "src/Droidspaces-LKM/src/userns/live-mm.c",
        "src/droid_lkm/src/native/kernel/fork.c",
    ],
    "kern_ipc_perm": [
        "src/droid_lkm/src/native/ipc/util.c",
    ],
    "module": [
        "src/Droidspaces-LKM/src/",
        "src/droid_lkm/src/",
    ],
    "kernel_param": [
        "src/Droidspaces-LKM/src/",
    ],
}

# Critical kernel function signatures referenced by imports/hooks.
CRITICAL_FUNCS: list[str] = [
    "__ns_common_init",
    "__ns_common_free",
    "__task_pid_nr_ns",
    "__put_net",
    "__lock_task_sighand",
    "capable",
    "cap_capable",
    "commit_creds",
    "copy_cgroup_ns",
    "copy_fs_struct",
    "copy_net_ns",
    "copy_process",
    "copy_time_ns",
    "copy_tree",
    "dentry_open",
    "dup_fd",
    "fc_mount_longterm",
    "fd_install",
    "file_ns_capable",
    "filp_open",
    "find_get_pid",
    "fs_context_for_mount",
    "get_pid_task",
    "get_task_cred",
    "get_task_mm",
    "get_task_pid",
    "inode_permission",
    "kern_unmount",
    "mntget",
    "mntput",
    "ns_capable",
    "ns_capable_noaudit",
    "ns_capable_setid",
    "ns_get_name",
    "ns_get_path",
    "open_namespace",
    "open_related_ns",
    "pid_nr_ns",
    "pid_task",
    "pid_vnr",
    "pidfd_pid",
    "register_filesystem",
    "register_kprobe",
    "retire_userns_sysctls",
    "security_create_user_ns",
    "security_prepare_creds",
    "security_task_fix_setgid",
    "security_task_fix_setuid",
    "set_fs_pwd",
    "set_fs_root",
    "setup_userns_sysctls",
    "task_active_pid_ns",
    "unregister_filesystem",
    "unregister_kprobe",
    "vfs_fstat",
    "vfs_fstatat",
]

EXIT_OK = 0
EXIT_USAGE = 2
EXIT_DRIFT = 10


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load_btf_types(btf_path: Path) -> dict[int, dict[str, Any]]:
    proc = subprocess.run(
        ["bpftool", "-j", "btf", "dump", "file", str(btf_path), "format", "raw"],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"bpftool failed on {btf_path} (rc={proc.returncode}): {proc.stderr.strip()}"
        )
    data = json.loads(proc.stdout)
    types: dict[int, dict[str, Any]] = {}
    for entry in data.get("types", []):
        types[int(entry["id"])] = entry
    return types


def resolve_type(types: dict[int, dict[str, Any]], type_id: int, depth: int = 0) -> str:
    """Resolve a BTF type_id into a stable canonical C type string."""
    if depth > 16:
        return "<depth-limit>"
    if type_id == 0:
        return "void"
    t = types.get(type_id)
    if not t:
        return f"<unknown:{type_id}>"
    kind = t.get("kind", "")
    name = t.get("name", "")
    if kind == "INT":
        return name or f"int{t.get('size', 0) * 8}_t"
    if kind == "FLOAT":
        return name or f"float{t.get('size', 0) * 8}"
    if kind == "PTR":
        inner = resolve_type(types, int(t["type_id"]), depth + 1)
        return f"{inner} *" if not inner.endswith("*") else f"{inner}*"
    if kind == "CONST":
        return f"const {resolve_type(types, int(t['type_id']), depth + 1)}"
    if kind == "VOLATILE":
        return f"volatile {resolve_type(types, int(t['type_id']), depth + 1)}"
    if kind == "RESTRICT":
        return f"restrict {resolve_type(types, int(t['type_id']), depth + 1)}"
    if kind == "TYPE_TAG":
        return resolve_type(types, int(t["type_id"]), depth + 1)
    if kind == "TYPEDEF":
        return name or resolve_type(types, int(t["type_id"]), depth + 1)
    if kind == "STRUCT":
        return f"struct {name}" if name else "struct <anon>"
    if kind == "UNION":
        return f"union {name}" if name else "union <anon>"
    if kind == "ENUM":
        return f"enum {name}" if name else "enum <anon>"
    if kind == "ENUM64":
        return f"enum64 {name}" if name else "enum64 <anon>"
    if kind == "FWD":
        return f"fwd {name}"
    if kind == "ARRAY":
        elem = resolve_type(types, int(t["type_id"]), depth + 1)
        return f"{elem}[{t.get('nr_elems', '?')}]"
    if kind == "FUNC_PROTO":
        ret = resolve_type(types, int(t["ret_type_id"]), depth + 1)
        params = [
            resolve_type(types, int(p["type_id"]), depth + 1)
            for p in t.get("params", [])
        ]
        return f"{ret} (*)({', '.join(params)})"
    return f"<{kind}:{name or type_id}>"


def _flatten_members(
    types: dict[int, dict[str, Any]],
    members: list[dict[str, Any]],
    base_bits: int,
    prefix: str,
    out: dict[str, dict[str, Any]],
) -> None:
    """Flatten struct members (including anonymous struct/union containers)."""
    anon_idx = 0
    for m in members:
        mname = m.get("name", "")
        tid = int(m["type_id"])
        bits_off = base_bits + int(m.get("bits_offset", 0))
        bf_size = int(m.get("bitfield_size", 0))
        mt = types.get(tid)
        if not mname and mt and mt.get("kind") in ("STRUCT", "UNION") and not mt.get("name"):
            # Flatten unnamed inline struct/union members with a stable anon prefix
            # when sub-members have names; keep named inner members directly visible.
            sub = mt.get("members", [])
            if any(sm.get("name") for sm in sub):
                _flatten_members(types, sub, bits_off, prefix, out)
                continue
            mname = f"<anon_{anon_idx}>"
            anon_idx += 1
        elif not mname:
            mname = f"<anon_{anon_idx}>"
            anon_idx += 1
        full_name = f"{prefix}{mname}"
        if full_name in out:
            # Handle duplicate flattened anon names defensively
            suffix = 1
            while f"{full_name}#{suffix}" in out:
                suffix += 1
            full_name = f"{full_name}#{suffix}"
        out[full_name] = {
            "byte_offset": bits_off // 8,
            "bit_offset": bits_off % 8,
            "bits_offset_total": bits_off,
            "bitfield_size": bf_size,
            "type": resolve_type(types, tid),
        }


def extract_snapshot(
    btf_path: Path,
    struct_names: list[str],
    func_names: list[str],
) -> dict[str, Any]:
    types = load_btf_types(btf_path)
    want_structs = set(struct_names)
    want_funcs = set(func_names)

    structs: dict[str, dict[str, Any]] = {}
    funcs: dict[str, dict[str, Any]] = {}
    all_func_names: set[str] = set()

    for t in types.values():
        kind = t.get("kind")
        name = t.get("name", "")
        if kind == "STRUCT" and name in want_structs:
            members_flat: dict[str, dict[str, Any]] = {}
            _flatten_members(types, t.get("members", []), 0, "", members_flat)
            # Prefer the largest/complete definition if multiple exist (e.g. FWD vs STRUCT)
            existing = structs.get(name)
            if existing is None or int(t.get("size", 0)) >= existing["size"]:
                structs[name] = {
                    "size": int(t.get("size", 0)),
                    "vlen": int(t.get("vlen", 0)),
                    "affected_files": CRITICAL_STRUCTS.get(name, []),
                    "members": members_flat,
                }
        elif kind == "FUNC" and name:
            all_func_names.add(name)
            if name in want_funcs:
                proto = types.get(int(t["type_id"]), {})
                ret_type = resolve_type(types, int(proto.get("ret_type_id", 0)))
                params = []
                for idx, p in enumerate(proto.get("params", [])):
                    params.append({
                        "index": idx,
                        "name": p.get("name", ""),
                        "type": resolve_type(types, int(p["type_id"])),
                    })
                funcs[name] = {
                    "ret_type": ret_type,
                    "params": params,
                    "signature": f"{ret_type} {name}("
                    + ", ".join(
                        f"{p['type']} {p['name']}".strip() for p in params
                    )
                    + ")",
                }

    return {
        "schema": "t53-btf-snapshot/v1",
        "generated_at": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "btf_file": btf_path.name,
        "btf_sha256": sha256_file(btf_path),
        "total_btf_types": len(types),
        "total_btf_funcs": len(all_func_names),
        "structs": structs,
        "functions": funcs,
    }


def _norm_type(t: str, normalize_fwd: bool) -> str:
    if not normalize_fwd:
        return t
    return re.sub(r"\bfwd\s+", "struct ", t)


def diff_snapshots(
    baseline: dict[str, Any],
    target: dict[str, Any],
    shared_only: bool = False,
    normalize_fwd: bool = False,
) -> dict[str, Any]:
    """Compare baseline vs target snapshots.

    When shared_only=True (e.g. comparing a full vmlinux.btf against a smaller
    module BTF like v35-tested.btf), only structs/functions present in both are
    compared for layout/signature drift.
    """
    drifts: list[dict[str, Any]] = []
    matched_structs = 0
    matched_fields = 0
    matched_funcs = 0

    base_structs = baseline.get("structs", {})
    tgt_structs = target.get("structs", {})

    for sname, bstruct in sorted(base_structs.items()):
        tstruct = tgt_structs.get(sname)
        affected = bstruct.get("affected_files", CRITICAL_STRUCTS.get(sname, []))
        if tstruct is None:
            if shared_only:
                continue
            drifts.append({
                "kind": "STRUCT_MISSING",
                "target": sname,
                "detail": f"struct {sname} missing in target BTF",
                "affected_files": affected,
            })
            continue
        if bstruct["size"] != tstruct["size"]:
            drifts.append({
                "kind": "STRUCT_SIZE_CHANGED",
                "target": sname,
                "baseline": bstruct["size"],
                "actual": tstruct["size"],
                "detail": f"sizeof(struct {sname}): {bstruct['size']} -> {tstruct['size']}",
                "affected_files": affected,
            })
        bmem = bstruct.get("members", {})
        tmem = tstruct.get("members", {})
        struct_ok = bstruct["size"] == tstruct["size"]
        for fname, bf in bmem.items():
            if fname.startswith("<anon_"):
                continue
            tf = tmem.get(fname)
            if tf is None:
                struct_ok = False
                drifts.append({
                    "kind": "FIELD_MISSING",
                    "target": f"{sname}.{fname}",
                    "baseline": bf,
                    "detail": f"struct {sname}.{fname} missing in target BTF",
                    "affected_files": affected,
                })
                continue
            if bf["bits_offset_total"] != tf["bits_offset_total"]:
                struct_ok = False
                drifts.append({
                    "kind": "FIELD_OFFSET_CHANGED",
                    "target": f"{sname}.{fname}",
                    "baseline": {
                        "byte_offset": bf["byte_offset"],
                        "bit_offset": bf["bit_offset"],
                    },
                    "actual": {
                        "byte_offset": tf["byte_offset"],
                        "bit_offset": tf["bit_offset"],
                    },
                    "detail": (
                        f"offsetof(struct {sname}, {fname}): "
                        f"{bf['byte_offset']}+{bf['bit_offset']}b -> "
                        f"{tf['byte_offset']}+{tf['bit_offset']}b"
                    ),
                    "affected_files": affected,
                })
            elif bf["bitfield_size"] != tf["bitfield_size"]:
                struct_ok = False
                drifts.append({
                    "kind": "FIELD_BITFIELD_CHANGED",
                    "target": f"{sname}.{fname}",
                    "baseline": bf["bitfield_size"],
                    "actual": tf["bitfield_size"],
                    "detail": (
                        f"bitfield struct {sname}.{fname}: "
                        f"{bf['bitfield_size']} -> {tf['bitfield_size']}"
                    ),
                    "affected_files": affected,
                })
            elif _norm_type(bf["type"], normalize_fwd) != _norm_type(tf["type"], normalize_fwd):
                struct_ok = False
                drifts.append({
                    "kind": "FIELD_TYPE_CHANGED",
                    "target": f"{sname}.{fname}",
                    "baseline": bf["type"],
                    "actual": tf["type"],
                    "detail": (
                        f"type struct {sname}.{fname}: "
                        f"{bf['type']} -> {tf['type']}"
                    ),
                    "affected_files": affected,
                })
            else:
                matched_fields += 1
        if struct_ok:
            matched_structs += 1

    base_funcs = baseline.get("functions", {})
    tgt_funcs = target.get("functions", {})

    for fn, bfn in sorted(base_funcs.items()):
        tfn = tgt_funcs.get(fn)
        if tfn is None:
            if shared_only:
                continue
            drifts.append({
                "kind": "FUNC_MISSING",
                "target": fn,
                "baseline": bfn["signature"],
                "detail": f"function {fn} missing in target BTF",
                "affected_files": ["antibrick/ds-preflight/src/import-symbols.txt"],
            })
            continue
        b_types = [p["type"] for p in bfn["params"]]
        t_types = [p["type"] for p in tfn["params"]]
        if bfn["ret_type"] != tfn["ret_type"] or b_types != t_types:
            drifts.append({
                "kind": "FUNC_SIG_CHANGED",
                "target": fn,
                "baseline": bfn["signature"],
                "actual": tfn["signature"],
                "detail": f"signature {fn}: {bfn['signature']} -> {tfn['signature']}",
                "affected_files": [
                    "src/Droidspaces-LKM/src/",
                    "antibrick/ds-preflight/src/import-symbols.txt",
                ],
            })
        else:
            matched_funcs += 1

    return {
        "schema": "t53-btf-diff-report/v1",
        "generated_at": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "baseline_btf": baseline.get("btf_file", ""),
        "baseline_sha256": baseline.get("btf_sha256", ""),
        "target_btf": target.get("btf_file", ""),
        "target_sha256": target.get("btf_sha256", ""),
        "shared_only": shared_only,
        "summary": {
            "matched_structs": matched_structs,
            "matched_fields": matched_fields,
            "matched_funcs": matched_funcs,
            "drift_count": len(drifts),
        },
        "verdict": "PASS" if not drifts else "FAIL",
        "drifts": drifts,
    }


def _safe_c_ident(name: str) -> str:
    return re.sub(r"[^A-Za-z0-9_]", "_", name)


def generate_c_header(snapshot: dict[str, Any], out_path: Path) -> None:
    """Emit a compilable C layout-assertion header with _Static_assert checks."""
    sha = snapshot.get("btf_sha256", "unknown")
    lines = [
        "/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */",
        "/* Auto-generated by btf-ota-audit.py - DO NOT EDIT BY HAND. */",
        f"/* Source BTF: {snapshot.get('btf_file', '')} (sha256={sha}) */",
        "#ifndef GENERATED_BTF_LAYOUT_CHECK_H",
        "#define GENERATED_BTF_LAYOUT_CHECK_H",
        "",
        "#include <stddef.h>",
        "",
        f'#define DS_BTF_BASELINE_SHA256 "{sha}"',
        "",
        "/* When compiling inside a kernel module against matching headers,",
        " * these _Static_assert checks fail the build immediately if any",
        " * struct size or member offset drifts across an OTA.",
        " */",
    ]
    structs = snapshot.get("structs", {})
    for sname in sorted(structs):
        sinfo = structs[sname]
        macro_s = _safe_c_ident(sname).upper()
        lines.append(f"/* struct {sname} (size={sinfo['size']}) */")
        lines.append(f"#define DS_BTF_SIZEOF_{macro_s} {sinfo['size']}UL")
        for fname, finfo in sorted(sinfo["members"].items()):
            if fname.startswith("<anon_") or finfo["bitfield_size"] != 0 or finfo["bit_offset"] != 0:
                continue
            macro_f = _safe_c_ident(fname).upper()
            lines.append(
                f"#define DS_BTF_OFF_{macro_s}_{macro_f} {finfo['byte_offset']}UL"
            )
        lines.append("")

    lines.append("#ifdef DS_ENABLE_BTF_STATIC_ASSERTS")
    for sname in sorted(structs):
        sinfo = structs[sname]
        macro_s = _safe_c_ident(sname).upper()
        lines.append(
            f'_Static_assert(sizeof(struct {sname}) == DS_BTF_SIZEOF_{macro_s}, '
            f'"BTF size mismatch: struct {sname}");'
        )
        for fname, finfo in sorted(sinfo["members"].items()):
            if fname.startswith("<anon_") or finfo["bitfield_size"] != 0 or finfo["bit_offset"] != 0:
                continue
            macro_f = _safe_c_ident(fname).upper()
            lines.append(
                f'_Static_assert(offsetof(struct {sname}, {fname}) == '
                f'DS_BTF_OFF_{macro_s}_{macro_f}, '
                f'"BTF offset mismatch: struct {sname}.{fname}");'
            )
    lines.append("#endif /* DS_ENABLE_BTF_STATIC_ASSERTS */")
    lines.append("")
    lines.append("#endif /* GENERATED_BTF_LAYOUT_CHECK_H */")
    out_path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def audit_ko_imports(ko_paths: list[Path], btf_path: Path) -> list[dict[str, Any]]:
    """Cross-check undefined symbols in .ko files against BTF FUNC definitions."""
    types = load_btf_types(btf_path)
    btf_funcs = {
        t.get("name", "")
        for t in types.values()
        if t.get("kind") == "FUNC" and t.get("name")
    }
    results: list[dict[str, Any]] = []
    for ko in ko_paths:
        proc = subprocess.run(
            ["readelf", "-Ws", str(ko)],
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode != 0:
            results.append({
                "ko": str(ko),
                "error": f"readelf failed: {proc.stderr.strip()}",
            })
            continue
        undef_syms: set[str] = set()
        for line in proc.stdout.splitlines():
            parts = line.split()
            if len(parts) >= 8 and parts[6] == "UND" and parts[7]:
                sym = parts[7]
                if sym.startswith("__"):
                    undef_syms.add(sym)
                else:
                    undef_syms.add(sym)
        matched = sorted(s for s in undef_syms if s in btf_funcs)
        not_func = sorted(s for s in undef_syms if s not in btf_funcs)
        results.append({
            "ko": ko.name,
            "sha256": sha256_file(ko),
            "undef_count": len(undef_syms),
            "btf_func_matched": len(matched),
            "non_func_or_missing_count": len(not_func),
            "non_func_or_missing_sample": not_func[:25],
        })
    return results


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(
        description="Cross-OTA BTF struct layout & function signature auditor."
    )
    ap.add_argument("--baseline", required=True, help="Baseline vmlinux.btf path")
    ap.add_argument("--target", help="Target OTA vmlinux.btf (or module BTF)")
    ap.add_argument(
        "--target-json",
        help="Target snapshot JSON (for synthetic drift negative testing)",
    )
    ap.add_argument(
        "--shared-only",
        action="store_true",
        help="Compare only structs/functions present in both BTFs (for module BTF cross-check)",
    )
    ap.add_argument(
        "--normalize-fwd",
        action="store_true",
        help="Treat BTF FWD pointer declarations as equivalent to struct <name> (for module BTF cross-check)",
    )
    ap.add_argument("--dump-snapshot", help="Write baseline snapshot JSON to this path")
    ap.add_argument("--json-out", help="Write diff report JSON to this path")
    ap.add_argument("--header-out", help="Write generated_btf_layout_check.h to this path")
    ap.add_argument(
        "--ko",
        action="append",
        default=[],
        help="Optional .ko path(s) to cross-check UND symbols against baseline BTF",
    )
    args = ap.parse_args(argv[1:])

    base_path = Path(args.baseline)
    if not base_path.is_file():
        print(f"btf-ota-audit: baseline BTF not found: {base_path}", file=sys.stderr)
        return EXIT_USAGE

    struct_names = sorted(CRITICAL_STRUCTS.keys())
    func_names = sorted(set(CRITICAL_FUNCS))

    try:
        base_snap = extract_snapshot(base_path, struct_names, func_names)
    except Exception as exc:
        print(f"btf-ota-audit: error reading baseline: {exc}", file=sys.stderr)
        return EXIT_USAGE

    if args.dump_snapshot:
        Path(args.dump_snapshot).write_text(
            json.dumps(base_snap, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )

    if args.header_out:
        generate_c_header(base_snap, Path(args.header_out))

    ko_audit = None
    if args.ko:
        ko_paths = [Path(p) for p in args.ko]
        missing = [str(p) for p in ko_paths if not p.is_file()]
        if missing:
            print(f"btf-ota-audit: missing .ko file(s): {missing}", file=sys.stderr)
            return EXIT_USAGE
        ko_audit = audit_ko_imports(ko_paths, base_path)

    if args.target_json:
        tgt_path = Path(args.target_json)
        if not tgt_path.is_file():
            print(f"btf-ota-audit: target JSON not found: {tgt_path}", file=sys.stderr)
            return EXIT_USAGE
        tgt_snap = json.loads(tgt_path.read_text(encoding="utf-8"))
    elif args.target:
        tgt_path = Path(args.target)
        if not tgt_path.is_file():
            print(f"btf-ota-audit: target BTF not found: {tgt_path}", file=sys.stderr)
            return EXIT_USAGE
        try:
            tgt_snap = extract_snapshot(tgt_path, struct_names, func_names)
        except Exception as exc:
            print(f"btf-ota-audit: error reading target: {exc}", file=sys.stderr)
            return EXIT_USAGE
    else:
        # Baseline-only mode (dump snapshot / generate header / audit ko)
        report = {
            "schema": "t53-btf-baseline-report/v1",
            "baseline_btf": base_snap["btf_file"],
            "baseline_sha256": base_snap["btf_sha256"],
            "structs_extracted": len(base_snap["structs"]),
            "structs_requested": len(struct_names),
            "funcs_extracted": len(base_snap["functions"]),
            "funcs_requested": len(func_names),
            "ko_audit": ko_audit,
            "verdict": "PASS",
        }
        if args.json_out:
            Path(args.json_out).write_text(
                json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8"
            )
        print(
            f"btf-ota-audit: BASELINE OK sha256={base_snap['btf_sha256']} "
            f"structs={len(base_snap['structs'])}/{len(struct_names)} "
            f"funcs={len(base_snap['functions'])}/{len(func_names)}"
        )
        return EXIT_OK

    report = diff_snapshots(
        base_snap,
        tgt_snap,
        shared_only=args.shared_only,
        normalize_fwd=args.normalize_fwd,
    )
    if ko_audit is not None:
        report["ko_audit"] = ko_audit

    if args.json_out:
        Path(args.json_out).write_text(
            json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )

    s = report["summary"]
    if report["verdict"] == "PASS":
        print(
            f"btf-ota-audit: PASS (structs={s['matched_structs']}, "
            f"fields={s['matched_fields']}, funcs={s['matched_funcs']}, drifts=0)"
        )
        return EXIT_OK

    print(
        f"btf-ota-audit: FAIL ({s['drift_count']} drift(s) detected — fail-closed)",
        file=sys.stderr,
    )
    for d in report["drifts"][:20]:
        files = ", ".join(d.get("affected_files", []))
        print(f"  - [{d['kind']}] {d['detail']}  (affected: {files})", file=sys.stderr)
    if len(report["drifts"]) > 20:
        print(f"  ... and {len(report['drifts']) - 20} more drift(s)", file=sys.stderr)
    return EXIT_DRIFT


if __name__ == "__main__":
    sys.exit(main(sys.argv))
