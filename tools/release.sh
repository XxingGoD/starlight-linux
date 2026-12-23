#!/usr/bin/env bash
# Run from the repository root on Linux. Only the build host needs Python.
set -euo pipefail
mkdir -p dist
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
for arch in amd64 arm64; do
    case $arch in
        amd64) target=x86_64-linux-musl ;;
        arm64) target=aarch64-linux-musl ;;
    esac
    mcpp build --release --target "$target" "$@"
    bin=$(python3 tools/artifact.py)
    llvm-strip -o "dist/starlight-linux-$arch" "$bin"
done
case $(uname -m) in
    x86_64) host=amd64 ;;
    aarch64) host=arm64 ;;
    *) echo 'Unsupported release host' >&2; exit 1 ;;
esac
# A portable baseline without optional integrations. The CLI renders them
# against the destination machine when using `download` or `config`.
PATH=/nonexistent "dist/starlight-linux-$host" download -o "$work/starlight-configs"
PATH=/nonexistent "dist/starlight-linux-$host" download --scripts -o "$work/starlight-scripts"
for group in configs scripts; do
    tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner -C "$work" -cf - "starlight-$group" |
        gzip -n >"dist/starlight-$group.tar.gz"
done
(cd dist && sha256sum starlight-linux-{amd64,arm64} starlight-{configs,scripts}.tar.gz | tee SHA256SUMS)
