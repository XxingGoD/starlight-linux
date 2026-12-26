#!/usr/bin/env bash
# Run from the repository root against a locally built release directory.
set -euo pipefail
export PATH=/usr/bin:/bin
umask 022
ulimit -c 0

die() { printf 'regression: %s\n' "$*" >&2; exit 1; }
[[ $# == 1 && -d $1 ]] || die 'usage: bash tools/regression.sh DIR'
case $(uname -sm) in
    'Linux x86_64') arch=amd64 ;;
    'Linux aarch64') arch=arm64 ;;
    *) die 'expected Linux on amd64 or arm64' ;;
esac
repo=$(pwd -P)
dist=$(realpath -- "$1")
sl=$dist/starlight-linux-$arch
archive=$dist/starlight-scripts.tar.gz
[[ -f $sl && -x $sl ]] || die "missing executable: $sl"
[[ -x tests/tasks.py ]] || die 'tests/tasks.py must be executable for its package fixtures'
for file in "$archive" "$dist/install.sh" install.sh tools/release.sh \
            tests/{installer,distro,offline,plugins,indexes,inventory,migration,upgrade,comparison,snapshots,media}.sh \
            tests/{wizard,tasks,manager}.py internal/presets/assets/starship-lite.toml; do
    [[ -f $file && -r $file ]] || die "missing input: $file"
done

work=$(mktemp -d /tmp/sl-regression.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
mkdir "$work/bin" "$work/media-bin"
# Only expose test dependencies, never a host installer, elevation tool or downloader.
# The PTY and task tests create their own isolated command directories.
for cmd in bash python3 shellcheck timeout awk cat chmod cmp cp cut diff env grep head ln mkdir \
           mkfifo mktemp mv readlink realpath rm rmdir sed seq sha256sum sha512sum sleep stat wc \
           bat chafa ffmpeg ffprobe ffmpegthumbnailer file mediainfo pdftoppm pdftotext tar unzip; do
    tool=$cmd
    if [[ $cmd == bat ]] && ! type -P bat >/dev/null; then tool=batcat; fi
    path=$(type -P "$tool") || die "missing command: $tool"
    ln -s "$path" "$work/bin/$cmd"
done

# satty-clipboard checks command availability before checking WAYLAND_DISPLAY.
# Exercise the headless refusal, and fail even if a forbidden invocation is caught.
cat >"$work/deny-gui" <<'SH'
#!/bin/sh
printf 'unexpected GUI command: %s\n' "${0##*/}" >>"$XDG_RUNTIME_DIR/denied"
exit 126
SH
chmod 700 "$work/deny-gui"
for cmd in wl-copy wl-paste satty notify-send; do ln -s ../deny-gui "$work/bin/$cmd"; done

media=(preview lsi media-info compressvideos video2gif satty-clipboard timer)
# Only copy the requested regular files to fixed destinations. Never unpack archive
# paths, links, permissions or unrelated commands into the test environment.
env -i PATH="$work/bin" HOME="$work" python3 -ISB - "$archive" "$work/media-bin" "${media[@]}" <<'PY'
import shutil, sys, tarfile, termios, tomllib
from pathlib import Path

if not hasattr(termios, 'tcsetwinsize'):
    sys.exit('Python 3.11 or newer with Linux PTY support required')
with tarfile.open(sys.argv[1], 'r:gz') as archive:
    for name in sys.argv[3:]:
        member = archive.getmember('starlight-scripts/' + name)
        if not member.isfile() or not member.mode & 0o100:
            sys.exit(f'not an executable regular file: {member.name}')
        target = Path(sys.argv[2]) / name
        with archive.extractfile(member) as src, target.open('xb') as dst:
            shutil.copyfileobj(src, dst)
        target.chmod(0o500)
PY

failed=()
run() {
    local name=$1 dir=$work/$1 status=0
    shift
    printf '\n==> %s\n' "$name"
    mkdir -m 700 "$dir" "$dir/home" "$dir/tmp" "$dir/run"
    (
        cd "$dir" || exit 1
        exec env -i PATH="$work/bin" LANG=C.UTF-8 HOME="$dir/home" TMPDIR="$dir/tmp" \
            XDG_CONFIG_HOME="$dir/config" XDG_CACHE_HOME="$dir/cache" XDG_DATA_HOME="$dir/data" \
            XDG_STATE_HOME="$dir/state" XDG_BIN_HOME="$dir/bin" XDG_RUNTIME_DIR="$dir/run" \
            PYTHONDONTWRITEBYTECODE=1 PYTHONNOUSERSITE=1 timeout -k 5s 90s "$@"
    ) </dev/null || status=$?
    if [[ -e $dir/run/denied ]]; then
        cat "$dir/run/denied" >&2
        status=126
    fi
    if ((status)); then
        printf 'FAIL: %s (exit %s)\n' "$name" "$status" >&2
        failed+=("$name")
    else
        printf 'PASS: %s\n' "$name"
    fi
}

run shellcheck shellcheck --norc -S warning "$repo/install.sh" "$dist/install.sh" "$repo"/tools/*.sh \
    "$repo"/tests/{installer,architectures,distro,rpm-fixture,offline,plugins,indexes,inventory,migration,upgrade,comparison,snapshots,media}.sh \
    "${media[@]/#/$work/media-bin/}"
for name in offline plugins indexes inventory migration comparison snapshots; do
    run "$name" bash "$repo/tests/$name.sh" "$sl"
done
run media bash "$repo/tests/media.sh" "$work/media-bin"
for name in wizard tasks manager; do
    run "$name" python3 "$repo/tests/$name.py" "$sl"
done
if ((${#failed[@]})); then die "failed: ${failed[*]}"; fi
