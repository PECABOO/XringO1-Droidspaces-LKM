#!/usr/bin/env python3
"""Validate saved VM results and record the empty mount-lifetime milestone."""
import datetime
import hashlib
import json
from pathlib import Path
import re

root = Path(__file__).resolve().parent


def sha(path):
    return hashlib.sha256((root / path).read_bytes()).hexdigest()


audit_path = 'artifacts/userns-mntlife-abi-audit.json'
audit = json.loads((root / audit_path).read_text())
assert audit['pass'] and not audit['errors']
assert len(audit['layouts']) == 38 and len(audit['prototypes']) == 65
runs = []
for index in (1, 2):
    name = f'artifacts/userns-mntlife-vm-run{index}.txt'
    text = (root / name).read_text()
    assert 'DS_USERNS_MNTLIFE_FSCONTEXT_STRESS5_HANDLE_STRESS5_VM_RESULT=0' in text
    assert not any(word in text for word in ('BUG:', 'WARNING:', 'Oops', 'Kernel panic', 'observation-overflow='))
    counts = {stage: len(re.findall(r'^' + marker, text, re.M)) for stage, marker in (
        ('fscontext_rounds', 'FSCONTEXT_ROUND_PASS='), ('nsfs_rounds', 'NSFS_ROUND_PASS='),
        ('mntlife_rounds', 'MNTLIFE_ROUND_PASS='))}
    assert all(count == 40 for count in counts.values()), counts
    assert text.count('USERNS_ORDINARY_EXEC_BOUNDARY_PASS') == 48
    assert text.count('USERNS_FSCONTEXT_TEST_PASS') == 5
    assert text.count('USERNS_NSFS_TEST_PASS') == 5
    assert text.count('USERNS_MNTLIFE_TEST_PASS') == 5
    assert 'private=0' in text and 'mount_objects=0' in text
    assert 'userns=0 ready=1 stage=empty-mount-lifetime initial-ref=3 initial-ref-baseline=3' in text
    assert 'reboot: Power down' in text
    waits = [int(value) for value in re.findall(r'waited_ms=(\d+)', text)]
    runs.append({'cold_boot': index, 'result': 'PASS', **counts, 'ordinary_execs': 48,
                 'lazy_mm_cpu_quiescences': text.count('LIFETIME_LAZY_MM_QUIESCE cpus=2'),
                 'max_observed_wait_ms': max(waits), 'guest_powered_off': True,
                 'path': name, 'sha256': sha(name)})

inputs_path = next(path for path in (root / 'vm/inputs/inputs.json', root / 'vm/inputs.json') if path.exists())
inputs = json.loads(inputs_path.read_text())
assert sha('vm/inputs/Image') == inputs['sha256']['Image']
release = next(path for path in root.parent.iterdir() if path.name.endswith('KSU-v1.1.0.zip'))
assert hashlib.sha256(release.read_bytes()).hexdigest() == '7db9eb55f1365c70f9c1d19389cea9d2febc9dd99c91673b176a0f919b32ece6'
sources = ['prepare-userns-mntlife.py', 'record-userns-mntlife.py', 'audit-userns-task.py', 'build-wsl.sh',
           'vm/run-tests.py', 'vm/lifetime-wait.h', 'vm/userns-fscontext-test.c', 'vm/userns-nsfs-test.c',
           'vm/userns-mntlife-test.c', 'vm/mntlife.h', 'vm/mntlife-uapi.h', 'vm/mntlife-fixture.c',
           'vm/mntlife-debug.c', 'vm/mntlife-native-mount.h']
sources += [path.relative_to(root).as_posix() for path in (root / 'userns-mntlife').rglob('*')
            if path.is_file() and (path.suffix in ('.c', '.h', '.S', '.json') or path.name == 'Makefile')]
device_path = 'artifacts/userns-mntlife-device-state-20261201.txt'
device = (root / device_path).read_text(encoding='utf-8')
assert '917448cf-b191-4987-8c16-165b85124962' in device and 'version=v1.1.0' in device
assert 'Enforcing' in device and 'Dozing' in device
record = {
    'recorded_at': datetime.datetime.now().astimezone().isoformat(),
    'target': 'userns-mntlife', 'status': 'PASS_PRIVATE_EMPTY_OBJECT_SCOPE_ONLY',
    'scope': 'VM-only unpublished empty mount namespace allocation/quota/active-passive/RCU lifetime; no real task/topology installation',
    'vm_kernel_release': inputs['release'], 'vm_image_sha256': sha('vm/inputs/Image'),
    'module_sha256': sha('vm/experiments/ds_userns_mntlife_test.ko'),
    'abi_audit': {'pass': True, 'layouts': 38, 'prototypes': 65, 'path': audit_path, 'sha256': sha(audit_path)},
    'cold_boot_runs': runs, 'source_sha256': {name: sha(name) for name in sorted(set(sources))},
    'sandbox_ready': False, 'real_mount_topology_integrated': False,
}
record['lazy_mm_regression'] = {
    'evidence': 'artifacts/userns-mntlife-lazy-mm-failure.txt',
    'observed': 'userns refs=1; mm_users=0 mm_count=1; process exit releases remaining reference',
    'device_config': 'CONFIG_MMU_LAZY_TLB_REFCOUNT=y',
    'fix': 'On a failed zero-object observation, migrate the current VM test process across all allowed CPUs and restore affinity; native scheduler releases lazy mm references. No early put or count rewrite.',
    'retry_budget_ms': 5000, 'zero_object_expectation_preserved': True,
}
proof = ['artifacts/userns-mntlife-first-fscontext-failure.txt',
         'artifacts/userns-mntlife-delayed-cleanup-observation.txt',
         'artifacts/userns-mntlife-lazy-mm-failure.txt',
         'artifacts/userns-mntlife-native-file-table.c',
         'artifacts/userns-mntlife-native-sched-mm.h',
         'artifacts/userns-mntlife-native-sched-core.c']
record['evidence_sha256'] = {name: sha(name) for name in proof}
record['physical_device'] = {
    'boot_id': '917448cf-b191-4987-8c16-165b85124962', 'experimental_userns_writes_this_turn': False,
    'installed_version': 'v1.1.0', 'selinux': 'Enforcing', 'wakefulness': 'Dozing',
    'state_evidence': device_path, 'state_sha256': sha(device_path),
}
record['daily_zip'] = {'modified': False, 'sha256': hashlib.sha256(release.read_bytes()).hexdigest()}
record['outstanding'] = ['real mount namespace copy/install/unmount and all passive cleanup branches',
    'superblock ownership/restrictions', 'VFS UID/GID conversion', 'USER_NS tree/IDs and setns',
    'other namespace owners and PID/IPC integration', 'keys/sockets/FUSE', 'real Bubblewrap', 'Anland on current phone']
output = root / 'artifacts/userns-progress-20261201-mntlife.json'
output.write_text(json.dumps(record, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
print(json.dumps({'status': record['status'], 'module_sha256': record['module_sha256'],
                  'cold_boot_runs': runs, 'source_files': len(set(sources))}, indent=2))
