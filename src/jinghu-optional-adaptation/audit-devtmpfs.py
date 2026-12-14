#!/usr/bin/env python3
"""Audit late devtmpfs structures, dynamic prototypes and actual device exports."""
import argparse
import importlib.util
import json
from pathlib import Path
import sys
from elftools.elf.elffile import ELFFile

sys.dont_write_bytecode = True


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--module-btf", type=Path, required=True)
    cli.add_argument("--module-elf", type=Path, required=True)
    cli.add_argument("--device-btf", type=Path, required=True)
    cli.add_argument("--imports", type=Path, required=True)
    cli.add_argument("--exports", type=Path, required=True)
    cli.add_argument("--output", type=Path, required=True)
    cli.add_argument("--fixture", action="store_true")
    args = cli.parse_args()
    root = Path(__file__).resolve().parent
    helper = load("ds_btf", root.parent / "Droidspaces-LKM/scripts/abi/compare-btf.py")
    signatures = load("ds_signatures", root / "audit-nat.py")
    build = helper.BTF(args.module_btf).aggregates()
    device_btf = helper.BTF(args.device_btf)
    device = device_btf.aggregates()
    errors, layouts, prototypes = [], {}, {}
    layout_names = ("miscdevice", "file_operations", "kernel_param", "kernel_param_ops") if args.fixture else ("task_struct", "thread_info", "device", "kobject", "kset",
                 "fs_struct", "fs_context", "fs_context_operations", "file_system_type",
                 "super_block", "inode", "dentry", "vfsmount", "cred", "completion",
                 "list_head", "mutex", "rw_semaphore", "kprobe", "kretprobe", "pt_regs")
    for name in layout_names:
        actual, expected = build.get(name), device.get(name)
        match = actual is not None and actual == expected
        layouts[name] = {"build": actual, "device": expected, "match": match}
        if not match:
            errors.append("layout:" + name)
    names = () if args.fixture else ("device_get_devnode", "fs_context_for_reconfigure", "get_fs_type", "kill_litter_super",
             "put_filesystem", "set_fs_pwd", "set_fs_root", "shmem_init_fs_context",
             "start_removing_path", "unshare_fs_struct", "vfs_kern_mount")
    variables = {}
    with args.module_elf.open("rb") as stream:
        for cu in ELFFile(stream).get_dwarf_info().iter_CUs():
            for die in cu.iter_DIEs():
                attr = die.attributes.get("DW_AT_name")
                if die.tag == "DW_TAG_variable" and attr and attr.value.decode() in {"ds_" + name for name in names} and "DW_AT_type" in die.attributes:
                    variables[attr.value.decode()] = signatures.dwarf_signature(die.get_DIE_from_attribute("DW_AT_type"))
    functions = device_btf.functions()
    for name in names:
        actual = variables.get("ds_" + name)
        if actual and actual[0] == "ptr":
            actual = actual[1]
        expected = signatures.normalize_btf(functions[name]) if name in functions else None
        match = actual is not None and actual == expected
        prototypes[name] = {"build": actual, "device": expected, "match": match}
        if not match:
            errors.append("prototype:" + name)
    imports = {line.split()[-1] for line in args.imports.read_text().splitlines() if line.strip()}
    exports = {line.strip().removeprefix("__ksymtab_") for line in args.exports.read_text().splitlines() if line.strip()}
    missing = sorted(imports - exports)
    errors.extend("unexported:" + name for name in missing)
    result = {"layouts": layouts, "prototypes": prototypes, "imports": len(imports),
              "unexported": missing, "errors": errors, "pass": not errors}
    args.output.write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps({"layouts": len(layouts), "prototypes": len(prototypes),
                      "imports": len(imports), "errors": errors, "pass": not errors}))
    if errors:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
