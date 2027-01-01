#!/usr/bin/env python3
"""Build and hard-assert the two anti-brick KernelSU archives.

The packer refuses to produce a ZIP unless every safety property the M1 work
promises still holds in the source tree.  The checks are deliberately textual
and boring: they must fail loudly if somebody reintroduces an eager load, a
device restart, or a payload that does not match the audited digest.

    python3 package-antibrick.py [--out DIR]
"""
from __future__ import annotations

import argparse
import hashlib
import re
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent
MODULES = ROOT / "modules"
PREFLIGHT = ROOT / "ds-preflight" / "bin" / "ds-preflight"

ZIP_TIME = (2026, 12, 8, 0, 0, 0)

STABLE = {
    "dir": MODULES / "stable",
    "zip": "xring-o1-droidspaces-stable-nouserns-v1.3.0-antibrick.zip",
    "id": "xring_o1_droidspaces",
    "payloads": {
        "droid_lkm.ko": "5a80591b3d8669b2c9fbdc86917a48db9af69a71f055d01e1f08510f90df637f",
        "ds_ip6table_nat.ko": "92ce24b7340bbd89f4a9e64883580c7ad5fc89076b97b9c04aa417dc53ce0d70",
        "ds_devtmpfs.ko": "f589f68ce12673d61af0b8d21d1a8e364a0d26bc3d267fa139c8468f980011d0",
        "ds_macvlan.ko": "06054712e646c2048c13b7584c91435aee78b4c139b342a52be60a0c2bbd40d0",
    },
    "forbidden_payloads": ("droidspaces-ns", "ds_xt_addrtype"),
    "version": ("stable-nouserns-v1.3.0", 1300),
}

USERNS = {
    "dir": MODULES / "userns",
    "zip": "xring-o1-droidspaces-userns-v35-v1.3.2-antibrick.zip",
    "id": "xring_o1_droidspaces_userns",
    "payloads": {
        "droidspaces-ns-o1-fuse-pidref-v35-current.ko":
            "b3cb1735aa92b1cfe387c90bea7aba1c3194443f0097f56a82fd3c3452e64b9a",
        "ds_xt_addrtype-kallrecon-g284-diag.ko":
            "7d1be40a10ee3b8b4596d573cb8dd298c1bdcb9eee16d5e5f83e55dfa72872e7",
        "ds_ip6table_nat.ko":
            "92ce24b7340bbd89f4a9e64883580c7ad5fc89076b97b9c04aa417dc53ce0d70",
        "ds_devtmpfs.ko":
            "f589f68ce12673d61af0b8d21d1a8e364a0d26bc3d267fa139c8468f980011d0",
        "ds_macvlan.ko":
            "06054712e646c2048c13b7584c91435aee78b4c139b342a52be60a0c2bbd40d0",
    },
    # droid_lkm is the stable tier's own payload and must never appear here.
    "forbidden_payloads": ("droid_lkm.ko",),
    "version": ("v1.3.2-antibrick", 1320),
}

# Load order verified on the stock boot_b + v35 device (M2 report, section 11).
USERNS_LOAD_ORDER = (
    "droidspaces-ns-o1-fuse-pidref-v35-current.ko",
    "ds_xt_addrtype-kallrecon-g284-diag.ko",
    "ds_ip6table_nat.ko",
    "ds_devtmpfs.ko",
    "ds_macvlan.ko",
)

SCRIPT_SUFFIXES = (".sh",)
EXTRA_SCRIPTS = ("action.sh", "bin/ds-guard", "bin/ds-userns-on",
                 "bin/ds-fix-container-systemd", "bin/ds-ftun-guard")

# The KernelSU WebUI entry point.  One self-contained page: everything it needs
# is inline, so the archive must not grow a second web asset (a stylesheet, a
# script file, an icon) that could pull in a network dependency later.
WEBUI_INDEX = "webroot/index.html"
WEBUI_TOKENS = (
    "droidspaces_ns", "ds_xt_addrtype", "ds_ip6table_nat", "ds_devtmpfs",
    "ds_macvlan", "armed_seq", "ok_seq", "status.txt", "preflight.log",
    "ksu.exec",
)
# A read-only viewer must never be able to change state or reach the network.
WEBUI_FORBIDDEN = (
    "insmod", "rmmod", "reboot", "svc power", "setprop ctl", "pkill",
    "killall", "http://", "https://", "//cdn", "@import", "<script src",
    "fetch(", "XMLHttpRequest", "setInterval(", "setTimeout(",
)

FORBIDDEN_COMMANDS = (
    "reboot",
    "svc power reboot",
    "setprop ctl.restart",
)

# Assembled from fragments so the checker itself never contains the literals
# it is looking for; the repository-wide privacy scan must stay at zero hits.
HOST_PATH_PATTERNS = (
    "/ho" + "me/" + "hu",
    "HA" + "ND" + "OFF",
    "Droidspaces-O1-USERNS-" + "hand" + "off",
)

failures: list[str] = []


def fail(msg: str) -> None:
    failures.append(msg)


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def scripts_of(mod: dict) -> list[Path]:
    out = [p for p in mod["dir"].rglob("*") if p.is_file() and p.suffix in SCRIPT_SUFFIXES]
    for rel in EXTRA_SCRIPTS:
        p = mod["dir"] / rel
        if p.is_file():
            out.append(p)
    return sorted(set(out))


def check_scripts(mod: dict, label: str) -> None:
    for path in scripts_of(mod):
        rel = path.relative_to(mod["dir"])
        text = path.read_text(encoding="utf-8")
        if "\r" in text:
            fail(f"{label}:{rel}: CRLF line endings")
        for cmd in FORBIDDEN_COMMANDS:
            if re.search(rf"(^|[;&|\s(]){re.escape(cmd)}(\s|$)", text):
                fail(f"{label}:{rel}: forbidden command '{cmd}'")
        for pat in HOST_PATH_PATTERNS:
            if pat in text:
                fail(f"{label}:{rel}: host path leak '{pat}'")
        proc = subprocess.run(["sh", "-n", str(path)], capture_output=True, text=True)
        if proc.returncode != 0:
            fail(f"{label}:{rel}: sh -n failed: {proc.stderr.strip()}")


def check_stable(mod: dict) -> None:
    label = "stable"
    pfd = (mod["dir"] / "post-fs-data.sh").read_text(encoding="utf-8")
    if "insmod" in pfd:
        fail("stable:post-fs-data.sh: must never reference insmod")
    if "ksud" in pfd:
        fail("stable:post-fs-data.sh: must never reference ksud")
    svc = (mod["dir"] / "service.sh").read_text(encoding="utf-8")
    for needle in ("boot_completed", "sync", "armed_seq", "ok_seq", "disable"):
        if needle not in svc:
            fail(f"stable:service.sh: missing '{needle}'")
    if "DS_LOAD_GRACE" not in svc:
        fail("stable:service.sh: grace period is not configurable")
    if "/sys/module/droid_lkm" not in svc:
        fail("stable:service.sh: missing soft-restart idempotency check")
    if "ds_lock_acquire" not in svc:
        fail("stable:service.sh: missing lock")
    if "dmesg" not in svc:
        fail("stable:service.sh: missing post-load dmesg watchdog")
    cust = (mod["dir"] / "customize.sh").read_text(encoding="utf-8")
    if "insmod" in cust:
        fail("stable:customize.sh: must never load kernel code")
    if 'chmod 0755 "$MODPATH/bin/ds-preflight"' not in cust:
        fail("stable:customize.sh: missing the pre-probe chmod of bin/ds-preflight")
    for rel in ("bin/ds-guard", "bin/ds-fix-container-systemd", "bin/ds-ftun-guard"):
        if f'set_perm "$MODPATH/{rel}" 0 0 0755' not in cust:
            fail(f"stable:customize.sh: does not set 0755 on {rel}")
        if f'"$MODPATH/{rel}"' not in cust.split("set_perm_recursive")[0]:
            fail(f"stable:customize.sh: does not pre-chmod {rel} after unzip")
    common = (mod["dir"] / "common.sh").read_text(encoding="utf-8")
    if "ds_droidspaces()" not in common:
        fail("stable:common.sh: missing ds_droidspaces() required by ds-fix-container-systemd")
    guard = mod["dir"] / "bin" / "ds-guard"
    if not guard.is_file():
        fail("stable: missing bin/ds-guard (recovery path)")
    else:
        gtext = guard.read_text(encoding="utf-8")
        for needle in ("status", "reset", "armed_seq"):
            if needle not in gtext:
                fail(f"stable:ds-guard: missing '{needle}'")
    fixer = mod["dir"] / "bin" / "ds-fix-container-systemd"
    userns_fixer = USERNS["dir"] / "bin" / "ds-fix-container-systemd"
    if not fixer.is_file():
        fail("stable: missing bin/ds-fix-container-systemd")
    else:
        ftext = fixer.read_text(encoding="utf-8")
        for needle in ("--revert", "tmpfiles.d/droidspaces-exec-directories.conf",
                       "99-ds-no-exec-directory-idmap.conf", "daemon-reload",
                       "/mnt/Droidspaces", "droidspaces"):
            if needle not in ftext:
                fail(f"stable:ds-fix-container-systemd: missing '{needle}'")
        if userns_fixer.is_file() and fixer.read_bytes() != userns_fixer.read_bytes():
            fail("stable:bin/ds-fix-container-systemd differs from userns copy")
    ftun = mod["dir"] / "bin" / "ds-ftun-guard"
    userns_ftun = USERNS["dir"] / "bin" / "ds-ftun-guard"
    if not ftun.is_file():
        fail("stable: missing bin/ds-ftun-guard")
    elif userns_ftun.is_file() and ftun.read_bytes() != userns_ftun.read_bytes():
        fail("stable:bin/ds-ftun-guard differs from userns copy")
    uninst = (mod["dir"] / "uninstall.sh").read_text(encoding="utf-8")
    for needle in ("/data/adb/ds_guard", "/dev/.xring_o1_droidspaces"):
        if needle not in uninst:
            fail(f"stable:uninstall.sh: missing cleanup of {needle}")


def check_userns(mod: dict) -> None:
    label = "userns"
    pfd = (mod["dir"] / "post-fs-data.sh").read_text(encoding="utf-8")
    if "insmod" in pfd:
        fail("userns:post-fs-data.sh: must never reference insmod")
    svc = (mod["dir"] / "service.sh").read_text(encoding="utf-8")
    for needle in ("boot_completed", "sync", "activate=0", "userns_device_test=1",
                   "rmmod", "armed_seq", "ok_seq"):
        if needle not in svc:
            fail(f"userns:service.sh: missing '{needle}'")
    for needle in ("ds_fuse_child_passthrough=0", "ds_userns_overlayfs=0"):
        if needle not in svc:
            fail(f"userns:service.sh: L0 load must keep safe opt-in default '{needle}'")
    cli = (mod["dir"] / "bin" / "ds-userns-on").read_text(encoding="utf-8")
    for needle in ("insmod", "activate=1", "armed_seq", "ok_seq", "sync",
                   "ds-preflight", "disable"):
        if needle not in cli:
            fail(f"userns:ds-userns-on: missing '{needle}'")
    # v1.3.2: T54-1/T54-3 are built-in opt-in module parameters.  Default
    # activation must keep them explicitly off, and the CLI must expose both
    # flags and environment equivalents.
    for needle in ("--fuse-passthrough", "--overlayfs",
                   "DS_FUSE_PASSTHROUGH", "DS_USERNS_OVERLAYFS",
                   "ds_fuse_child_passthrough=0", "ds_userns_overlayfs=0"):
        if needle not in cli:
            fail(f"userns:ds-userns-on: missing v1.3.2 opt-in interface '{needle}'")

    # v1.2.1: all five payloads are loaded, in the audited order.
    positions = []
    for name in USERNS_LOAD_ORDER:
        if name not in cli:
            fail(f"userns:ds-userns-on: never loads {name}")
            continue
        positions.append(cli.index(name))
    if positions != sorted(positions):
        fail("userns:ds-userns-on: payload load order differs from the audited order")
    if "[permanent]" not in cli:
        fail("userns:ds-userns-on: ds_devtmpfs is not documented as [permanent]")

    # v1.2.1: the single-backend gate must accept an absent stable module.
    if '-d "$STABLE_DIR" ] && [ ! -f "$STABLE_DIR/disable" ]' not in cli:
        fail("userns:ds-userns-on: single-backend gate does not allow an absent stable module")

    # v1.2.1: status.txt is refreshed on success instead of keeping the L0 line.
    common = (mod["dir"] / "common.sh").read_text(encoding="utf-8")
    if "[已激活]" not in common:
        fail("userns:common.sh: ds_status_active does not publish [已激活]")
    if "ds_status_active" not in cli:
        fail("userns:ds-userns-on: does not refresh status.txt via ds_status_active")
    svc = (mod["dir"] / "service.sh").read_text(encoding="utf-8")
    if "ds_status_active" not in svc:
        fail("userns:service.sh: a soft restart would downgrade status.txt")

    # v1.2.2: the KernelSU action button.  It must never load kernel code
    # itself (that is ds-userns-on's job) and it must cover all three states.
    action = mod["dir"] / "action.sh"
    if not action.is_file():
        fail("userns: missing action.sh (KernelSU action button)")
    else:
        atext = action.read_text(encoding="utf-8")
        if "insmod" in atext:
            fail("userns:action.sh: must never load kernel code directly")
        for needle in ("ds-userns-on", "ds-guard reset", "breaker.log",
                       "droidspaces_ns", "status.txt", "droidspaces check",
                       "armed_seq", "ok_seq", "disable"):
            if needle not in atext:
                fail(f"userns:action.sh: missing '{needle}'")
        # Three-state dispatch: breaker, not-active, active.
        if atext.count("状态：") < 3:
            fail("userns:action.sh: does not report all three states")
        if "已熔断" not in atext or "已激活" not in atext or "未激活" not in atext:
            fail("userns:action.sh: missing one of the three state labels")

    # v1.2.2: the container-side systemd fix, with a working --revert.
    fixer = mod["dir"] / "bin" / "ds-fix-container-systemd"
    if not fixer.is_file():
        fail("userns: missing bin/ds-fix-container-systemd")
    else:
        ftext = fixer.read_text(encoding="utf-8")
        for needle in ("--revert", "tmpfiles.d/droidspaces-exec-directories.conf",
                       "99-ds-no-exec-directory-idmap.conf", "daemon-reload",
                       "/mnt/Droidspaces", "droidspaces"):
            if needle not in ftext:
                fail(f"userns:ds-fix-container-systemd: missing '{needle}'")
        if "RuntimeDirectory=" not in ftext:
            fail("userns:ds-fix-container-systemd: does not clear RuntimeDirectory=")

    # The installer must verify every payload digest before touching anything.
    cust = (mod["dir"] / "customize.sh").read_text(encoding="utf-8")
    if "insmod" in cust:
        fail("userns:customize.sh: must never load kernel code")
    if 'chmod 0755 "$MODPATH/bin/ds-preflight"' not in cust:
        fail("userns:customize.sh: missing the pre-probe chmod of bin/ds-preflight")
    for rel in ("action.sh", "bin/ds-fix-container-systemd"):
        if f'set_perm "$MODPATH/{rel}" 0 0 0755' not in cust:
            fail(f"userns:customize.sh: does not set 0755 on {rel}")
        if f'chmod 0755 "$MODPATH/{rel}"' not in cust:
            fail(f"userns:customize.sh: does not pre-chmod {rel} after unzip")
    if 'set_perm "$MODPATH/bin/ds-ftun-guard" 0 0 0755' not in cust:
        fail("userns:customize.sh: does not set 0755 on bin/ds-ftun-guard")
    if '"$MODPATH/bin/ds-ftun-guard"' not in cust.split("set_perm_recursive")[0]:
        fail("userns:customize.sh: does not pre-chmod bin/ds-ftun-guard after unzip")
    for name, want in mod["payloads"].items():
        if want not in cust:
            fail(f"userns:customize.sh: does not verify {name}")

    # ds_devtmpfs is permanent: uninstall.sh has to say so.
    uninst = (mod["dir"] / "uninstall.sh").read_text(encoding="utf-8")
    if "[permanent]" not in uninst:
        fail("userns:uninstall.sh: does not document that ds_devtmpfs is [permanent]")
    guard = (mod["dir"] / "bin" / "ds-guard").read_text(encoding="utf-8")
    for needle in ("status", "reset", "armed_seq", "ok_seq"):
        if needle not in guard:
            fail(f"userns:ds-guard: missing '{needle}'")
    if not (mod["dir"] / "sepolicy.rule").is_file():
        fail("userns: missing sepolicy.rule (documented boundary)")
    if not (mod["dir"] / "mode").is_file():
        fail("userns: missing mode file (default l0)")
    elif (mod["dir"] / "mode").read_text(encoding="utf-8").strip() not in ("l0", "off"):
        fail("userns: mode must be l0 or off")

    # T24: the KernelSU status panel ships inside the module and must stay a
    # static, read-only, network-free viewer.
    check_webui(mod, label)


def check_webui(mod: dict, label: str) -> None:
    """The status panel must stay static, read-only and self-contained."""
    webroot = mod["dir"] / "webroot"
    index = webroot / "index.html"
    if not index.is_file():
        fail(f"{label}: missing {WEBUI_INDEX} (KernelSU WebUI entry point)")
        return
    files = sorted(p.relative_to(webroot).as_posix()
                   for p in webroot.rglob("*") if p.is_file())
    if files != ["index.html"]:
        fail(f"{label}:webroot: expected a single self-contained index.html, "
             f"found {files}")
    text = index.read_text(encoding="utf-8")
    if "\r" in text:
        fail(f"{label}:{WEBUI_INDEX}: CRLF line endings")
    for token in WEBUI_FORBIDDEN:
        if token in text:
            fail(f"{label}:{WEBUI_INDEX}: forbidden token '{token}'")
    for token in WEBUI_TOKENS:
        if token not in text:
            fail(f"{label}:{WEBUI_INDEX}: missing '{token}'")


def check_payloads(mod: dict, label: str) -> None:
    kernel = mod["dir"] / "kernel"
    present = {p.name for p in kernel.glob("*.ko")}
    expected = set(mod["payloads"])
    if present != expected:
        fail(f"{label}: payload set mismatch: {sorted(present ^ expected)}")
    for name, want in mod["payloads"].items():
        path = kernel / name
        if not path.is_file():
            fail(f"{label}: missing payload {name}")
            continue
        got = digest(path.read_bytes())
        if got != want:
            fail(f"{label}: {name} sha256 {got} != {want}")
    sums = kernel / "SHA256SUMS"
    if not sums.is_file():
        fail(f"{label}: missing kernel/SHA256SUMS")
    else:
        listed = {}
        for line in sums.read_text(encoding="utf-8").splitlines():
            if line.strip():
                h, n = line.split()
                listed[n] = h
        if listed != mod["payloads"]:
            fail(f"{label}: kernel/SHA256SUMS does not match the audited digests")


def check_preflight(mod: dict, label: str) -> None:
    binary = mod["dir"] / "bin" / "ds-preflight"
    if not binary.is_file():
        fail(f"{label}: missing bin/ds-preflight")
        return
    head = binary.read_bytes()[:20]
    if head[:4] != b"\x7fELF":
        fail(f"{label}: bin/ds-preflight is not an ELF file")
        return
    if head[4] != 2 or head[18:20] != b"\xb7\x00":
        fail(f"{label}: bin/ds-preflight is not a 64-bit aarch64 ELF")
    if binary.read_bytes() != PREFLIGHT.read_bytes():
        fail(f"{label}: bin/ds-preflight differs from ds-preflight/bin/ds-preflight")


def check_module_prop(mod: dict, label: str) -> None:
    prop = (mod["dir"] / "module.prop").read_text(encoding="utf-8")
    if f"id={mod['id']}" not in prop:
        fail(f"{label}: module.prop id is not {mod['id']}")
    for key in ("name=", "version=", "versionCode=", "author=", "description="):
        if key not in prop:
            fail(f"{label}: module.prop missing {key}")
    want_version, want_code = mod["version"]
    if f"version={want_version}" not in prop:
        fail(f"{label}: module.prop version is not {want_version}")
    if f"versionCode={want_code}" not in prop:
        fail(f"{label}: module.prop versionCode is not {want_code}")


def privacy_scan() -> None:
    """Every file that ships must be free of host paths and hand-off names."""
    for mod, label in ((STABLE, "stable"), (USERNS, "userns")):
        for path in sorted(mod["dir"].rglob("*")):
            if not path.is_file():
                continue
            rel = path.relative_to(mod["dir"])
            try:
                text = path.read_text(encoding="utf-8")
            except UnicodeDecodeError:
                continue
            for pat in HOST_PATH_PATTERNS:
                if pat in text:
                    fail(f"{label}:{rel}: privacy scan hit '{pat}'")
                    break


def build(mod: dict, out_dir: Path) -> Path:
    label = "stable" if mod is STABLE else "userns"
    out = out_dir / mod["zip"]
    files: list[tuple[str, Path, int]] = []
    for path in sorted(mod["dir"].rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(mod["dir"]).as_posix()
        mode = 0o755 if (rel.endswith(".sh") or rel.startswith("bin/")) else 0o644
        files.append((rel, path, mode))

    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for rel, path, mode in files:
            info = zipfile.ZipInfo(rel, date_time=ZIP_TIME)
            info.create_system = 3
            info.external_attr = (0o100000 | mode) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(info, path.read_bytes())

    with zipfile.ZipFile(out) as archive:
        if archive.testzip() is not None:
            fail(f"{label}: zip integrity test failed")
        names = set(archive.namelist())
        expected = {rel for rel, _, _ in files}
        if names != expected:
            fail(f"{label}: unexpected archive contents {sorted(names ^ expected)}")
        for name in names:
            if any(bad in name for bad in mod["forbidden_payloads"]):
                fail(f"{label}: forbidden payload in archive: {name}")
        for required in ("module.prop", "customize.sh", "post-fs-data.sh",
                         "service.sh", "uninstall.sh", "bin/ds-preflight"):
            if required not in names:
                fail(f"{label}: archive is missing {required}")
        if label == "stable":
            for required in ("bin/ds-guard", "bin/ds-fix-container-systemd", "bin/ds-ftun-guard"):
                if required not in names:
                    fail(f"{label}: archive is missing {required}")
                info = archive.getinfo(required)
                if (info.external_attr >> 16) & 0o777 != 0o755:
                    fail(f"{label}: {required} is not stored as 0755")
        if label == "userns":
            for required in ("action.sh", "bin/ds-fix-container-systemd", "bin/ds-ftun-guard"):
                if required not in names:
                    fail(f"{label}: archive is missing {required}")
                info = archive.getinfo(required)
                if (info.external_attr >> 16) & 0o777 != 0o755:
                    fail(f"{label}: {required} is not stored as 0755")
            if WEBUI_INDEX not in names:
                fail(f"{label}: archive is missing {WEBUI_INDEX}")
            else:
                info = archive.getinfo(WEBUI_INDEX)
                if (info.external_attr >> 16) & 0o777 != 0o644:
                    fail(f"{label}: {WEBUI_INDEX} is not stored as 0644")
        if "kernel/SHA256SUMS" not in names:
            fail(f"{label}: archive is missing kernel/SHA256SUMS")
    return out


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=str(ROOT / "dist"))
    args = ap.parse_args(argv[1:])
    out_dir = Path(args.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    if not PREFLIGHT.is_file():
        fail("ds-preflight/bin/ds-preflight is missing; run make device first")

    for mod, label, checker in ((STABLE, "stable", check_stable),
                                (USERNS, "userns", check_userns)):
        check_scripts(mod, label)
        checker(mod)
        check_payloads(mod, label)
        check_preflight(mod, label)
        check_module_prop(mod, label)

    privacy_scan()

    if failures:
        print("package-antibrick: refusing to build", file=sys.stderr)
        for f in failures:
            print(f"  - {f}", file=sys.stderr)
        return 1

    built = [build(STABLE, out_dir), build(USERNS, out_dir)]

    lines = []
    for path in built:
        h = digest(path.read_bytes())
        lines.append(f"{h}  {path.name}")
        print(f"{path}\n  size={path.stat().st_size}\n  sha256={h}")
    (out_dir / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
