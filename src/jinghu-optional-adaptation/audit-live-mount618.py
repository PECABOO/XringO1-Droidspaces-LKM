#!/usr/bin/env python3
"""Compare the live 6.18 mount replacements with the phone's BTF."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location(
    "ds_btf", HERE.parent / "Droidspaces-LKM" / "scripts" / "abi" / "compare-btf.py"
)
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)

parser = argparse.ArgumentParser()
parser.add_argument("module_btf", type=Path)
parser.add_argument("device_btf", type=Path)
parser.add_argument("--output", type=Path, required=True)
parser.add_argument(
    "--device-label",
    default="Xiaomi 15S Pro / dijun / 6.18.21-g284297031c53",
    help="Human-readable device and kernel label for the audit record",
)
args = parser.parse_args()

module = helper.BTF(args.module_btf)
device = helper.BTF(args.device_btf)
module_functions = module.functions()
device_functions = device.functions()
replacements = {
    "cap_task_prctl": "ds_userns_cap_task_prctl",
    "fuse_conn_init": "ds_userns_fuse_conn_init_native",
    "alloc_mnt_ns": "ds_userns_alloc_mnt_ns",
    "copy_mnt_ns": "ds_userns_copy_mnt_ns",
    "put_mnt_ns": "ds_userns_put_mnt_ns",
    "free_mnt_ns": "ds_userns_free_mnt_ns",
    "mnt_ns_release": "ds_userns_mnt_ns_release",
    "mnt_ns_release_rcu": "ds_userns_mnt_ns_release_rcu",
    "mnt_ns_tree_remove": "ds_userns_mnt_ns_tree_remove",
    "namespace_unlock": "ds_userns_namespace_unlock",
    "__arm64_sys_statmount": "__arm64_sys_ds_statmount",
    "__arm64_sys_listmount": "__arm64_sys_ds_listmount",
    "__arm64_sys_reboot": "__arm64_sys_ds_reboot",
    "__arm64_sys_memfd_create": "__arm64_sys_ds_memfd_create",
}

checks = {}
for native, replacement in replacements.items():
    compiled = module_functions.get(replacement)
    expected = device_functions.get(native)
    checks[native] = {
        "replacement": replacement,
        "device_prototype_present": expected is not None,
        "replacement_prototype_present": compiled is not None,
        "match": compiled is not None and expected is not None and compiled == expected,
        "compiled": compiled,
        "device": expected,
    }

result = {
    "pass": all(row["match"] for row in checks.values()),
    "device": args.device_label,
    "device_btf_sha256": hashlib.sha256(args.device_btf.read_bytes()).hexdigest(),
    "module_btf_sha256": hashlib.sha256(args.module_btf.read_bytes()).hexdigest(),
    "replacements": checks,
}
args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
print(json.dumps({
    "pass": result["pass"],
    "replacement_count": len(checks),
    "missing_device_prototypes": [n for n, r in checks.items() if not r["device_prototype_present"]],
    "missing_module_prototypes": [n for n, r in checks.items() if not r["replacement_prototype_present"]],
    "prototype_mismatches": [n for n, r in checks.items() if r["device_prototype_present"] and r["replacement_prototype_present"] and not r["match"]],
}))
if not result["pass"]:
    raise SystemExit(1)
