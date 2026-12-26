#!/usr/bin/env bash
# No host command probing or session access. All inputs and repairs live under root.
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
tests=$(realpath "$(dirname "$0")")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export HOME=$root/home XDG_CONFIG_HOME=$root/home/cfg XDG_BIN_HOME=$root/home/.local/bin
export XDG_DATA_HOME=$root/data XDG_STATE_HOME=$root/state XDG_CACHE_HOME=$root/cache XDG_RUNTIME_DIR=$root/run
export PATH=/usr/bin:/bin NO_COLOR=1 TERM=dumb
unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY XDG_SESSION_TYPE XDG_CURRENT_DESKTOP GTK_IM_MODULE QT_IM_MODULE XMODIFIERS
mkdir home first second
printf 'personal\n' >home/.bashrc
ln -s absent home/.zshrc
ln -s missing first/broken
printf '#!/bin/sh\n: >"$HOME/executed"\n' >first/tool
chmod +x first/tool
cp first/tool second/tool
for tool in dpkg-query pacman rpm apt-cache dnf niri fc-list fcitx5-remote; do ln -s tool "first/$tool"; done
search=$root/first:$root/second:$root/first/::.
doctor() { PATH=$search "$sl" doctor "$@"; }
reject() { if doctor "$@" </dev/null >out 2>&1; then echo "unexpected success: $*" >&2; exit 1; fi; }
unchanged() {
    [[ ! -e state && ! -e data && ! -e cache && ! -e home/executed ]]
    [[ $(<home/.bashrc) == personal && $(readlink home/.zshrc) == absent && $(readlink first/broken) == missing ]]
}

XDG_SESSION_TYPE=wayland WAYLAND_DISPLAY=missing QT_IM_MODULE=fcitx doctor tool absent broken >out
for group in PATH 软件 插件 配置 桌面 输入法; do grep -Fq "【$group】" out; done
grep -Fq "冲突 tool → $root/first/tool" out
grep -Fq "被遮蔽：$root/second/tool" out
grep -Fq '命令冲突 1 · 无法解析链接 1' out
grep -Fq '[阻塞错误] 证据：未找到：absent' out
grep -Fq "配置不可读或链接失效：$HOME/.zshrc" out
grep -Fq "Wayland 套接字不可用：$root/run/missing" out
grep -Fq '[警告] 证据：QT_IM_MODULE=fcitx' out
awk '/证据：/ { issues++ } /影响：/ { impacts++ } /建议：/ { advice++ }
     END { exit !(issues && issues == impacts && issues == advice) }' out
[[ ! -e home/.local && ! -e home/cfg ]]
unchanged

doctor --fix --only config-dir --dry-run >out
grep -Fq "[config-dir] 创建目录：$XDG_CONFIG_HOME" out
if grep -Eq '\[user-bin\]|Wayland 套接字不可用|未找到对应的 Fcitx 命令|未找到 ibus-daemon' out; then exit 1; fi
reject --fix --only user-bin,unknown --dry-run
reject --only user-bin
reject --fix -y
reject --fix --only user-bin
reject ../tool
[[ ! -e home/.local && ! -e home/cfg ]]
unchanged

# A linked ancestor must never turn a planned mkdir into a write elsewhere.
mkdir other
ln -s "$root/other" home/.local
reject --fix --only user-bin --dry-run
[[ -L home/.local && ! -e other/bin ]]
unlink home/.local

# Exercise the actual TTY gate, decline every item, select one, then accept only
# the second item in an unfiltered run. Reuse the wizard's bounded PTY read.
python3 -B - "$sl" "$tests" "$search" <<'PY'
import os
from pathlib import Path
import pty
import subprocess
import sys

sys.path.insert(0, sys.argv[2])
from wizard import read_output


def repair(selection, replies):
    master, slave = pty.openpty()
    proc = subprocess.Popen([sys.argv[1], 'doctor', '--fix', *selection], stdin=slave,
                            stdout=slave, stderr=slave, env=dict(os.environ, PATH=sys.argv[3]))
    os.close(slave)
    try:
        text = read_output(master, replies, plan=True)
        assert proc.wait(timeout=3) == 0, text
        assert text.count('[y/N]') == replies.count(b'\n'), text
        return text
    finally:
        os.close(master)
        if proc.poll() is None:
            proc.kill()
            proc.wait()


bin_dir = Path(os.environ['XDG_BIN_HOME'])
config = Path(os.environ['XDG_CONFIG_HOME'])
repair(['--only', 'user-bin,config-dir'], b'n\nn\n')
assert not bin_dir.parent.exists() and not config.exists()
text = repair(['--only', 'user-bin'], b'n\n')
assert '[config-dir]' not in text and not bin_dir.parent.exists() and not config.exists(), text
repair([], b'n\ny\n')
assert not bin_dir.parent.exists() and config.is_dir()
repair(['--only', 'user-bin'], b'y\n')
assert bin_dir.is_dir() and config.is_dir()
PY
unchanged

# A bad local description must not abort the remaining categories. An available
# but uninstalled optional package is not itself a fault.
mkdir -p home/cfg/starlight/packages.d
printf 'spec = 99\n' >home/cfg/starlight/packages.d/bad.toml
cat >home/cfg/starlight/packages.d/optional-tool.toml <<'TOML'
spec = 1
id = "optional-tool"
name = "Optional tool"
description = "Unused tool"
homepage = "https://example.org/tool"
TOML
doctor --dry-run >out
grep -Fq 'bad.toml' out
grep -Fq '【输入法】' out
if grep -Eq 'optional-tool|创建目录：' out; then exit 1; fi
unchanged
echo 'PASS: read-only grouped diagnostics, repair preview, PTY selection and per-item consent'
