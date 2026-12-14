#!/usr/bin/env python3
"""Run bounded module regressions in QEMU using the unmodified device kernel."""
import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import time

cli = argparse.ArgumentParser(description=__doc__)
cli.add_argument("target", choices=("devtmpfs", "userns-core", "userns-task", "userns-fork", "userns-exec", "userns-fscontext", "userns-nsfs", "userns-mntlife", "userns-mnttree", "userns-mntanon", "userns-sbowner"))
cli.add_argument("--fscontext-runs", type=int, choices=range(1, 6), default=1,
                 help="Repeat complete fscontext suites in one boot; >1 uses separate stress logs.")
cli.add_argument("--handle-runs", type=int, choices=range(1, 6), default=1,
                 help="Repeat complete nsfs/mntlife suites in one boot; >1 uses separate stress logs.")
cli.add_argument("--timeout", type=int, choices=range(30, 901), default=180,
                 help="Bounded QEMU wall-clock limit; lifetime assertions keep their own 5-second limit.")
args = cli.parse_args()
exec_targets = ("userns-exec", "userns-fscontext", "userns-nsfs", "userns-mntlife", "userns-mnttree", "userns-mntanon", "userns-sbowner")
context_targets = ("userns-fscontext", "userns-nsfs", "userns-mntlife", "userns-mnttree", "userns-mntanon", "userns-sbowner")
nsfs_targets = ("userns-nsfs", "userns-mntlife", "userns-mnttree", "userns-mntanon", "userns-sbowner")
if args.fscontext_runs != 1 and args.target not in context_targets:
    cli.error("--fscontext-runs requires a target containing the fscontext suite")
if args.handle_runs != 1 and args.target not in nsfs_targets:
    cli.error("--handle-runs requires a target containing the nsfs suite")
run_label = args.target + (f"-fscontext-stress{args.fscontext_runs}" if args.fscontext_runs > 1 else "")
run_label += f"-handle-stress{args.handle_runs}" if args.handle_runs > 1 else ""
root = Path(__file__).resolve().parent.parent
vm = root / "vm"
stage = Path(os.environ.get("DS_VM_STAGE", str(vm)))
stage.mkdir(parents=True, exist_ok=True)
reference = root.parent / "Droidspaces-LKM/tests/vm"
for source, output in ((reference / "load-module.c", "load-module"),
                       (reference / "userns-core.c", "userns-core-test")):
    subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", str(source), "-o", str(stage / output)], check=True)

if args.target == "devtmpfs":
    test = """
/load-module /devtmpfs.ko watch_devices=1
test "$(cat /sys/module/ds_devtmpfs/parameters/ready)" = Y
/devtmpfs-test
/load-module /fixture.ko
/devtmpfs-test --hotplug
rmmod ds_devtmpfs_fixture
if rmmod ds_devtmpfs; then echo UNEXPECTED_MODULE_UNLOAD; exit 1; fi
test "$(cat /sys/module/ds_devtmpfs/parameters/errors)" = 0
"""
elif args.target == "userns-core":
    test = """
for round in 1 2; do
    /load-module /userns.ko
    /userns-core-test
    rmmod ds_userns_core_test
    test ! -e /proc/ds_userns_test
done
"""
else:
    subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", "-pthread",
                    *(["-DDS_USERNS_FORK=1"] if args.target == "userns-fork" or args.target in exec_targets else []),
                    *(["-DDS_USERNS_EXEC=1"] if args.target in exec_targets else []),
                    str(vm / "userns-task-test.c"), "-o", str(stage / "userns-task-test")], check=True)
    test = """
echo host-secret > /data/host-root-secret
chmod 600 /data/host-root-secret
touch /data/ordinary-user-file
chown 1000:1000 /data/ordinary-user-file
chmod 600 /data/ordinary-user-file
/load-module /userns-task.ko
grep -q 'ready=1' /proc/ds_userns_task
/userns-task-test
cat /proc/ds_userns_task
test "$(cat /proc/ds_userns_task | cut -d' ' -f1)" = userns=0
cat /proc/ds_userns_task
"""
    if args.target in context_targets:
        subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra",
                        *(["-DDS_SBOWNER_STAGE=1"] if args.target == "userns-sbowner" else []),
                        str(vm / "userns-fscontext-test.c"), "-o", str(stage / "userns-fscontext-test")], check=True)
        test += """
mount -t tmpfs -o size=1m tmpfs /tmp
echo root-smoke > /tmp/native-root-mount
mount -o remount,ro /tmp
mount -o remount,rw /tmp
umount /tmp
echo INITIAL_NS_MOUNT_SMOKE_PASS
/userns-fscontext-test
test "$(cat /proc/ds_userns_fscontext)" = private=0
test "$(cat /proc/ds_userns_task | cut -d' ' -f1)" = userns=0
cat /proc/ds_userns_task
cat /proc/ds_userns_fscontext
"""
    if args.target in nsfs_targets:
        subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", "-pthread",
                        str(vm / "userns-nsfs-test.c"), "-o", str(stage / "userns-nsfs-test")], check=True)
        test += """
/userns-nsfs-test
test "$(cat /proc/ds_userns_task | cut -d' ' -f1)" = userns=0
cat /proc/ds_userns_task
"""
    if args.target in ("userns-mntlife", "userns-mnttree", "userns-mntanon"):
        subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", "-pthread",
                        str(vm / "userns-mntlife-test.c"), "-o", str(stage / "userns-mntlife-test")], check=True)
        test += """
/userns-mntlife-test
test "$(cat /proc/ds_userns_task | cut -d' ' -f1)" = userns=0
test "$(cat /proc/ds_userns_mntlife)" = mount_objects=0
cat /proc/ds_userns_task
cat /proc/ds_userns_mntlife
"""
    if args.target in ("userns-mnttree", "userns-mntanon", "userns-sbowner"):
        subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", "-pthread",
                        *(["-DDS_SBOWNER_STAGE=1"] if args.target == "userns-sbowner" else []),
                        str(vm / "userns-mnttree-test.c"), "-o", str(stage / "userns-mnttree-test")], check=True)
        test += """
mkdir -p /data/tree
mount -t tmpfs -o size=8m,mode=1777 tmpfs /data/tree
mkdir -p /data/tree/a /data/tree/b
mount -t tmpfs -o size=1m,mode=1777,nodev,nosuid,noexec tmpfs /data/tree/a
mkdir -p /data/tree/a/nested
mount -t tmpfs -o size=1m,mode=1777 tmpfs /data/tree/a/nested
mount -t tmpfs -o size=1m,mode=1777 tmpfs /data/tree/b
mount --make-rshared /data/tree
cat /proc/self/mountinfo > /data/mountinfo-before
/userns-mnttree-test
"""
        if args.target in ("userns-mntanon", "userns-sbowner"):
            subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", "-pthread",
                            *(["-DDS_SBOWNER_STAGE=1"] if args.target == "userns-sbowner" else []),
                            str(vm / "userns-mntanon-test.c"), "-o", str(stage / "userns-mntanon-test")], check=True)
            test += """
/userns-mntanon-test
"""
        if args.target == "userns-sbowner":
            subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-Wextra", "-pthread",
                            str(vm / "userns-sbowner-test.c"), "-o", str(stage / "userns-sbowner-test")], check=True)
            test += """
/userns-sbowner-test
"""
        test += """
cmp /proc/self/mountinfo /data/mountinfo-before
test "$(cat /proc/ds_userns_mnttree)" = tree_objects=0
test "$(cat /proc/ds_userns_task | cut -d' ' -f1)" = userns=0
umount /data/tree/a/nested
umount /data/tree/a
umount /data/tree/b
umount /data/tree
echo INITIAL_MOUNTINFO_UNCHANGED_AND_CLEANUP_PASS
"""
if args.fscontext_runs > 1:
    test = test.replace("\n/userns-fscontext-test\n",
                        "\nfor suite in " + " ".join(str(i) for i in range(1, args.fscontext_runs + 1)) +
                        "; do\necho FSCONTEXT_FULL_SUITE_RUN=$suite\n/userns-fscontext-test\ndone\n", 1)
if args.handle_runs > 1:
    for executable in ("userns-nsfs-test", "userns-mntlife-test", "userns-mnttree-test", "userns-mntanon-test", "userns-sbowner-test"):
        test = test.replace("\n/" + executable + "\n",
                            "\nfor suite in " + " ".join(str(i) for i in range(1, args.handle_runs + 1)) +
                            "; do\necho " + executable.upper().replace("-", "_") +
                            "_FULL_SUITE_RUN=$suite\n/" + executable + "\ndone\n", 1)
failure_diagnostics = """
if test "$result" != 0; then
    echo USERNS_FAILURE_DIAGNOSTICS_BEGIN
    for observation in 1 2 3; do
        for state in /proc/ds_userns_task /proc/ds_userns_fscontext /proc/ds_userns_mntlife /proc/ds_userns_mnttree; do
            if test -e "$state"; then echo "$state"; cat "$state"; fi
        done
        sleep 1
    done
    echo USERNS_FAILURE_DIAGNOSTICS_END
fi
""" if args.target.startswith("userns-") else ""
init = ("#!/bin/sh\nexport PATH=/bin\n/bin/busybox --install -s /bin\n"
        "mount -t proc proc /proc\nmount -t sysfs sysfs /sys\n"
        "echo 0 > /proc/sys/kernel/kptr_restrict\n"
        "cat > /run-test <<'DS_SCRIPT'\n#!/bin/sh\nset -e\n" + test +
        "\nDS_SCRIPT\nsh /run-test\nresult=$?\n" + failure_diagnostics + "\necho DS_" + run_label.upper().replace("-", "_") +
        "_VM_RESULT=$result\npoweroff -f\n").encode()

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


for directory in ("bin", "dev", "proc", "sys", "tmp", "data", "data/local", "data/local/tmp"):
    entry(directory, stat.S_IFDIR | 0o755)
entry("dev/console", stat.S_IFCHR | 0o600, rmajor=5, rminor=1)
entry("dev/null", stat.S_IFCHR | 0o666, rmajor=1, rminor=3)
entry("bin/busybox", stat.S_IFREG | 0o755, (stage / "busybox-static/bin/busybox").read_bytes())
if args.target in exec_targets:
    entry("bin/suid-busybox", stat.S_IFREG | 0o4755, (stage / "busybox-static/bin/busybox").read_bytes())
entry("bin/sh", stat.S_IFLNK | 0o777, b"busybox")
entry("init", stat.S_IFREG | 0o755, init)
entry("load-module", stat.S_IFREG | 0o755, (stage / "load-module").read_bytes())
if args.target == "devtmpfs":
    for name, source in (("devtmpfs.ko", "ds_devtmpfs.ko"),
                         ("fixture.ko", "ds_devtmpfs_fixture.ko"),
                         ("devtmpfs-test", "ds-devtmpfs-test")):
        entry(name, stat.S_IFREG | 0o755, (root / "artifacts" / source).read_bytes())
elif args.target == "userns-core":
    entry("userns.ko", stat.S_IFREG | 0o644, (vm / "experiments/ds_userns_core_test.ko").read_bytes())
    entry("userns-core-test", stat.S_IFREG | 0o755, (stage / "userns-core-test").read_bytes())
else:
    module = {"userns-fork": "ds_userns_fork_test.ko", "userns-exec": "ds_userns_exec_test.ko", "userns-fscontext": "ds_userns_fscontext_test.ko", "userns-nsfs": "ds_userns_nsfs_test.ko", "userns-mntlife": "ds_userns_mntlife_test.ko", "userns-mnttree": "ds_userns_mnttree_test.ko", "userns-mntanon": "ds_userns_mntanon_test.ko", "userns-sbowner": "ds_userns_sbowner_test.ko"}.get(args.target, "ds_userns_task_test.ko")
    entry("userns-task.ko", stat.S_IFREG | 0o644, (vm / "experiments" / module).read_bytes())
    entry("userns-task-test", stat.S_IFREG | 0o755, (stage / "userns-task-test").read_bytes())
    if args.target in context_targets:
        entry("userns-fscontext-test", stat.S_IFREG | 0o755, (stage / "userns-fscontext-test").read_bytes())
    if args.target in nsfs_targets:
        entry("userns-nsfs-test", stat.S_IFREG | 0o755, (stage / "userns-nsfs-test").read_bytes())
    if args.target in ("userns-mntlife", "userns-mnttree", "userns-mntanon", "userns-sbowner"):
        entry("userns-mntlife-test", stat.S_IFREG | 0o755, (stage / "userns-mntlife-test").read_bytes())
    if args.target in ("userns-mnttree", "userns-mntanon", "userns-sbowner"):
        entry("userns-mnttree-test", stat.S_IFREG | 0o755, (stage / "userns-mnttree-test").read_bytes())
    if args.target in ("userns-mntanon", "userns-sbowner"):
        entry("userns-mntanon-test", stat.S_IFREG | 0o755, (stage / "userns-mntanon-test").read_bytes())
    if args.target == "userns-sbowner":
        entry("userns-sbowner-test", stat.S_IFREG | 0o755, (stage / "userns-sbowner-test").read_bytes())
entry("TRAILER!!!", 0)
initrd = stage / (run_label + ".cpio.gz")
initrd.write_bytes(gzip.compress(archive))
log = root / "artifacts" / (run_label + "-vm-console.txt")
command = ["qemu-system-aarch64", "-machine", "virt", "-cpu", "max", "-m", "2048", "-smp", "2",
           "-nographic", "-monitor", "none", "-nic", "none", "-no-reboot",
           "-kernel", str(vm / "inputs/Image"), "-initrd", str(initrd),
           "-append", "console=ttyAMA0 earlycon=pl011,0x9000000 rdinit=/init nokaslr selinux=0 panic=-1"]
run_inputs = None
if args.target in ("userns-mnttree", "userns-mntanon", "userns-sbowner"):
    input_names = ["prepare-userns-mnttree.py", "audit-userns-task.py", "build-wsl.sh", "vm/run-tests.py",
        "vm/lifetime-wait.h", "vm/userns-task-test.c", "vm/userns-fscontext-test.c", "vm/userns-nsfs-test.c",
        "vm/userns-mntlife-test.c", "vm/userns-mnttree-test.c", "vm/mnttree.h", "vm/mnttree-uapi.h",
        "vm/mnttree-fixture.c", "vm/mntlife-native-mount.h"]
    if args.target in ("userns-mntanon", "userns-sbowner"):
        input_names += ["prepare-userns-mntanon.py", "vm/userns-mntanon-test.c"]
    if args.target == "userns-sbowner":
        input_names += ["prepare-userns-sbowner.py", "vm/userns-sbowner-test.c", "vm/sbowner-uapi.h"]
    stage_name = {"userns-mnttree": "userns-mnttree", "userns-mntanon": "userns-mntanon",
                  "userns-sbowner": "userns-sbowner"}[args.target]
    input_names += [path.relative_to(root).as_posix() for path in (root / stage_name).rglob("*")
                    if path.is_file() and (path.suffix in (".c", ".h", ".S", ".json") or path.name == "Makefile")]
    run_inputs = {"target": args.target, "fscontext_runs": args.fscontext_runs, "handle_runs": args.handle_runs,
        "qemu_timeout_seconds": args.timeout,
        "module_sha256": hashlib.sha256((vm / "experiments" / module).read_bytes()).hexdigest(),
        "image_sha256": hashlib.sha256((vm / "inputs/Image").read_bytes()).hexdigest(),
        "initrd_sha256": hashlib.sha256(initrd.read_bytes()).hexdigest(),
        "source_sha256": {name: hashlib.sha256((root / name).read_bytes()).hexdigest() for name in sorted(set(input_names))}}
with log.open("w") as stream:
    try:
        result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, timeout=args.timeout)
    except subprocess.TimeoutExpired:
        raise SystemExit("QEMU timeout; inspect " + str(log))
text = log.read_text(errors="replace")
if run_inputs is not None:
    run_inputs["qemu_returncode"] = result.returncode
    run_inputs["log_sha256"] = hashlib.sha256(log.read_bytes()).hexdigest()
    (root / "artifacts" / (run_label + "-inputs.json")).write_text(json.dumps(run_inputs, indent=2) + "\n")
print("\n".join(text.splitlines()[-55:]))
marker = "DS_" + run_label.upper().replace("-", "_") + "_VM_RESULT=0"
if result.returncode or marker not in text or any(word in text for word in ("BUG:", "WARNING:", "Oops", "Kernel panic")):
    raise SystemExit("VM regression failed; inspect " + str(log))
print("PASS:", log)
