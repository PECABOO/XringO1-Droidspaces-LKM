#!/usr/bin/env python3
"""Extract the kernel copied from this device's active Android boot partition."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess

inputs = Path(__file__).resolve().parent / "inputs"
boot = (inputs / "active-boot.img").read_bytes()
assert boot[:8] == b"ANDROID!", "Unexpected boot image magic"
size = struct.unpack_from("<I", boot, 8)[0]
version = struct.unpack_from("<I", boot, 40)[0]
assert version in (3, 4) and size + 4096 <= len(boot)
kernel = boot[4096:4096 + size]
(inputs / "kernel-input").write_bytes(kernel)
if kernel[:4] in (bytes.fromhex("02214c18"), bytes.fromhex("04224d18")):
    subprocess.run(["lz4", "-d", "-f", str(inputs / "kernel-input"), str(inputs / "Image")], check=True)
elif kernel[56:60] == b"ARM\x64":
    (inputs / "Image").write_bytes(kernel)
else:
    raise RuntimeError("Unrecognized kernel compression")
info = {"slot": "_b",
        "release": "6.18.21-android17-5-g284297031c53-abogki553682993-4k",
        "bootHeaderVersion": version, "kernelBytes": size,
        "sha256": {name: hashlib.sha256((inputs / name).read_bytes()).hexdigest()
                   for name in ("active-boot.img", "kernel-input", "Image", "busybox")}}
(inputs / "inputs.json").write_text(json.dumps(info, indent=2) + "\n")
print(json.dumps(info))
