#!/usr/bin/env python3
"""Fail closed when a different SDK pair is selected."""
import json
import hashlib
import os
from pathlib import Path
import subprocess
lock = json.loads((Path(__file__).resolve().parents[1] / 'sdk-versions.json').read_text())
paths = {'esp_idf': Path(os.environ['IDF_PATH']), 'esp_matter': Path(os.environ['ESP_MATTER_PATH'])}
paths['connectedhomeip'] = paths['esp_matter'] / 'connectedhomeip/connectedhomeip'
for name, path in paths.items():
    sha = subprocess.check_output(['git', '-C', str(path), 'rev-parse', 'HEAD'], text=True).strip()
    if sha != lock[name]['commit']:
        raise SystemExit(f'{name}: expected {lock[name]["commit"]}, found {sha}')
    if ' ' in str(path):
        raise SystemExit(f'{name}: SDK path must not contain spaces (upstream GN/IDF limitation)')
patches = json.loads((Path(__file__).resolve().parents[1] / 'sdk-patches.json').read_text())
for name, entries in patches.items():
    for entry in entries:
        path = paths[name] / entry['path']
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != entry['after_sha256']:
            raise SystemExit('SDK patch content mismatch: ' + entry['path'])
print('Pinned ESP-IDF, ESP-Matter, connectedhomeip and SDK patch contents verified')
