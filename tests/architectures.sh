#!/usr/bin/env bash
# Both executable payloads have to boot, not just pass file(1). Pack only on request.
set -euo pipefail
export LC_ALL=C
umask 022
[[ $# == 1 || ($# == 2 && $2 == --package) ]] || exit 2
dist=$(realpath -- "$1")
version=$(python3 -c 'import tomllib; print(tomllib.load(open("mcpp.toml", "rb"))["package"]["version"])')
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
for arch in amd64 arm64; do
    bin=$dist/starlight-linux-$arch
    case $arch in
        amd64) machine='Advanced Micro Devices X86-64'; cpu=x86_64 ;;
        arm64) machine=AArch64; cpu=aarch64 ;;
    esac
    header=$(readelf -Whl "$bin")
    grep -Fq "$machine" <<<"$header"
    if grep -Eq '^[[:space:]]+(INTERP|DYNAMIC)[[:space:]]' <<<"$header"; then
        echo "Not a static executable: $bin" >&2; exit 1
    fi
    run=("$bin")
    if [[ $(uname -m) != "$cpu" ]]; then
        emulator=$(type -P "qemu-$cpu" || type -P "qemu-$cpu-static") || { echo "Missing qemu-$cpu" >&2; exit 1; }
        run=("$emulator" "$bin")
    fi
    dir=$work/$arch
    mkdir -p "$dir/home"
    # Independent, empty HOME and no host commands or user configuration in either export.
    cli() { env -i PATH=/nonexistent HOME="$dir/home" LANG=C.UTF-8 "${run[@]}" "$@"; }
    actual=$(cli --version)
    [[ $actual == "starlight $version" ]] || { echo "$arch: unexpected version $actual" >&2; exit 1; }
    echo "$arch: booted $actual"
    # Native runtime identity changes per machine; exported bytes must not carry it.
    cli download yazi -o "$dir/yazi-only"
    grep -Fq '/run/user/*/gvfs/' "$dir/yazi-only/yazi/yazi.toml"
    if grep -Eq '/run/user/[0-9]+/' "$dir/yazi-only/yazi/yazi.toml"; then exit 1; fi
    # A configuration-only lock has no native package or architecture binding.
    if [[ $arch == amd64 ]]; then
        cli export-env --configs vim,btop -o "$work/env" --lock "$work/env.lock" -y
    else
        cli import-env "$work/env" --locked --dry-run
        [[ ! -e $dir/home/.vimrc ]]
        cli import-env "$work/env" --locked -y
        [[ -L $dir/home/.vimrc && -f $dir/home/.config/btop/btop.conf ]]
        cmp "$work/amd64/starlight-configs/.vimrc" "$dir/home/.vimrc"
        cli restore latest -y
        [[ ! -e $dir/home/.vimrc && ! -L $dir/home/.vimrc ]]
        echo 'PASS: AMD64 to ARM64 locked configuration migration and restore'
    fi
    cli download -o "$dir/starlight-configs"
    cli download --scripts -o "$dir/starlight-scripts"
    for kind in configs scripts; do
        tar --sort=name --format=gnu --mtime=@0 --owner=0 --group=0 --numeric-owner -C "$dir" -cf - "starlight-$kind" |
            gzip -n >"$dir/starlight-$kind.tar.gz"
    done
done
for kind in configs scripts; do
    archive=starlight-$kind.tar.gz
    cmp "$work/amd64/$archive" "$work/arm64/$archive"
    if [[ ${2:-} == --package ]]; then
        cp -- "$work/amd64/$archive" "$dist/$archive"
    else
        cmp "$work/amd64/$archive" "$dist/$archive"
    fi
    echo "PASS: identical $kind export (paths, permissions and bytes)"
done
