#!/usr/bin/env bash
# Build a candidate only. No tag, upload, installation or change to the root installer.
set -euo pipefail
umask 022
mkdir -p dist
stage=$(mktemp -d dist/.candidate.XXXXXXXX)
trap 'rm -rf -- "$stage"' EXIT
for arch in amd64 arm64; do
    case $arch in
        amd64) target=x86_64-linux-musl ;;
        arm64) target=aarch64-linux-musl ;;
    esac
    mcpp build --locked --release --target "$target" "$@"
    bin=$(python3 tools/artifact.py)
    llvm-strip -o "$stage/starlight-linux-$arch" "$bin"
done
# Do not replace a usable distribution if either architecture or export fails.
bash tests/architectures.sh "$stage" --package
assets=(starlight-linux-{amd64,arm64} starlight-{configs,scripts}.tar.gz)
(cd "$stage" && sha256sum "${assets[@]}" >SHA256SUMS)
python3 tools/installer.py generate "$stage"
python3 tools/installer.py check "$stage"
for name in "${assets[@]}" install.sh SHA256SUMS; do
    mv -fT -- "$stage/$name" "dist/$name"
done
printf 'Candidate only: dist/ (not published)\n'
