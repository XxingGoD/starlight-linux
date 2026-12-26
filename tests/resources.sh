#!/usr/bin/env bash
# Isolated tests for packaged resources, shortcuts and search-path edge cases.
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
ida_script=$(realpath "$(dirname "$0")/../internal/presets/assets/bin/ida-install")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export HOME=$root XDG_CONFIG_HOME=$root/cfg XDG_DATA_HOME=$root/data XDG_STATE_HOME=$root/state XDG_BIN_HOME=$root/bin XDG_CACHE_HOME=$root/cache
export PATH=/usr/bin:/bin
reject() { if "$sl" "$@" >out 2>&1; then echo "unexpected success: $*" >&2; exit 1; fi; }
reject config --list --category shell kitty
reject scripts --list --category files timer
reject download --scripts ../timer
reject download --scripts bash
reject config timer --dry-run
reject scripts timer timer --dry-run
reject plan --one-click --scripts timer
reject path --shell nonexistent
"$sl" config --list --category monitor fastfetch | grep -F fastfetch
"$sl" scripts --list --category multimedia gif | grep -F ffmpeg
"$sl" plan --configs fish-functions,fonts --scripts timer,video2gif --with-deps >out
grep -F fonts-noto-cjk out
grep -F "$root/bin/video2gif" out
grep -F "$root/cfg/fish/conf.d/starlight.fish" out
[[ ! -e cfg && ! -e state && ! -e data && ! -e bin ]]
# Security resources are first-class selections and must be present in exports.
"$sl" plan --profile pwn --dry-run >out
grep -Fq 'pwndbg' out
grep -Fq 'pwncli' out
grep -Fq "$root/.pwncli.conf" out
grep -Fq "$root/bin/pwn-exp" out
 "$sl" plan --profile security --dry-run >out
 grep -Fq 'joern' out
 grep -Fq 'ifda' out
 grep -Fq 'hexrays.su (Torrent)' out
grep -Fq "$root/.idapro/plugins" out
if grep -Fq 'ida-install' out; then
    echo 'IDA must be selected from the software catalog, not scripts' >&2
    exit 1
fi
"$sl" plan ida --dry-run >out
grep -Fq 'hexrays.su (Torrent)' out
"$sl" plan --configs pwn,ida --scripts pwn-exp --dry-run >out
grep -Fq "$root/cfg/pwn" out
grep -Fq "$root/.idapro/plugins" out
grep -Fq "$root/bin/pwn-exp" out
[[ ! -e cfg && ! -e state && ! -e data && ! -e bin && ! -e .idapro ]]
reject scripts --list ida-install
"$sl" search --category security/reverse ida | grep -F $'\tida\t'
"$sl" search --category security/files srk-toolbox | grep -F $'\tsrk-toolbox\t'
"$sl" search --category security/network antsword | grep -F $'\tantsword\t'
"$sl" search --category security/network burpsuite | grep -F $'\tburpsuite\t'
"$sl" search --category security/exploit libc-tool | grep -F $'\tlibc-tool\t'
 "$sl" search --category security/exploit pwncli | grep -F $'\tpwncli\t'
 "$sl" search --category security/reverse ifda | grep -F $'\tifda\t'
 "$sl" search --category security/reverse ifda >ifda-search
 grep -Fq moria ifda-search
 "$sl" plan ifda --dry-run >out
 grep -Fq 'ifda' out
 grep -Fq 'GitHub' out
 grep -Fq '源码构建' out
 "$sl" plan pwncli --dry-run >out
grep -Fq 'PyPI (SHA256)' out
 "$sl" config --list pwncli | grep -F pwncli
 "$sl" config --view pwncli >out
 grep -Fq '个人配置：pwncli 配置 [pwncli]' out
 grep -Fq "$root/.pwncli.conf" out
 grep -Fq 'libs_dir=~/CtfTools/glibc-all-in-one/libs' out
 "$sl" config --view ida >out
 grep -Fq '文件 (27)：' out
 grep -Fq 'pwn_helper.so' out
 grep -Fq '二进制文件' out
 [[ ! -e .pwncli.conf && ! -e .idapro ]]
 reject config --view --list fish
 reject config --view
 "$sl" plan srk-toolbox --dry-run >out
grep -Fq 'GitHub' out
"$sl" plan antsword --dry-run >out
grep -Fq 'antsword' out
"$sl" plan libc-tool --dry-run >out
grep -Fq 'libc-tool' out
"$sl" plan burpsuite --dry-run >out
grep -Fq '本地 CtfTools/BurpSuitePro' out
"$sl" download -o config-pack
grep -Fq '/run/user/*/gvfs/' config-pack/yazi/yazi.toml
"$sl" download --scripts -o script-pack
[[ -f config-pack/pwn/exp.py && -f config-pack/.idapro/plugins/locate_danger.py ]]
[[ -f config-pack/.pwncli.conf ]]
grep -Fq 'libs_dir=~/CtfTools/glibc-all-in-one/libs' config-pack/.pwncli.conf
[[ -f config-pack/.idapro/plugins/pwn_helper.so ]]
[[ -x script-pack/pwn-exp ]]
[[ ! -e script-pack/ida-install ]]
grep -Fq 'pwn/env.sh' config-pack/.bashrc
grep -Fq 'pwn/env.sh' config-pack/.zshrc
grep -Fq 'pwn/env.fish' config-pack/fish/config.fish
grep -Fq 'Pwndbg' config-pack/.gdbinit
if grep -Fq 'local-only:' config-pack/{.bashrc,.zshrc,.gdbinit,fish/config.fish}; then
    echo 'local-only markers leaked into the portable export' >&2
    exit 1
fi
grep -Fq 'define switch-mode' config-pack/.gdbinit
"$sl" search --category security >out
if grep -Fq $' security\t' out; then
    echo 'unclassified packages in the standard security catalog' >&2
    exit 1
fi
# A pre-existing XDG init takes precedence. Neither deployment may write through
# the original dotfiles link or leave a second, shadowed startup file.
mkdir -p cfg/gdb
printf 'set pagination on\n' >original.gdb
ln -s original.gdb .gdbinit
"$sl" config gdb -y
cmp .gdbinit config-pack/.gdbinit
[[ ! -e cfg/gdb/gdbinit && $(<original.gdb) == 'set pagination on' ]]
"$sl" restore latest -y
[[ $(readlink .gdbinit) == original.gdb ]]
printf 'set print pretty off\n' >cfg/gdb/gdbinit
"$sl" config gdb --mode copy -y
cmp cfg/gdb/gdbinit config-pack/.gdbinit
[[ $(readlink .gdbinit) == original.gdb ]]
"$sl" restore latest -y
[[ $(<cfg/gdb/gdbinit) == 'set print pretty off' ]]
for cmd in script-pack/*; do [[ -x $cmd ]]; "$cmd" --help >/dev/null; done
for mode in copy link; do
    mkdir -p bin
    echo original > .bashrc
    echo old >bin/timer
    cat >plan.toml <<EOF
configs=["bash","zsh","vim","git","starship-lite","fish-functions","fastfetch","btop","cava","fonts","satty","kitty-theme"]
scripts=["timer"]
mode="$mode"
EOF
    "$sl" apply plan.toml -y
    "$sl" apply plan.toml -y
    [[ $("$sl" backups | wc -l) == 1 ]]
    if [[ $mode == link ]]; then [[ -L bin/timer ]]; else [[ ! -L bin/timer ]]; fi
    [[ $(bin/timer 0.001s 'done') == 'done' ]]
    for f in .bashrc .zshrc .vimrc; do cmp "$f" "config-pack/$f"; done
    for f in git/config starship-lite.toml fish/conf.d/starlight.fish fastfetch/config.jsonc btop/btop.conf btop/themes/starlight.theme cava/config fontconfig/conf.d/99-starlight.conf satty/config.toml kitty/starlight.conf; do
        cmp "cfg/$f" "config-pack/$f"
    done
    "$sl" restore latest -y
    [[ $(<.bashrc) == original && $(<bin/timer) == old && ! -e .vimrc && ! -L .zshrc ]]
done
mkdir first second
ln -s /usr/bin/bash first/testcmd
ln -s /usr/bin/true second/testcmd
ln -s missing first/broken
ln -s /usr/bin/true first/same
ln -s /usr/bin/true second/same
bad="$root/with space'\$(touch injected)\\tail"
path="$root/first:$root/second:$root/first/::.:$bad"
PATH=$path "$sl" doctor testcmd same broken >out
grep -F "冲突 testcmd → $root/first/testcmd" out
grep -F "被遮蔽：$root/second/testcmd" out
grep -F '命令冲突 1 · 无法解析链接 1' out
[[ -L first/broken ]]
expected="$root/bin:$root/first:$root/second:$bad"
[[ $(PATH=$path "$sl" path) == "$expected" ]]
[[ $(PATH=$expected "$sl" path) == "$expected" ]]
 for shell in bash zsh fish; do
     init=$(PATH=$path "$sl" path --shell "$shell")
     if [[ $shell == fish ]]; then
         actual=$(fish --no-config -c "$init; string join : \$PATH")
     else
         actual=$("$shell" -c "$init; printf '%s' \"\$PATH\"")
     fi
     [[ $actual == "$expected" && ! -e injected ]]
 done
# Existing pwncli installations are reused and repaired without downloading another venv.
pkg="$root/reuse"
mkdir -p "$pkg/bin" "$pkg/CtfTools/.venv/bin"
for name in python3 patchelf; do
    printf '#!/bin/sh\nexit 0\n' >"$pkg/bin/$name"
    chmod +x "$pkg/bin/$name"
done
printf '#!/bin/sh\nexit 0\n' >"$pkg/CtfTools/.venv/bin/pwncli"
chmod +x "$pkg/CtfTools/.venv/bin/pwncli"
ln -s "$pkg/CtfTools/PwnVenv/bin/pwncli" "$pkg/bin/pwncli"
env -i HOME="$pkg" XDG_CONFIG_HOME="$pkg/cfg" XDG_DATA_HOME="$pkg/data" XDG_STATE_HOME="$pkg/state" \
    XDG_BIN_HOME="$pkg/bin" PATH=/nonexistent NO_COLOR=1 "$sl" plan pwncli --dry-run >pwnplan
grep -Fq '复用已有 pwncli' pwnplan
env -i HOME="$pkg" XDG_CONFIG_HOME="$pkg/cfg" XDG_DATA_HOME="$pkg/data" XDG_STATE_HOME="$pkg/state" \
    XDG_BIN_HOME="$pkg/bin" PATH=/nonexistent NO_COLOR=1 "$sl" install pwncli -y >pwnout
grep -Fq '移除失效链接' pwnout
grep -Fq "复用已有 pwncli：$pkg/CtfTools/.venv/bin/pwncli" pwnout
[[ $(readlink "$pkg/bin/pwncli") == "$pkg/CtfTools/.venv/bin/pwncli" && ! -e "$pkg/data" ]]
env -i HOME="$pkg" XDG_CONFIG_HOME="$pkg/cfg" XDG_DATA_HOME="$pkg/data" XDG_STATE_HOME="$pkg/state" \
    XDG_BIN_HOME="$pkg/bin" PATH=/nonexistent NO_COLOR=1 "$sl" install pwncli -y >pwnagain
grep -Fq '已满足软件要求' pwnagain
# IDA installed outside PATH or config is detected; dependencies are not reinstalled.
mkdir -p "$pkg/CtfTools/IDA9.5"
printf '#!/bin/sh\nexit 0\n' >"$pkg/CtfTools/IDA9.5/ida"
chmod +x "$pkg/CtfTools/IDA9.5/ida"
env -i HOME="$pkg" XDG_CONFIG_HOME="$pkg/cfg" XDG_DATA_HOME="$pkg/data" XDG_STATE_HOME="$pkg/state" \
    XDG_BIN_HOME="$pkg/bin" PATH=/nonexistent NO_COLOR=1 "$sl" plan ida --dry-run >idaplan
grep -Fq '✓ ida' idaplan
if grep -Fq aria2 idaplan; then
    echo 'installed IDA must not schedule its dependencies' >&2
    exit 1
fi
env -i HOME="$pkg" XDG_CONFIG_HOME="$pkg/cfg" XDG_DATA_HOME="$pkg/data" XDG_STATE_HOME="$pkg/state" \
    XDG_BIN_HOME="$pkg/bin" PATH=/nonexistent NO_COLOR=1 "$sl" install ida -y >idaout
grep -Fq '已满足软件要求' idaout
# The standalone installer registers an existing prefix and skips downloading.
env -i HOME="$pkg" PATH=/usr/bin:/bin python3 "$ida_script" --version 9.5 >ida-script
grep -Fq '跳过重复安装' ida-script
grep -Fq "$pkg/CtfTools/IDA9.5" "$pkg/.idapro/ida-config.json"
echo 'PASS: portable resources, script transactions and PATH handling'
