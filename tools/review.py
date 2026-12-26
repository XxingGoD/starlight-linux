#!/usr/bin/env python3
"""Validate a reviewed candidate without credentials, repository writes or release API calls."""
import argparse
import os
from pathlib import Path
import re
import sys
import tomllib

from .installer import ASSETS, ROOT, render


def field(name: str) -> str:
    value = os.environ.get(name, '').strip()
    if not value or any(ord(c) < 32 and c not in '\n\t' for c in value):
        raise ValueError(f'{name}: explicit confirmation required')
    return value


def review(directory: Path, publish: bool) -> str:
    version = tomllib.loads((ROOT / 'mcpp.toml').read_text())['package']['version']
    tag = field('RELEASE_TAG')
    if tag != 'v' + version or (publish and not re.fullmatch(r'v[0-9]+\.[0-9]+\.[0-9]+', tag)):
        raise ValueError('tag must match the package; development builds cannot be published')
    files = [*ASSETS.values(), 'install.sh', 'SHA256SUMS']
    if field('ASSET_SCOPE').split() != files or sorted(p.name for p in directory.iterdir()) != sorted(files):
        raise ValueError('approve exactly: ' + ' '.join(files))
    installer = directory / 'install.sh'
    if installer.is_symlink() or not installer.is_file() or installer.read_bytes() != render(directory):
        raise ValueError('candidate installer differs from the verified bundle')
    if publish and installer.read_bytes() != (ROOT / 'install.sh').read_bytes():
        raise ValueError('the tagged bootstrap installer does not match this candidate')
    changes = field('CHANGE_NOTES')
    rollback = field('ROLLBACK_PLAN')
    vm = field('GRAPHICAL_VM')
    if not re.fullmatch(r'(passed|failed|not-run):\s*\S.+', vm, re.DOTALL):
        raise ValueError('graphical VM: give passed, failed or not-run, followed by a colon and evidence or reason')
    if publish and not vm.startswith('passed:'):
        raise ValueError('formal release requires separate graphical VM acceptance')
    return (f'## {tag}\n\n{changes}\n\n## 发行文件\n\n' + ''.join(f'- `{p}`\n' for p in files)
            + f'\n## 图形虚拟机验收\n\n{vm}\n\n## 回退方案\n\n{rollback}\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path)
    parser.add_argument('--publish', action='store_true', help='enforce formal release gates; still read-only')
    args = parser.parse_args()
    try:
        print(review(args.directory, args.publish))
    except (ValueError, OSError) as error:
        sys.exit(f'release review: {error}')
