#!/usr/bin/env python3
"""Compile only tracked runtime inputs, never the user's active configuration."""
from pathlib import Path, PurePosixPath
import json
import os
import re
import tomllib
import zipfile

root = Path('internal/presets')
packages = Path('internal/packages')
assets = {}

def add(name, data):
    path = PurePosixPath(name)
    if path.is_absolute() or '..' in path.parts or name in assets:
        raise ValueError(name)
    assets[name] = data


def metadata(path):
    try:
        return tomllib.loads(path.read_text(encoding='utf-8'))
    except tomllib.TOMLDecodeError as error:
        raise ValueError(f'{path}: {error}') from error


def descriptor(path):
    if path.is_symlink() or path.parent.is_symlink():
        raise ValueError(path)
    item = metadata(path)
    if item.get('id') != path.stem:
        raise ValueError(f'{path}: expected id {path.stem}')
    for key in ('name', 'category', 'description'):
        if not isinstance(item.get(key), str) or not item[key].strip():
            raise ValueError(f'{path}: missing {key}')
    order = item.pop('order', 0)
    if type(order) is not int:
        raise ValueError(f'{path}: expected integer order')
    return order, item


def fields(table):
    # Built-in records use only simple keys, strings, booleans and string arrays.
    lines = []
    for key, value in table.items():
        if not re.fullmatch(r'[a-z0-9_]+', key) or not (
            isinstance(value, (str, bool)) or
            isinstance(value, list) and all(isinstance(v, str) for v in value)
        ):
            raise ValueError(f'Invalid package field: {key}')
        lines.append(f'{key} = {json.dumps(value, ensure_ascii=False)}\n')
    return ''.join(lines) + '\n'


def standard_catalog():
    catalog = packages / 'catalog.toml'
    releases = packages / 'releases.toml'
    homepages = packages / 'homepages.toml'
    # Preserve the fixed records as a block at order 0. Negative and positive
    # orders place individual descriptors before and after it, respectively.
    ordered = [(0, item) for item in metadata(catalog)['item']]
    pins = metadata(releases)
    pages = metadata(homepages)
    for path in sorted(packages.glob('*/*.toml')):
        if path.parent.name == 'scripts':
            continue
        order, item = descriptor(path)
        name = path.stem
        if item['category'] != path.parent.name:
            raise ValueError(f'{path}: expected category/id.toml')
        if 'homepage' in item:
            if name in pages:
                raise ValueError(f'{path}: duplicate homepage')
            pages[name] = item.pop('homepage')
        if 'release' in item:
            if name in pins:
                raise ValueError(f'{path}: duplicate release')
            pins[name] = item.pop('release')
        ordered.append((order, item))

    selected = {}
    dependencies = set()
    ordered.sort(key=lambda pair: pair[0])
    for _, item in ordered:
        name = item['id']
        if name in selected or name == 'starlight':
            raise ValueError(f'Duplicate package: {name}')
        selected[name] = '[[item]]\n' + fields(item)
        dependencies.update(item.get('deps', []))
    missing = dependencies.difference(selected)
    if missing:
        raise ValueError(f'Unresolved standard dependencies: {sorted(missing)}')
    add(str(catalog), ''.join(selected.values()).encode())
    blocks = []
    for name, pin in pins.items():
        if name not in selected:
            raise ValueError(f'Unknown release: {name}')
        blocks.append(f'[{json.dumps(name)}]\n' + fields(pin))
        repo, release, _ = pin.get('path', '').partition('/releases/download/')
        if release:
            pages.setdefault(name, 'https://github.com/' + repo)
    add(str(releases), ''.join(blocks).encode())

    # Only embed display URLs, never the templated download URL or terminal controls.
    links = []
    for name in [*selected, 'starlight']:
        url = pages.get(name, '')
        if not re.fullmatch(r'https://[a-z0-9.-]+/[A-Za-z0-9._~+/-]*', url):
            raise ValueError(f'Missing or invalid project homepage: {name}')
        links.append(f'{json.dumps(name)} = {json.dumps(url)}\n')
    add(str(homepages), ''.join(links).encode())
    return selected.keys()


def standard_scripts(package_ids):
    scripts = []
    for path in sorted((packages / 'scripts').glob('*.toml')):
        order, script = descriptor(path)
        if 'bin/' + path.stem not in assets:
            raise ValueError(f'{path}: expected matching bin/{path.stem} asset')
        deps = script.get('deps')
        if not isinstance(deps, list) or not all(isinstance(dep, str) and dep in package_ids for dep in deps):
            raise ValueError(f'{path}: invalid script dependencies: {deps}')
        scripts.append((order, f'[[script]]\norder = {order}\n' + fields(script)))
    if not scripts:
        raise ValueError('Missing built-in script descriptors')
    scripts.sort(key=lambda pair: pair[0])
    add(str(packages / 'scripts.toml'), ''.join(block for _, block in scripts).encode())


def portable_data(path):
    return path.read_bytes()


add('assets/banner.ansi', Path('assets/banner.ansi').read_bytes())
for path in sorted(Path('internal/desktop').glob('*')):
    if path.is_symlink() or not path.is_file():
        raise ValueError(path)
    add('desktop/' + path.name, path.read_bytes())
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
standard_scripts(standard_catalog())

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
