#!/usr/bin/env python3
"""Compile only tracked runtime inputs, never the user's active configuration."""
from pathlib import Path, PurePosixPath
import json
import os
import re
import tomllib
import zipfile

root = Path('internal/presets')
assets = {}

def add(name, data):
    path = PurePosixPath(name)
    if path.is_absolute() or '..' in path.parts or name in assets:
        raise ValueError(name)
    assets[name] = data

def tables(name):
    # Both metadata files use independent top-level tables. Preserve their TOML
    # spelling instead of re-serializing package names, platform overrides and pins.
    for block in re.split(r'(?m)(?=^\[)', Path(name).read_text(encoding='utf-8')):
        table = tomllib.loads(block)
        if table:
            yield table, block


def standard_catalog():
    groups = {
        'base', 'terminal', 'development', 'editors', 'office', 'multimedia', 'cli',
        'tui', 'cpp', 'ai', 'containers', 'virtualization', 'security/debug',
        'security/files', 'security/forensics', 'security/monitor', 'security/privacy',
        'security/protection', 'security/traffic', 'security/exploit', 'security/network',
        'security/reverse', 'security/crypto',
    }
    catalog = 'internal/packages/catalog.toml'
    releases = 'internal/packages/releases.toml'
    selected = {}
    dependencies = set()
    for table, block in tables(catalog):
        item, = table['item']
        if item['category'] not in groups:
            continue
        name = item['id']
        if name in selected:
            raise ValueError(f'Duplicate package: {name}')
        selected[name] = block
        dependencies.update(item.get('deps', []))
    missing = dependencies.difference(selected)
    if missing:
        raise ValueError(f'Unresolved standard dependencies: {sorted(missing)}')
    add(catalog, ''.join(selected.values()).encode())
    homepages = 'internal/packages/homepages.toml'
    pages = tomllib.loads(Path(homepages).read_text(encoding='utf-8'))
    pins = []
    for table, block in tables(releases):
        name, = table
        if name not in selected:
            continue
        pins.append(block)
        repo, release, _ = table[name].get('path', '').partition('/releases/download/')
        if release:
            pages.setdefault(name, 'https://github.com/' + repo)
    add(releases, ''.join(pins).encode())

    # Only embed display URLs, never the templated download URL or terminal controls.
    links = []
    for name in [*selected, 'starlight']:
        url = pages.get(name, '')
        if not re.fullmatch(r'https://[a-z0-9.-]+/[A-Za-z0-9._~+/-]*', url):
            raise ValueError(f'Missing or invalid project homepage: {name}')
        links.append(f'{json.dumps(name)} = {json.dumps(url)}\n')
    add(homepages, ''.join(links).encode())


def portable_data(path):
    return path.read_bytes()


add('assets/banner.ansi', Path('assets/banner.ansi').read_bytes())
standard_catalog()
for name in ['nvim', 'yazi']:
    with zipfile.ZipFile(root / (name + '.zip')) as archive:
        for member in archive.infolist():
            if not member.is_dir():
                add(name + '/' + member.filename, archive.read(member))
for name in (root / 'standard.list').read_text(encoding='utf-8').splitlines():
    path = root / 'assets' / name
    if path.is_symlink():
        raise ValueError(path)
    if path.is_dir():
        for file in sorted(path.rglob('*')):
            if file.is_dir():
                continue
            if '__pycache__' in file.parts or file.suffix == '.pyc':
                continue
            rel = PurePosixPath(file.relative_to(root / 'assets')).as_posix()
            add(rel, portable_data(file))
        continue
    if not path.is_file():
        raise ValueError(path)
    add(name, portable_data(path))

out = Path('generated/assets.cpp')
out.parent.mkdir(exist_ok=True)
tmp = out.with_suffix(f'.{os.getpid()}.tmp')
with tmp.open('w') as f:
    f.write('#include <string_view>\n#include <utility>\n#include <span>\n#include "../src/assets.hpp"\n')
    f.write('std::span<const Asset> resources(){static constexpr Asset files[]={\n')
    for name, data in sorted(assets.items()):
        # Escape non-ASCII bytes so cross-compilers need no Unicode conversion.
        encoded = ''.join(chr(b) if 32 <= b < 127 and b not in (34,92) else f'\\{b:03o}' for b in data)
        f.write('{'+json.dumps(name)+',std::string_view{"'+encoded+'",'+str(len(data))+'}},\n')
    f.write('};return files;}\n')
if out.exists() and out.read_bytes() == tmp.read_bytes():
    tmp.unlink()
else:
    tmp.replace(out)
