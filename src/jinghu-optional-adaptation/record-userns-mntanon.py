#!/usr/bin/env python3
"""Validate and record the VM anonymous detached-mount lifetime stage."""
import datetime
import hashlib
import json
from pathlib import Path
import re

root = Path(__file__).resolve().parent


def sha(name):
    return hashlib.sha256((root / name).read_bytes()).hexdigest()


audit_name = 'artifacts/userns-mntanon-abi-audit.json'
audit = json.loads((root / audit_name).read_text())
assert audit['pass'] and not audit['errors']
assert len(audit['layouts']) == 43 and len(audit['prototypes']) == 74
origin = json.loads((root / 'userns-mntanon/mntanon-origin.json').read_text())
native_snapshot = 'artifacts/userns-mnttree-native/fs-namespace.c'
assert sha(native_snapshot) == origin['native_source_sha256']
runs = []
for index in (1, 2):
    name = f'artifacts/userns-mntanon-vm-run{index}.txt'
    text = (root / name).read_text()
    assert 'DS_USERNS_MNTANON_FSCONTEXT_STRESS3_HANDLE_STRESS3_VM_RESULT=0' in text
    assert not any(word in text for word in ('BUG:', 'WARNING:', 'Oops', 'Kernel panic',
                    'MNTTREE_QUERY_PAUSE_TIMEOUT', 'MNTANON_FAIL', 'MNTANON_FGET_FAILED'))
    counts = {stage: len(re.findall(r'^' + marker, text, re.M)) for stage, marker in (
        ('fscontext_rounds', 'FSCONTEXT_ROUND_PASS='), ('nsfs_rounds', 'NSFS_ROUND_PASS='),
        ('mntlife_rounds', 'MNTLIFE_ROUND_PASS='), ('mnttree_rounds', 'MNTTREE_ROUND_PASS='),
        ('mntanon_rounds', 'MNTANON_ROUND_PASS='), ('query_final_passes', 'MNTTREE_QUERY_FINAL_PASS'))}
    assert all(count == 24 for stage, count in counts.items() if stage != 'query_final_passes'), counts
    assert counts['query_final_passes'] == 9, counts
    assert text.count('USERNS_ORDINARY_EXEC_BOUNDARY_PASS') == 48
    assert text.count('USERNS_MNTTREE_EXEC_FD_PASS') == 24
    assert text.count('USERNS_MNTANON_TEST_PASS') == 3
    assert text.count('USERNS_MNTTREE_TEST_PASS') == 3
    assert 'INITIAL_MOUNTINFO_UNCHANGED_AND_CLEANUP_PASS' in text
    assert 'userns=0 ready=1 stage=anonymous-detached-tree initial-ref=3 initial-ref-baseline=3' in text
    assert 'private=0' in text and 'mount_objects=0' in text
    assert 'reboot: Power down' in text

    receipt_name = f'artifacts/userns-mntanon-vm-run{index}-inputs.json'
    receipt = json.loads((root / receipt_name).read_text())
    assert receipt['qemu_returncode'] == 0 and receipt['log_sha256'] == sha(name)
    assert receipt['fscontext_runs'] == 3 and receipt['handle_runs'] == 3
    assert receipt['module_sha256'] == sha('vm/experiments/ds_userns_mntanon_test.ko')
    assert receipt['image_sha256'] == sha('vm/inputs/Image')
    for path, expected in receipt['source_sha256'].items():
        assert sha(path) == expected, path
    runner_source = (root / 'vm/run-tests.py').read_text()
    assert 'test "$(cat /proc/ds_userns_mnttree)" = tree_objects=0' in runner_source

    waits = [int(value) for value in re.findall(r'waited_ms=(\d+)', text)]
    runs.append({'cold_boot': index, 'result': 'PASS', **counts,
        'ordinary_execs': 48, 'real_tree_handle_execs': 24,
        'max_observed_wait_ms': max(waits), 'guest_powered_off': True,
        'path': name, 'sha256': sha(name),
        'inputs_path': receipt_name, 'inputs_sha256': sha(receipt_name)})

inputs_path = next(path for path in (root / 'vm/inputs/inputs.json', root / 'vm/inputs.json') if path.exists())
inputs = json.loads(inputs_path.read_text())
assert sha('vm/inputs/Image') == inputs['sha256']['Image']
release = next(path for path in root.parent.iterdir() if path.name.endswith('KSU-v1.1.0.zip'))
release_hash = hashlib.sha256(release.read_bytes()).hexdigest()
assert release_hash == '7db9eb55f1365c70f9c1d19389cea9d2febc9dd99c91673b176a0f919b32ece6'

sources = ['prepare-userns-mntanon.py', 'record-userns-mntanon.py', 'audit-userns-task.py',
    'build-wsl.sh', 'vm/run-tests.py', 'vm/lifetime-wait.h', 'vm/userns-task-test.c',
    'vm/userns-fscontext-test.c', 'vm/userns-nsfs-test.c', 'vm/userns-mntlife-test.c',
    'vm/userns-mnttree-test.c', 'vm/userns-mntanon-test.c', 'vm/mnttree.h',
    'vm/mnttree-uapi.h', 'vm/mnttree-fixture.c', 'vm/mntlife-native-mount.h']
sources += [path.relative_to(root).as_posix() for path in (root / 'userns-mntanon').rglob('*')
    if path.is_file() and (path.suffix in ('.c', '.h', '.S', '.json') or path.name == 'Makefile')]
record = {
    'recorded_at': datetime.datetime.now().astimezone().isoformat(),
    'target': 'userns-mntanon', 'status': 'PASS_VM_ANONYMOUS_DETACHED_TREE_FIXTURE_ONLY',
    'scope': 'Native get_detached_copy/open_detached_copy plus FMODE_NEED_UNMOUNT close/dissolve and final passive owner release',
    'vm_kernel_release': inputs['release'], 'vm_image_sha256': sha('vm/inputs/Image'),
    'module_sha256': sha('vm/experiments/ds_userns_mntanon_test.ko'),
    'abi_audit': {'pass': True, 'layouts': 43, 'prototypes': 74,
        'path': audit_name, 'sha256': sha(audit_name),
        'static_source_functions': origin['exact_functions'], 'native_source_sha256': origin['native_source_sha256']},
    'cold_boot_runs': runs,
    'source_sha256': {name: sha(name) for name in sorted(set(sources))},
    'ownership_observation': 'Native detached trees inherit the owner of current->nsproxy->mnt_ns. The tested child user namespace kept the initial mount namespace, so this anonymous tree correctly remained initial-userns-owned.',
    'shared_host_state': ['namespace_sem', 'mount_lock', 'emptied_ns', 'ex_mountpoints', 'unmounted', 'notify_list'],
    'task_nsproxy_installation': False, 'child_mount_syscalls_enabled': False,
    'sandbox_ready': False,
    'physical_device': {'experimental_userns_writes_this_turn': False, 'physical_reboots_requested_this_turn': False},
    'daily_zip': {'modified': False, 'sha256': release_hash},
    'outstanding': ['native fsmount creation and close/dissolve', 'attach/detach ownership transitions',
        'task/nsproxy mount namespace installation', 'anonymous tree owner after CLONE_NEWNS child namespace is integrated',
        'superblock ownership and VFS UID/GID conversions', 'USER_NS tree/IDs and validated setns',
        'other namespace owners and PID/IPC integration', 'keys/sockets/FUSE', 'real Bubblewrap',
        'Anland on current phone'],
}
output = root / 'artifacts/userns-progress-20261201-mntanon.json'
output.write_text(json.dumps(record, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
print(json.dumps({'status': record['status'], 'module_sha256': record['module_sha256'],
                  'cold_boot_runs': runs, 'source_files': len(set(sources))}, indent=2))
