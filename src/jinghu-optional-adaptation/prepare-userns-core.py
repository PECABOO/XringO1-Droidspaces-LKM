#!/usr/bin/env python3
"""Prepare isolated 6.18 USER_NS core tests, with no native entry replacement."""
import hashlib
import json
import os
from pathlib import Path
import re

root = Path(__file__).resolve().parent
reference = root.parent / "Droidspaces-LKM/src/userns"
_ksrc = os.environ.get("DS_KERNEL_SRC") or (
    os.path.join(os.environ["DS_KERNEL_TREE"], "src") if os.environ.get("DS_KERNEL_TREE") else ""
)
if not _ksrc:
    raise SystemExit("Set DS_KERNEL_SRC or DS_KERNEL_TREE before running.")
kernel = Path(_ksrc)
out = root / "userns-core"
out.mkdir(exist_ok=True)
sources = {}


def read(base, name):
    value = (base / name).read_text()
    sources[str(base / name)] = hashlib.sha256((base / name).read_bytes()).hexdigest()
    return value


def replace(value, old, new):
    assert value.count(old) == 1, old
    return value.replace(old, new)


names = read(reference, "names.h")
extra = ("init_ucounts", "inc_ucount", "dec_ucount", "alloc_ucounts", "put_ucounts",
         "inc_rlimit_ucounts", "dec_rlimit_ucounts", "inc_rlimit_get_ucounts",
         "dec_rlimit_put_ucounts", "is_rlimit_overlimit")
names = names.replace("#endif", "\n".join(f"#define {name} ds_un_{name}" for name in extra) + "\n#endif")
(out / "names.h").write_text(names)
(out / "test.h").write_text(read(reference, "test.h"))

main = read(reference, "main.c")
main = replace(main,
    '(strcmp(utsname()->release, "6.12.76-4k-gae4e2f4f997e-dirty") &&\n'
    '\t     strcmp(utsname()->release, "6.12.69-android16-6-g242e1a07f878-ab15865446-4k"))',
    'strcmp(utsname()->release, "6.18.21-android17-5-g284297031c53-abogki553682993-4k")')
# ns_common's public refcount API changed in 6.18.
main = re.sub(r"refcount_read\(&([\w.>\-]+)->ns.count\)", r"ns_ref_read(\1)", main)
main = main.replace("refcount_read(&init_user_ns.ns.count)", "ns_ref_read(&init_user_ns)")
# The private 6.18 accounting table also owns a reference, unlike the
# native !USER_NS accounting used by the original 6.12 isolated tests.
assert main.count("ns_ref_read(owner) != 2") == 2
main = main.replace("ns_ref_read(owner) != 2", "ns_ref_read(owner) != 3")
(out / "main.c").write_text(main)

user = read(reference, "user_namespace.c")
user = replace(user, 'ret = ns_alloc_inum(&ns->ns);', 'ret = ns_common_init(ns);')
user = replace(user, '\tns->ns.ops = &userns_operations;\n\n\trefcount_set(&ns->ns.count, 1);\n', '')
user = user.replace("ns_free_inum(&ns->ns)", "ns_common_free(ns)")
user = replace(user, "refcount_dec_and_test(&parent->ns.count)", "ns_ref_put(parent)")
user = replace(user, 'static inline struct user_namespace *to_user_ns(struct ns_common *ns)\n{\n\treturn container_of(ns, struct user_namespace, ns);\n}\n\n', '')
user = replace(user, '\t.type\t\t= CLONE_NEWUSER,\n', '')
(out / "user_namespace.c").write_text(user)

cred = read(reference, "credentials.c")
cred = replace(cred, '#include "test.h"', '#include "test.h"\n/* These credentials retain their native initial-namespace ucounts. */\nextern void native_put_ucounts(struct ucounts *) __asm__("put_ucounts");')
cred = replace(cred, 'put_ucounts(cred->ucounts)', 'native_put_ucounts(cred->ucounts)')
(out / "credentials.c").write_text(cred)

uts = read(reference, "utsname.c")
uts = replace(uts, 'uts_ns = kmem_cache_alloc(uts_ns_cache, GFP_KERNEL);\n\tif (uts_ns)\n\t\trefcount_set(&uts_ns->ns.count, 1);', 'uts_ns = kmem_cache_zalloc(uts_ns_cache, GFP_KERNEL);')
uts = replace(uts, 'err = ns_alloc_inum(&ns->ns);', 'err = ns_common_init(ns);')
uts = replace(uts, '\tns->ns.ops = &utsns_operations;\n', '')
uts = replace(uts, 'ns_free_inum(&ns->ns)', 'ns_common_free(ns)')
uts = replace(uts, 'struct uts_namespace *copy_utsname(unsigned long flags,', 'struct uts_namespace *copy_utsname(u64 flags,')
uts = replace(uts, 'static inline struct uts_namespace *to_uts_ns(struct ns_common *ns)\n{\n\treturn container_of(ns, struct uts_namespace, ns);\n}\n\n', '')
uts = replace(uts, '\t.type\t\t= CLONE_NEWUTS,\n', '')
(out / "utsname.c").write_text(uts)

ucount = read(kernel, "kernel/ucount.c")
# Core-test objects must not enter the native !USER_NS accounting table:
# native put_ucounts has compiled away the namespace reference release.
sysctl_start = ucount.index("#ifdef CONFIG_SYSCTL\nstatic struct ctl_table_set *")
sysctl_end = ucount.index("static struct ucounts *find_ucounts")
ucount = ucount[:sysctl_start] + ucount[sysctl_end:]
ucount = ucount[:ucount.index("static __init int user_namespace_sysctl_init(void)")]
(out / "ucount.c").write_text(ucount)
(out / "origin.json").write_text(json.dumps({"sources": sources,
    "scope": "VM-only isolated objects; no task attachment, no hooks, private ucounts hash table; not sandbox support",
    "namespaceTree": "Private test objects are deliberately absent from the host namespace tree"}, indent=2) + "\n")
print("Prepared isolated 6.18 core in", out)
