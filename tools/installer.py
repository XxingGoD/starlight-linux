#!/usr/bin/env python3
"""Generate or verify a standalone installer from a local release directory."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import tempfile
import tomllib

ROOT = Path(__file__).resolve().parents[1]
ASSETS = {
    'amd64_digest': 'starlight-linux-amd64',
    'arm64_digest': 'starlight-linux-arm64',
    'configs_digest': 'starlight-configs.tar.gz',
    'scripts_digest': 'starlight-scripts.tar.gz',
}


def sha256(path: Path) -> str:
    if path.is_symlink() or not path.is_file():
        raise ValueError(f'expected a regular file: {path}')
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def source_digest() -> str:
    # Match build_from_source in install.sh. Never include generated files, the
    # installer itself, release tooling, or presets outside the standard list.
    inputs = [ROOT / name for name in (
        'build.mcpp', 'mcpp.toml', 'mcpp.lock', 'tools/artifact.py', 'tools/embed.py',
        'assets/banner.ansi', 'internal/desktop', 'internal/presets/nvim.zip',
        'internal/presets/yazi.zip', 'internal/presets/standard.list',
    )]
    for pattern in ('src/**/*.cpp', 'src/**/*.cppm', 'src/**/*.h', 'src/**/*.hpp',
                    'internal/packages/*.toml', 'internal/packages/*/*.toml'):
        inputs.extend(ROOT.glob(pattern))
    presets = ROOT / 'internal/presets'
    for name in (presets / 'standard.list').read_text(encoding='utf-8').splitlines():
        if not re.fullmatch(r'[A-Za-z0-9_./-]+', name) or name.startswith('/') or '..' in name:
            raise ValueError(f'invalid standard preset: {name!r}')
        inputs.append(presets / 'assets' / name)

    files = set()
    directories = set()
    while inputs:
        path = inputs.pop()
        name = path.relative_to(ROOT)
        if '__pycache__' in name.parts or name.name.endswith(('.pyc', '.pyo')):
            continue
        if path.is_symlink():
            raise ValueError(f'symlink in source: {path}')
        if path.is_dir():
            inputs.extend(path.iterdir())
        else:
            files.add(name)
            directories.update(name.parents)
    for parent in directories:
        if (ROOT / parent).is_symlink():
            raise ValueError(f'symlink in source: {parent}')

    # LC_ALL=C sort -zu | xargs -0 sha256sum --zero | sha256sum
    digest = hashlib.sha256()
    for name in sorted(files, key=os.fsencode):
        digest.update(sha256(ROOT / name).encode() + b'  ' + os.fsencode(name) + b'\0')
    return digest.hexdigest()


def render(directory: Path) -> bytes:
    version = tomllib.loads((ROOT / 'mcpp.toml').read_text(encoding='utf-8'))['package']['version']
    if not re.fullmatch(r'[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?', version):
        raise ValueError(f'invalid release version: {version!r}')
    hashes = {pin: sha256(directory / name) for pin, name in ASSETS.items()}
    # Derive the expected manifest from the assets, not paths supplied by the manifest.
    manifest = ''.join(f'{hashes[pin]}  {name}\n' for pin, name in ASSETS.items())
    sums = directory / 'SHA256SUMS'
    if sums.is_symlink() or sums.read_bytes() != manifest.encode():
        raise ValueError(f'{sums}: expected the four release assets in order with matching hashes')
    pins = {'version': 'v' + version, **hashes, 'source_digest': source_digest()}
    script = (ROOT / 'install.sh').read_text(encoding='utf-8')
    for name, value in pins.items():
        script, count = re.subn(rf'^{name}=.*$', f'{name}={value}', script, flags=re.MULTILINE)
        if count != 1:
            raise ValueError(f'expected one {name} pin in install.sh')
    return script.encode()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=('generate', 'check'))
    parser.add_argument('directory', type=Path)
    args = parser.parse_args()
    directory = args.directory.resolve()
    output = directory / 'install.sh'
    if directory == ROOT:
        parser.error('the release directory must not be the project root')
    try:
        script = render(directory)
        if args.command == 'check':
            if (output.is_symlink() or not output.is_file() or not os.access(output, os.X_OK)
                    or output.read_bytes() != script):
                raise ValueError(f'{output}: expected an executable installer matching the release and source')
        else:
            with tempfile.TemporaryDirectory(dir=directory) as staging:
                temp = Path(staging) / 'install.sh'
                temp.write_bytes(script)
                temp.chmod(0o755)
                temp.replace(output)
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == '__main__':
    main()
