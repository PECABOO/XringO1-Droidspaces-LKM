#!/usr/bin/env python3
"""Audit layouts and redirect prototypes for the VM-only task experiment."""
import hashlib
import importlib.util
import json
from pathlib import Path
import sys

root = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("ds_btf", root.parent / "Droidspaces-LKM/scripts/abi/compare-btf.py")
helper = importlib.util.module_from_spec(spec)
spec.loader.exec_module(helper)
device_path = root.parent / "evidence/jinghu-20261128/vmlinux.btf"
compiled = helper.BTF(Path(sys.argv[1]))
fork_stage = "--fork" in sys.argv[2:]
sbowner_stage = "--sbowner" in sys.argv[2:]
mntanon_stage = "--mntanon" in sys.argv[2:] or sbowner_stage
mnttree_stage = "--mnttree" in sys.argv[2:] or mntanon_stage
mntlife_stage = "--mntlife" in sys.argv[2:] or mnttree_stage
nsfs_stage = "--nsfs" in sys.argv[2:] or mntlife_stage
fscontext_stage = "--fscontext" in sys.argv[2:] or nsfs_stage
exec_stage = "--exec" in sys.argv[2:] or fscontext_stage
device = helper.BTF(device_path)
left, right = compiled.aggregates(), device.aggregates()
def typedef_layout(btf, name):
    item = next((t for t in btf.types if t["name"] == name and t["kind"] == 8), None)
    while item and item["kind"] in (8, 9, 10, 11, 18):
        ident = item["size"]
        item = btf.types[ident]
    if item and item["kind"] in (4, 5):
        return (item["size"], btf.fields(ident))
    return None
left["rcuref_t"] = typedef_layout(compiled, "rcuref_t")
right["rcuref_t"] = typedef_layout(device, "rcuref_t")
names = ("user_namespace", "uid_gid_map", "uid_gid_extent", "ucounts", "cred",
         "ns_common", "proc_ns_operations", "task_struct", "thread_info", "nsproxy",
         "seq_file", "file", "inode", "proc_ops", "ctl_table_set", "pid_entry",
         "kernel_clone_args", "fs_struct", "pt_regs", "rcuref_t")
if exec_stage:
    # mnt_idmap is intentionally opaque in the public kernel header; this
    # module only passes its pointer, and does not access its private fields.
    names += ("mm_struct", "linux_binprm", "cpu_vfs_cap_data")
if fscontext_stage:
    names += ("fs_context", "fs_context_operations", "file_system_type", "fc_log",
              "dentry", "super_block", "net", "path")
if nsfs_stage:
    names += ("proc_inode", "dir_context", "delayed_call", "file_operations", "inode_operations")
if mntlife_stage:
    names += ("mnt_namespace", "rb_root")
if mnttree_stage:
    names += ("mount", "vfsmount", "rw_semaphore", "kstatmount", "klistmount")
layouts = {name: {"match": left.get(name) is not None and left[name] == right.get(name),
                  "compiled": left.get(name), "device": right.get(name)} for name in names}
functions = {
    "prepare_creds": "ds_userns_prepare_creds",
    "__put_cred": "ds_userns_put_cred",
    "put_cred_rcu": "ds_userns_put_cred_rcu",
    **{name: "ds_un_" + name for name in ("alloc_ucounts", "put_ucounts", "inc_ucount", "dec_ucount",
        "inc_rlimit_ucounts", "dec_rlimit_ucounts", "inc_rlimit_get_ucounts", "dec_rlimit_put_ucounts")},
    "proc_tgid_base_lookup": "ds_userns_tgid_lookup",
    "proc_tid_base_lookup": "ds_userns_tid_lookup",
    "proc_tgid_base_readdir": "ds_userns_tgid_readdir",
    "proc_tid_base_readdir": "ds_userns_tid_readdir",
    **{"__arm64_sys_" + name: "__arm64_sys_ds_" + name for name in (
        "getuid", "geteuid", "getgid", "getegid", "setuid", "setgid", "setreuid", "setregid",
        "setresuid", "setresgid", "getresuid", "getresgid", "setfsuid", "setfsgid", "getgroups", "setgroups")},
    "kernel_clone": "task_clone",
    "__arm64_sys_execve": "task_exec",
    "__arm64_sys_execveat": "task_execat",
    "__arm64_sys_unshare": "task_unshare",
    "cap_task_fix_setuid": "ds_task_cap_fix_setuid",
}
lf, rf = compiled.functions(), device.functions()
if fork_stage or exec_stage:
    functions["copy_creds"] = "ds_userns_copy_creds"
if exec_stage:
    functions.update({"mm_init": "ds_exec_mm_init", "__mmdrop": "ds_exec_mmdrop",
                      "cap_bprm_creds_from_file": "ds_exec_cap_bprm_creds_from_file"})
if fscontext_stage:
    functions.update({name: "ds_fsc_" + name for name in (
        "alloc_fs_context", "fs_context_for_mount", "fs_context_for_submount",
        "fs_context_for_reconfigure", "vfs_dup_fs_context", "put_fs_context")})
    functions.update({"__arm64_sys_" + name: "ds_fsc_sys_" + name for name in (
        "mount", "fsopen", "fsconfig", "fsmount", "fspick", "open_tree",
        "move_mount", "mount_setattr", "pivot_root", "chroot")})
    functions["__arm64_sys_umount"] = "ds_fsc_sys_umount2"
if nsfs_stage:
    functions.update({"proc_ns_dir_lookup": "ds_nsf_proc_ns_dir_lookup",
                      "proc_ns_dir_readdir": "ds_nsf_proc_ns_dir_readdir",
                      "ns_ioctl": "ds_nsf_ioctl",
                      "__arm64_sys_open_tree_attr": "ds_nsf_sys_open_tree_attr",
                      "__arm64_sys_setns": "ds_nsf_sys_setns"})
if mntlife_stage:
    functions.update({"alloc_mnt_ns": "ds_mnl_alloc_mnt_ns",
                      "free_mnt_ns": "ds_mnl_free_mnt_ns",
                      "mnt_ns_release": "ds_mnl_mnt_ns_release"})
if mnttree_stage:
    functions.update({name: "ds_mtt_" + name for name in (
        "copy_mnt_ns", "put_mnt_ns", "alloc_mnt_ns", "free_mnt_ns", "mnt_ns_release", "namespace_unlock")})
    functions.update({"__arm64_sys_statmount": "__arm64_sys_ds_mtt_statmount",
                      "__arm64_sys_listmount": "__arm64_sys_ds_mtt_listmount"})
if mntanon_stage:
    functions["dissolve_on_fput"] = "ds_mtt_dissolve_on_fput"
if sbowner_stage:
    functions.update({"alloc_super": "ds_sbo_alloc_super",
                      "destroy_super_work": "ds_sbo_destroy_super_work"})
prototypes = {native: {"replacement": replacement, "match": replacement in lf and lf[replacement] == rf.get(native),
    "compiled": lf.get(replacement), "device": rf.get(native)} for native, replacement in functions.items()}
if mnttree_stage:
    for native in ("alloc_mnt_ns", "free_mnt_ns", "mnt_ns_release"):
        replacement = "ds_mnl_" + native
        prototypes[native + " [empty-fixture]"] = {
            "replacement": replacement, "match": replacement in lf and lf[replacement] == rf.get(native),
            "compiled": lf.get(replacement), "device": rf.get(native)}
if sbowner_stage:
    for native, replacement in (("alloc_super [dispatcher]", "ds_sbo_alloc_super_dispatch"),
                                 ("destroy_super_work [dispatcher]", "ds_sbo_destroy_super_work_dispatch")):
        original = native.split(" [", 1)[0]
        prototypes[native] = {"replacement": replacement,
            "match": replacement in lf and lf[replacement] == rf.get(original),
            "compiled": lf.get(replacement), "device": rf.get(original)}
errors = ["layout:" + name for name, check in layouts.items() if not check["match"]]
errors += ["prototype:" + name for name, check in prototypes.items() if not check["match"]]
result = {"pass": not errors, "errors": errors, "layouts": layouts, "prototypes": prototypes,
          "device_btf_sha256": hashlib.sha256(device_path.read_bytes()).hexdigest(),
          "scope": "VM-only fs_context ownership; real child filesystems/new namespaces blocked; not a device sandbox or complete ABI proof" if fscontext_stage else
                   "VM-only ordinary exec with privileged files/new namespaces blocked; not a device sandbox or complete ABI proof" if exec_stage else
                   "VM-only fork/threads with exec/new namespaces blocked; not a device sandbox or complete ABI proof" if fork_stage else
                   "VM-only task attachment with fork/exec blocked; not a device sandbox or complete ABI proof"}
if nsfs_stage:
    result["scope"] = "VM-only namespace handles and owner queries; child mounts/setns blocked; not a device sandbox or complete ABI proof"
if mntlife_stage:
    result["scope"] = "VM-only unpublished empty mount namespace allocation and passive/RCU lifetime; native mount task/topology and stat/listmount cleanup NOT redirected; not a working sandbox"
if mnttree_stage:
    result["scope"] = "VM-only real mount topology fixture, HOST locks/state and query passive cleanup; no task/nsproxy installation or real child mount syscalls; not a working sandbox"
if mntanon_stage:
    result["scope"] = "VM-only anonymous detached mount tree and FMODE_NEED_UNMOUNT close/dissolve; shared HOST lock/state; no task/nsproxy install or child mount syscall support"
    origin = json.loads((root / "userns-mntanon/mntanon-origin.json").read_text())
    result["native_source_functions"] = origin["exact_functions"]
    result["native_source_sha256"] = origin["native_source_sha256"]
    result["source_audit_note"] = origin["device_btf_note"]
if sbowner_stage:
    result["scope"] = "VM-only child-owned tmpfs superblock/fsmount owner lifecycle; limited fsopen/fsconfig/fsmount; mount attachment and other filesystem types denied"
    result["native_source_sha256"] = json.loads((root / "userns-sbowner/superowner-origin.json").read_text())["source_sha256"]
output = "artifacts/userns-sbowner-abi-audit.json" if sbowner_stage else "artifacts/userns-mntanon-abi-audit.json" if mntanon_stage else "artifacts/userns-mnttree-abi-audit.json" if mnttree_stage else "artifacts/userns-mntlife-abi-audit.json" if mntlife_stage else "artifacts/userns-nsfs-abi-audit.json" if nsfs_stage else "artifacts/userns-fscontext-abi-audit.json" if fscontext_stage else "artifacts/userns-exec-abi-audit.json" if exec_stage else "artifacts/userns-fork-abi-audit.json" if fork_stage else "artifacts/userns-task-abi-audit.json"
(root / output).write_text(json.dumps(result, indent=2) + "\n")
print(json.dumps({"layouts": len(layouts), "prototypes": len(prototypes), "errors": errors, "pass": not errors}))
if errors:
    raise SystemExit(1)
