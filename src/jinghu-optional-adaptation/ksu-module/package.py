#!/usr/bin/env python3
"""Create and verify the kernel-release-gated KernelSU release archive."""
import hashlib
from pathlib import Path
import zipfile

ROOT = Path(__file__).resolve().parent
ADAPT = ROOT.parent
OUT = ADAPT.parent / "玄戒O1-Droidspaces支持-KSU-v1.1.0.zip"
PAYLOADS = {
    "droid_lkm.ko": ("droid_lkm.ko", "8e5a30b122975e8eb751253cafd0b06bb31fc7a932bb305b5f4461b61164ea6e"),
    "ds_ip6table_nat.ko": ("ds_ip6table_nat.ko", "bce12832bdad01c20443b924527de71673a4606d935e512b36dbe1f20b120279"),
    "ds_devtmpfs.ko": ("ds_devtmpfs-o1-6.18.21.ko", "db51aec1d59e26d6b0850d70e063282c7089abaeecbef955782a0ea071f00e13"),
    "ds_macvlan.ko": ("ds_macvlan.ko", "f9c81d48e75168c27660f786228af8f0f92ae0a29e7425e75d2f796659f606cb"),
}
FILES = ("module.prop", "customize.sh", "service.sh", "uninstall.sh", "README.md")

def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()

payload_dir = ADAPT / "artifacts"
for archive_name, (source_name, expected) in PAYLOADS.items():
    actual = digest((payload_dir / source_name).read_bytes())
    if actual != expected:
        raise SystemExit(f"payload hash mismatch: {source_name}: {actual}")

OUT.parent.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(OUT, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
    for name in FILES:
        executable = name.endswith(".sh")
        info = zipfile.ZipInfo(name, date_time=(2026, 12, 1, 0, 0, 0))
        info.create_system = 3
        info.external_attr = (0o100755 if executable else 0o100644) << 16
        info.compress_type = zipfile.ZIP_DEFLATED
        archive.writestr(info, (ROOT / name).read_bytes())
    for name, (source_name, _) in PAYLOADS.items():
        info = zipfile.ZipInfo(name, date_time=(2026, 12, 1, 0, 0, 0))
        info.create_system = 3
        info.external_attr = (0o100644 << 16)
        info.compress_type = zipfile.ZIP_DEFLATED
        archive.writestr(info, (payload_dir / source_name).read_bytes())

with zipfile.ZipFile(OUT) as archive:
    if archive.testzip() is not None:
        raise SystemExit("zip integrity test failed")
    names = set(archive.namelist())
    required = set(FILES) | set(PAYLOADS)
    if names != required:
        raise SystemExit(f"unexpected archive contents: {sorted(names ^ required)}")
    if any("userns" in name.lower() or "experiment" in name.lower() for name in names):
        raise SystemExit("experimental USER_NS payload accidentally included")
    for name in ("customize.sh", "service.sh"):
        script = archive.read(name).decode("utf-8")
        if "\r" in script:
            raise SystemExit(f"non-Unix line endings in {name}")
        for _, expected in PAYLOADS.values():
            if expected not in script:
                raise SystemExit(f"payload hash missing from {name}: {expected}")
        for forbidden in ("ro.product.device", "/proc/device-tree/compatible", "uname -m"):
            if forbidden in script:
                raise SystemExit(f"unexpected device gate in {name}: {forbidden}")

sha = digest(OUT.read_bytes())
OUT.with_suffix(OUT.suffix + ".sha256").write_text(f"{sha}  {OUT.name}\n", encoding="utf-8")
print(f"{OUT}\nsize={OUT.stat().st_size}\nsha256={sha}")
