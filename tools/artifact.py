#!/usr/bin/env python3
"""Resolve the last mcpp build without guessing its configuration hash."""
import json
from pathlib import Path

last = json.loads(Path('target/.last-result.json').read_text())['data']
if last['status'] != 'ok':
    raise SystemExit('mcpp build failed')
artifacts = json.loads(Path(last['result']).read_text())['data']['artifacts']
(binary,) = (a['path'] for a in artifacts if a['kind'] == 'bin' and a['name'] == 'starlight')
print(binary)
