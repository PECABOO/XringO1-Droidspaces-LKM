#!/usr/bin/env python3
"""Stage the prepared 6.18.21 tree's original macvlan as an external module."""
import hashlib
import json
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parent
_tree_env = os.environ.get("DS_KERNEL_TREE")
if not _tree_env:
    raise SystemExit("Set DS_KERNEL_TREE (directory containing src/ and build/) before running.")
TREE = Path(_tree_env)
source_path = TREE / "src/drivers/net/macvlan.c"
original = source_path.read_bytes()
source = original.decode()
anchor = "static int __init macvlan_init_module(void)\n{\n\tint err;\n"
if source.count(anchor) != 1:
    raise SystemExit("unexpected macvlan init; refusing an unreviewed transformation")
gate = '''
\tconst char *release = utsname()->release;

\tif (strcmp(release, "6.18.21-android17-5-g284297031c53-abogki553682993-4k") &&
\t    strcmp(release, "6.18.21-android17-5-g1d099fcb35e0-abogki538445360-4k"))
\t\treturn -EOPNOTSUPP;
'''
source = source.replace("#include <linux/init.h>\n", "#include <linux/init.h>\n#include <linux/utsname.h>\n", 1)
source = source.replace("#include <linux/phy.h>\n", '#include <linux/phy.h>\n#include "symbols.h"\n', 1)
for kind, name in (("header_ops", "macvlan_hard_header_ops"), ("net_device_ops", "macvlan_netdev_ops")):
    old = f"static const struct {kind} {name} = {{"
    if source.count(old) != 1:
        raise SystemExit("unexpected ops table: " + name)
    source = source.replace(old, f"static struct {kind} {name} __ro_after_init = {{", 1)
for member, symbol in (("cache", "eth_header_cache"), ("cache_update", "eth_header_cache_update"),
                       ("ndo_fdb_dump", "ndo_dflt_fdb_dump")):
    import re
    source, count = re.subn(r"(\." + member + r"\s*=\s*)" + symbol + r"(,)", r"\g<1>NULL\g<2>", source)
    if count != 1:
        raise SystemExit("unexpected dynamic callback: " + symbol)
gate += '''
\terr = ds_resolve_macvlan_symbols();
\tif (err)
\t\treturn err;
\tmacvlan_hard_header_ops.cache = ds_eth_header_cache;
\tmacvlan_hard_header_ops.cache_update = ds_eth_header_cache_update;
\tmacvlan_netdev_ops.ndo_fdb_dump = ds_ndo_dflt_fdb_dump;
'''
source = source.replace(anchor, anchor + gate, 1)
source = source.replace('MODULE_DESCRIPTION("Driver for MAC address based VLANs");',
                        'MODULE_DESCRIPTION("Native 6.18.21 MACVLAN for two exact Android 17 releases");\nMODULE_VERSION("1.1.0");', 1)
out = ROOT / "macvlan"
out.mkdir(exist_ok=True)
(out / "macvlan.c").write_text(source)
origin = {
    "source": str(source_path),
    "source_sha256": hashlib.sha256(original).hexdigest(),
    "prepared_kernel_release": (TREE / "build/include/config/kernel.release").read_text().strip(),
    "changes": ["Exact two-release init gate", "External module description/version",
                "Resolve seven native unexported functions; populate three callbacks before registration",
                "Ops tables become read-only after init; original packet processing logic unchanged"],
    "output_sha256": hashlib.sha256(source.encode()).hexdigest(),
}
(out / "origin.json").write_text(json.dumps(origin, indent=2) + "\n")
print(json.dumps(origin, indent=2))
