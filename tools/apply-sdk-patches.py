#!/usr/bin/env python3
"""Apply the reviewed SDK patches only to exact pinned SDK contents.

sdk-patches.json names, for each patched SDK checkout, every file its patches touch with the
SHA-256 of the pinned file and of the patched one. A checkout whose files are all in the patched
state is left alone, one whose files are all in the pinned state is patched, and anything else is
refused before any checkout is changed.
"""
import hashlib
import json
import os
from pathlib import Path
import subprocess

# The patches of each SDK checkout, in tools/sdk-patches/, applied in this order. No two patches
# of a checkout touch the same file.
PATCHES = {'connectedhomeip': ['wifi-broker.patch'],
           'esp_matter': ['unused-clusters.patch', 'start-result.patch']}

repo = Path(__file__).resolve().parents[1]
matter = Path(os.environ['ESP_MATTER_PATH'])
roots = {'esp_matter': matter, 'connectedhomeip': matter / 'connectedhomeip/connectedhomeip'}
lock = json.loads((repo / 'sdk-versions.json').read_text())
pending = []
for name, entries in json.loads((repo / 'sdk-patches.json').read_text()).items():
    if name not in PATCHES:
        raise SystemExit('No patch is defined for SDK checkout: ' + name)
    root = roots[name]
    head = subprocess.check_output(['git', '-C', str(root), 'rev-parse', 'HEAD'], text=True).strip()
    if head != lock[name]['commit']:
        raise SystemExit(f'Refusing to patch a different {name} commit')
    states = set()
    for entry in entries:
        path = root / entry['path']
        digest = hashlib.sha256(path.read_bytes()).hexdigest() if path.exists() else None
        if digest == entry['after_sha256']:
            states.add('after')
        elif digest == entry['before_sha256']:
            states.add('before')
        else:
            raise SystemExit('Refusing unknown SDK source edits: ' + entry['path'])
    names = ', '.join(PATCHES[name])
    if states == {'after'}:
        print(f'Pinned {name} patches {names} already verified')
    elif states == {'before'}:
        pending.append((name, root, entries, [str(repo / 'tools/sdk-patches' / p) for p in PATCHES[name]]))
    else:
        raise SystemExit(f'Partial {name} patch detected; preserve files and resolve before building')
for name, root, entries, patches in pending:
    for patch in patches:
        subprocess.run(['git', '-C', str(root), 'apply', '--check', patch], check=True)
for name, root, entries, patches in pending:
    for patch in patches:
        subprocess.run(['git', '-C', str(root), 'apply', patch], check=True)
    for entry in entries:
        assert hashlib.sha256((root / entry['path']).read_bytes()).hexdigest() == entry['after_sha256']
    print(f'Pinned {name} patches {", ".join(PATCHES[name])} applied and verified')
