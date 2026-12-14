#!/usr/bin/env python3
"""Run the live USER_NS candidate's reboot/memfd trampolines in same-kernel QEMU."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import time

root = Path(__file__).resolve().parents[1]
repo = root.parent
vm = root / "vm"
stage = Path(os.environ.get("DS_VM_STAGE", str(vm)))
stage.mkdir(parents=True, exist_ok=True)

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--module", type=Path,
                    default=root / "artifacts/droidspaces-ns-o1-mount-v5.ko")
parser.add_argument("--timeout", type=int, default=300)
args = parser.parse_args()
module = args.module.resolve()
if not module.is_file():
    parser.error(f"module not found: {module}")

vermagic = subprocess.check_output(["modinfo", "-F", "vermagic", str(module)], text=True).strip()
expected = "6.18.21-android17-5-g284297031c53-abogki553682993-4k "
if not vermagic.startswith(expected):
    raise SystemExit(f"unexpected module vermagic: {vermagic}")

loader_source = repo / "Droidspaces-LKM/tests/vm/load-module.c"
smoke_source = vm / "live-reboot-smoke.c"
subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", "-Werror",
                str(loader_source), "-o", str(stage / "load-module")], check=True)
subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", "-Werror",
                str(smoke_source), "-o", str(stage / "live-reboot-smoke")], check=True)

archive = bytearray()
index = 0


def entry(name, mode, data=b"", rmajor=0, rminor=0):
    global index
    index += 1
    encoded = name.encode() + b"\0"
    fields = (index, mode, 0, 0, 1, int(time.time()), len(data), 0, 0,
              rmajor, rminor, len(encoded), 0)
    archive.extend(b"070701" + b"".join(f"{value:08x}".encode() for value in fields))
    archive.extend(encoded)
    archive.extend(b"\0" * (-len(archive) % 4))
    archive.extend(data)
    archive.extend(b"\0" * (-len(archive) % 4))


init = ("#!/bin/sh\n"
        "set -e\n"
        "export PATH=/bin\n"
        "/bin/busybox --install -s /bin\n"
        "mount -t proc proc /proc\n"
        "mount -t sysfs sysfs /sys\n"
        "echo 0 > /proc/sys/kernel/kptr_restrict\n"
        "/load-module /droidspaces_ns.ko 'activate=1 userns_device_test=1' || { echo DS_LIVE_MODULE_LOAD_FAILED; poweroff -f; }\n"
        "grep -q '^droidspaces_ns ' /proc/modules\n"
        "/live-reboot-smoke\n"
        "echo DS_LIVE_REBOOT_KCFI_PASS\n"
        "poweroff -f\n").encode()

for name in ("bin", "dev", "proc", "sys", "tmp"):
    entry(name, stat.S_IFDIR | 0o755)
entry("dev/console", stat.S_IFCHR | 0o600, rmajor=5, rminor=1)
entry("dev/null", stat.S_IFCHR | 0o666, rmajor=1, rminor=3)
entry("bin/busybox", stat.S_IFREG | 0o755,
      (stage / "busybox-static/bin/busybox").read_bytes())
entry("bin/sh", stat.S_IFLNK | 0o777, b"busybox")
entry("init", stat.S_IFREG | 0o755, init)
entry("load-module", stat.S_IFREG | 0o755, (stage / "load-module").read_bytes())
entry("live-reboot-smoke", stat.S_IFREG | 0o755,
      (stage / "live-reboot-smoke").read_bytes())
entry("droidspaces_ns.ko", stat.S_IFREG | 0o644, module.read_bytes())
entry("TRAILER!!!", 0)

initrd = stage / "live-reboot-smoke.cpio.gz"
initrd.write_bytes(gzip.compress(archive))
log = root / "artifacts/live-reboot-smoke-vm-console.txt"
command = ["qemu-system-aarch64", "-machine", "virt", "-cpu", "max", "-m", "2048",
           "-smp", "2", "-nographic", "-monitor", "none", "-nic", "none",
           "-no-reboot", "-kernel", str(vm / "inputs/Image"), "-initrd", str(initrd),
           "-append", "console=ttyAMA0 earlycon=pl011,0x9000000 rdinit=/init nokaslr selinux=0 panic=-1"]
try:
    with log.open("w", encoding="utf-8") as stream:
        result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT,
                                timeout=args.timeout)
except subprocess.TimeoutExpired as error:
    raise SystemExit(f"QEMU timed out; inspect {log}") from error

text = log.read_text(errors="replace")
receipt = {
    "module": str(module),
    "module_sha256": hashlib.sha256(module.read_bytes()).hexdigest(),
    "module_vermagic": vermagic,
    "image_sha256": hashlib.sha256((vm / "inputs/Image").read_bytes()).hexdigest(),
    "loader_sha256": hashlib.sha256(loader_source.read_bytes()).hexdigest(),
    "smoke_source_sha256": hashlib.sha256(smoke_source.read_bytes()).hexdigest(),
    "log_sha256": hashlib.sha256(log.read_bytes()).hexdigest(),
    "qemu_returncode": result.returncode,
}
(root / "artifacts/live-reboot-smoke-vm-inputs.json").write_text(
    json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
print("\n".join(text.splitlines()[-70:]))
if result.returncode or "DS_LIVE_MODULE_LOAD_FAILED" in text or \
        "experimental namespace hooks active" not in text or \
        "load-module: usage:" in text or "DS_LIVE_REBOOT_KCFI_PASS" not in text or \
        "LIVE_REBOOT_TRAMPOLINE_PASS rounds=64" not in text or \
        "LIVE_MEMFD_TRAMPOLINE_PASS rounds=64" not in text or \
        any(word in text for word in ("BUG:", "WARNING:", "Oops", "Kernel panic")):
    raise SystemExit(f"live trampoline QEMU regression failed; inspect {log}")
print(f"PASS: {log}")
