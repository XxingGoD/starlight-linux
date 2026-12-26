#!/usr/bin/env bash
# Offline end-to-end tests. Optional second argument: a v0.4.0 binary.
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
legacy=${2:+$(realpath "$2")}
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
export HOME=$root XDG_CONFIG_HOME=$root/.config XDG_BIN_HOME=$root/bin
export XDG_STATE_HOME=$root/state XDG_DATA_HOME=$root/data
cd "$root"
run() { PATH=/nonexistent "$sl" "$@"; }
reject() { if run "$@"; then echo "unexpected success: $*" >&2; exit 1; fi; }
all=(fish starship kitty tmux yazi neovim)
# A parent includes its children once; a child filter never matches its siblings.
run search --category security --categories 本地调试 GdB >groups
[[ $(<groups) == $'security\t网络安全\t1\nsecurity/debug\t本地调试\t1' ]]
run list --category security/debug '  源码   GDB  ' >matches
[[ $(cut -f2 matches) == gdb ]]
run search 网安 隐私 gPg >matches
[[ $(cut -f2 matches) == gnupg ]]
run search --category security/monitor --categories 日志 lnav >groups
[[ $(<groups) == $'security/monitor\t日志监控\t1' ]]
reject search --category security/debug lnav
reject search --category security/deb
reject search --category security/privacy gpg 不存在的词
run plan --category security/protection >group-plan
[[ $(grep -c '^  + clamav ' group-plan) == 1 ]]
[[ $(grep -c '^  + gdb ' group-plan) == 0 ]]
run config --list --category shell fish >matches
grep -Fq $'shell\tfish\t' matches
run scripts --list --category multimedia gif >matches
grep -Fq $'multimedia\tvideo2gif\t' matches
# Project pages are the last field, independent of the installed binary or download variant.
run search --category cpp mcpp >matches
[[ $(awk -F '\t' '$2 == "mcpp" {print $4}' matches) == https://github.com/mcpp-community/mcpp ]]
run search --category cpp 'g++' >matches
[[ $(awk -F '\t' '$2 == "g++" {print $4}' matches) == https://gcc.gnu.org/ ]]
run config --list fish-functions >matches
[[ $(cut -f4 matches) == https://fishshell.com/ ]]
run scripts --list video2gif >matches
[[ $(cut -f4 matches) == https://github.com/XxingGoD/starlight-linux ]]
run --one-click --dry-run
run plan npm nodejs >deps.txt
[[ $(grep -Ec '^  \+ nodejs ' deps.txt) == 1 ]]
[[ $(grep -E '^  \+ (nodejs|npm) ' deps.txt | awk '{print $2}') == $'nodejs\nnpm' ]]
reject install nonexistent --dry-run
reject config fish --profile personal --dry-run
reject --one-click config fish --dry-run
reject download fish fish -o duplicate
run download -o export/ --dry-run
[[ ! -e export && ! -e .config && ! -e data && ! -e state ]]
run download "${all[@]}" -o export/
reject download -o export
run download neovim yazi -o selected
[[ ! -e selected/starship.toml && -x selected/nvim/scripts/install.sh ]]
grep -Fq '/run/user/*/gvfs/' export/yazi/yazi.toml
if grep -Eq '/run/user/[0-9]+/' export/yazi/yazi.toml; then exit 1; fi
diff -r selected/yazi export/yazi
python3 - <<'PY'
import pathlib, tomllib
for path in [pathlib.Path('export/starship.toml'), *pathlib.Path('export/yazi').glob('*.toml')]:
    tomllib.loads(path.read_text())
PY
mkdir .config
ln -s missing .config/starship.toml
for mode in link copy; do
    run config "${all[@]}" --mode "$mode" -y
    run config "${all[@]}" --mode "$mode" -y
    [[ $(run backups | wc -l) == 1 ]]
    diff -r export .config
    if [[ $mode == link ]]; then [[ -L .config/nvim ]]; else [[ ! -L .config/nvim ]]; fi
    run restore latest -y
    [[ $(readlink .config/starship.toml) == missing && ! -e .config/nvim && ! -L .config/yazi ]]
done
if [[ -n $legacy ]]; then
    PATH=/nonexistent "$legacy" config "${all[@]}" -y
    # Fish and Kitty preferences differ; both versions must restore the original links.
    diff -r export/nvim .config/nvim
    diff -r export/yazi .config/yazi
    cmp export/tmux/tmux.conf .config/tmux/tmux.conf
    cmp export/starship.toml .config/starship.toml
    [[ -s .config/kitty/kitty.conf && -s .config/fish/config.fish ]]
    run restore latest -y
    run config "${all[@]}" -y
    PATH=/nonexistent "$legacy" restore latest -y
    [[ $(readlink .config/starship.toml) == missing ]]
fi
mkdir checkout
rmdir .config/tmux 2>/dev/null || :
ln -s "$root/checkout" .config/tmux
run config tmux -y
[[ -f .tmux.conf && ! -e checkout/tmux.conf ]]
run restore -y
printf 'home={{.Home}}' > prefs
manifest() { printf '[[dotfiles]]\nsource="prefs"\ntemplate=true\ntarget="%s"\n' "$1"; }
manifest ../escaped > config.toml
reject apply config.toml -y
manifest tmux/prefs > config.toml
reject apply config.toml -y
manifest example/prefs > config.toml
run apply config.toml --dry-run
[[ ! -e .config/example ]]
run apply config.toml -y
[[ $(<.config/example/prefs) == "home=$root" ]]
run restore -y
echo before > .config/first
mkfifo .config/fifo
{ manifest first; manifest fifo; } > config.toml
reject apply config.toml -y
[[ $(<.config/first) == before && -p .config/fifo ]]
echo 'PASS: offline CLI, export, templates, deployment and recovery'
