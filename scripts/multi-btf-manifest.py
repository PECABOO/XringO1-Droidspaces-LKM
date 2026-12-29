#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""
multi-btf-manifest.py - Multi-BTF anti-brick package manifest & packer.

Manages packages containing multiple OTA kernel profiles under:
    <pkg_root>/
        manifest.json
        profiles/
            <btf_sha256_prefix>/
                manifest.json
                kernel/
                    *.ko
                    SHA256SUMS

Zero third-party dependencies (Python 3 stdlib only).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import sys
import zipfile
from pathlib import Path

ZIP_TIME = (2026, 12, 29, 0, 0, 0)
HEX64_RE = re.compile(r"^[0-9a-f]{64}$")
SAFE_NAME_RE = re.compile(r"^[A-Za-z0-9._-]+$")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _safe_rel(name: str) -> bool:
    if not name or name.startswith("/") or ".." in name.split("/"):
        return False
    return bool(SAFE_NAME_RE.match(name))


def _load_top_manifest(pkg_root: Path) -> dict:
    p = pkg_root / "manifest.json"
    if p.is_file():
        return json.loads(p.read_text(encoding="utf-8"))
    return {"schema": "t53-multi-btf-index/v1", "profiles": []}


def _save_json(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def cmd_add_profile(args: argparse.Namespace) -> int:
    pkg_root = Path(args.pkg_dir)
    if args.btf_sha256:
        btf_sha = args.btf_sha256.lower()
    elif args.btf:
        btf_path = Path(args.btf)
        if not btf_path.is_file():
            print(f"multi-btf-manifest: BTF not found: {btf_path}", file=sys.stderr)
            return 2
        btf_sha = sha256_file(btf_path)
    else:
        print("multi-btf-manifest: provide --btf or --btf-sha256", file=sys.stderr)
        return 2

    if not HEX64_RE.match(btf_sha):
        print(f"multi-btf-manifest: invalid btf_sha256: {btf_sha}", file=sys.stderr)
        return 2

    ko_paths = [Path(p) for p in args.ko]
    if not ko_paths:
        print("multi-btf-manifest: at least one --ko is required", file=sys.stderr)
        return 2
    for kp in ko_paths:
        if not kp.is_file() or not _safe_rel(kp.name):
            print(f"multi-btf-manifest: invalid .ko path: {kp}", file=sys.stderr)
            return 2

    index = _load_top_manifest(pkg_root)
    existing_ids = {p["profile_id"] for p in index["profiles"]}
    existing_shas = {p["btf_sha256"] for p in index["profiles"]}
    if btf_sha in existing_shas:
        print(f"multi-btf-manifest: duplicate btf_sha256: {btf_sha}", file=sys.stderr)
        return 1

    plen = 12
    profile_id = btf_sha[:plen]
    while profile_id in existing_ids and plen < 64:
        plen += 4
        profile_id = btf_sha[:plen]

    prof_dir = pkg_root / "profiles" / profile_id
    kernel_dir = prof_dir / "kernel"
    kernel_dir.mkdir(parents=True, exist_ok=True)

    load_order: list[str] = []
    ko_sha256s: dict[str, str] = {}
    sum_lines: list[str] = []
    for kp in ko_paths:
        dest = kernel_dir / kp.name
        shutil.copyfile(kp, dest)
        h = sha256_file(dest)
        load_order.append(kp.name)
        ko_sha256s[kp.name] = h
        sum_lines.append(f"{h}  {kp.name}")

    (kernel_dir / "SHA256SUMS").write_text("\n".join(sum_lines) + "\n", encoding="utf-8")

    prof_manifest = {
        "schema": "t53-btf-profile/v1",
        "profile_id": profile_id,
        "btf_sha256": btf_sha,
        "uname_r": args.uname_r,
        "label": args.label or profile_id,
        "load_order": load_order,
        "ko_sha256s": ko_sha256s,
    }
    _save_json(prof_dir / "manifest.json", prof_manifest)

    index["profiles"].append({
        "profile_id": profile_id,
        "btf_sha256": btf_sha,
        "uname_r": args.uname_r,
        "label": args.label or profile_id,
        "path": f"profiles/{profile_id}",
    })
    index["profiles"].sort(key=lambda item: item["profile_id"])
    _save_json(pkg_root / "manifest.json", index)

    print(f"added profile {profile_id} (btf={btf_sha}, uname_r={args.uname_r}, kos={len(load_order)})")
    return 0


def verify_pkg(pkg_root: Path) -> list[str]:
    errors: list[str] = []
    idx_path = pkg_root / "manifest.json"
    if not idx_path.is_file():
        return [f"missing top-level manifest: {idx_path}"]
    index = json.loads(idx_path.read_text(encoding="utf-8"))
    if index.get("schema") != "t53-multi-btf-index/v1":
        errors.append(f"unexpected index schema: {index.get('schema')}")
    seen_shas: set[str] = set()
    seen_ids: set[str] = set()
    profiles = index.get("profiles", [])
    if not profiles:
        errors.append("no profiles declared in manifest.json")
    for entry in profiles:
        pid = entry.get("profile_id", "")
        bsha = entry.get("btf_sha256", "")
        rel = entry.get("path", "")
        if not pid or not _safe_rel(pid):
            errors.append(f"invalid profile_id: {pid!r}")
            continue
        if pid in seen_ids:
            errors.append(f"duplicate profile_id: {pid}")
        seen_ids.add(pid)
        if not HEX64_RE.match(bsha):
            errors.append(f"profile {pid}: invalid btf_sha256: {bsha!r}")
        if bsha in seen_shas:
            errors.append(f"duplicate btf_sha256: {bsha}")
        seen_shas.add(bsha)
        if rel != f"profiles/{pid}":
            errors.append(f"profile {pid}: unexpected path {rel!r}")
            continue
        prof_dir = (pkg_root / rel).resolve()
        try:
            prof_dir.relative_to(pkg_root.resolve())
        except ValueError:
            errors.append(f"profile {pid}: path traversal detected: {rel}")
            continue
        pm_path = prof_dir / "manifest.json"
        if not pm_path.is_file():
            errors.append(f"profile {pid}: missing manifest.json")
            continue
        pm = json.loads(pm_path.read_text(encoding="utf-8"))
        if pm.get("btf_sha256") != bsha:
            errors.append(f"profile {pid}: btf_sha256 mismatch vs index")
        if pm.get("uname_r") != entry.get("uname_r"):
            errors.append(f"profile {pid}: uname_r mismatch vs index")
        load_order = pm.get("load_order", [])
        ko_shas = pm.get("ko_sha256s", {})
        if not load_order:
            errors.append(f"profile {pid}: empty load_order")
        for ko in load_order:
            if not _safe_rel(ko):
                errors.append(f"profile {pid}: unsafe ko filename: {ko!r}")
                continue
            if ko not in ko_shas:
                errors.append(f"profile {pid}: {ko} missing from ko_sha256s")
                continue
            kp = prof_dir / "kernel" / ko
            if not kp.is_file():
                errors.append(f"profile {pid}: missing payload {kp}")
                continue
            got = sha256_file(kp)
            if got != ko_shas[ko]:
                errors.append(f"profile {pid}: {ko} sha256 {got} != {ko_shas[ko]}")
        sums_path = prof_dir / "kernel" / "SHA256SUMS"
        if not sums_path.is_file():
            errors.append(f"profile {pid}: missing kernel/SHA256SUMS")
        else:
            listed: dict[str, str] = {}
            for line in sums_path.read_text(encoding="utf-8").splitlines():
                if line.strip():
                    parts = line.split()
                    if len(parts) == 2:
                        listed[parts[1]] = parts[0]
            if listed != ko_shas:
                errors.append(f"profile {pid}: SHA256SUMS mismatch vs manifest.json")
    return errors


def cmd_verify(args: argparse.Namespace) -> int:
    pkg_root = Path(args.pkg_dir)
    errors = verify_pkg(pkg_root)
    if errors:
        print("multi-btf-manifest: VERIFY FAIL", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        return 1
    print(f"multi-btf-manifest: VERIFY OK ({pkg_root})")
    return 0


def cmd_pack(args: argparse.Namespace) -> int:
    pkg_root = Path(args.pkg_dir)
    errors = verify_pkg(pkg_root)
    if errors:
        print("multi-btf-manifest: refusing to pack invalid package", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        return 1
    out_zip = Path(args.out)
    out_zip.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out_zip, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        for path in sorted(pkg_root.rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(pkg_root).as_posix()
            mode = 0o755 if rel.endswith(".sh") else 0o644
            info = zipfile.ZipInfo(rel, date_time=ZIP_TIME)
            info.create_system = 3
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(info, path.read_bytes())
    with zipfile.ZipFile(out_zip) as zf:
        bad = zf.testzip()
        if bad is not None:
            print(f"multi-btf-manifest: zip integrity failed on {bad}", file=sys.stderr)
            return 1
    print(f"packed {out_zip} (sha256={sha256_file(out_zip)})")
    return 0


def cmd_resolve(args: argparse.Namespace) -> int:
    pkg_root = Path(args.pkg_dir)
    errors = verify_pkg(pkg_root)
    if errors:
        print("multi-btf-manifest: invalid package", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        return 1
    want = args.btf_sha256.lower()
    index = _load_top_manifest(pkg_root)
    for entry in index.get("profiles", []):
        if entry.get("btf_sha256") == want:
            print(json.dumps(entry, indent=2, sort_keys=True))
            return 0
    print(f"multi-btf-manifest: no profile for btf_sha256={want}", file=sys.stderr)
    return 11


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description="Multi-BTF anti-brick package manifest & packer.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_add = sub.add_parser("add-profile")
    p_add.add_argument("--pkg-dir", required=True)
    p_add.add_argument("--btf")
    p_add.add_argument("--btf-sha256")
    p_add.add_argument("--uname-r", required=True)
    p_add.add_argument("--label")
    p_add.add_argument("--ko", action="append", default=[])
    p_add.set_defaults(func=cmd_add_profile)

    p_ver = sub.add_parser("verify")
    p_ver.add_argument("--pkg-dir", required=True)
    p_ver.set_defaults(func=cmd_verify)

    p_pack = sub.add_parser("pack")
    p_pack.add_argument("--pkg-dir", required=True)
    p_pack.add_argument("--out", required=True)
    p_pack.set_defaults(func=cmd_pack)

    p_res = sub.add_parser("resolve")
    p_res.add_argument("--pkg-dir", required=True)
    p_res.add_argument("--btf-sha256", required=True)
    p_res.set_defaults(func=cmd_resolve)

    args = ap.parse_args(argv[1:])
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
