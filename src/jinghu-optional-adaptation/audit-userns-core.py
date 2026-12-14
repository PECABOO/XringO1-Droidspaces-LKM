#!/usr/bin/env python3
"""Compare the isolated USER_NS core's accessed layouts with the device BTF."""
import hashlib
import importlib.util
import json
from pathlib import Path
import sys

root = Path(__file__).resolve().parent
module_btf = Path(sys.argv[1])
spec = importlib.util.spec_from_file_location("ds_btf", root.parent / "Droidspaces-LKM/scripts/abi/compare-btf.py")
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)
device_btf = root.parent / "evidence/jinghu-20261128/vmlinux.btf"
build = helper.BTF(module_btf).aggregates()
device = helper.BTF(device_btf).aggregates()
names = ("user_namespace", "uid_gid_map", "uid_gid_extent", "ucounts", "cred",
         "uts_namespace", "ns_common", "proc_ns_operations", "task_struct",
         "thread_info", "nsproxy", "seq_file", "file", "proc_ops", "ctl_table_set")
checks = {name: {"build": build.get(name), "device": device.get(name),
                 "match": name in build and build[name] == device.get(name)}
          for name in names}
errors = [name for name, check in checks.items() if not check["match"]]
result = {"layouts": checks, "errors": errors, "pass": not errors,
          "device_btf_sha256": hashlib.sha256(device_btf.read_bytes()).hexdigest(),
          "scope": "Isolated VM core layout audit only; no native task attachment or sandbox claim"}
(root / "artifacts/userns-core-layout-audit.json").write_text(json.dumps(result, indent=2) + "\n")
print(json.dumps({"layouts": len(names), "errors": errors, "pass": not errors}))
if errors:
    raise SystemExit(1)
