#!/usr/bin/env bash
# Exercise comparisons and the real backup transaction in an isolated home.
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export HOME=$root XDG_CONFIG_HOME=$root/cfg XDG_DATA_HOME=$root/data XDG_STATE_HOME=$root/state
export XDG_BIN_HOME=$root/bin XDG_CACHE_HOME=$root/cache TMPDIR=$root/tmp PATH=/usr/bin:/bin NO_COLOR=1
mkdir tmp
reject() { if "$sl" config "$@" </dev/null >out 2>&1; then echo "unexpected success: $*" >&2; exit 1; fi; }

"$sl" config status >out
grep -Fq '[kitty] 新增' out
grep -Fq '[satty] 新增' out
"$sl" config diff satty >out
grep -Fq '+[general]' out
[[ ! -e cfg && ! -e data && ! -e state && ! -e bin ]]
mkdir -p cfg/satty cfg/kitty
printf 'mine = true\n# local comment\n' >cfg/satty/config.toml
chmod 640 cfg/satty/config.toml
printf 'font_size 11\n' >cfg/kitty/kitty.conf
printf 'outside-marker\n' >outside
ln -s outside .vimrc
ln -s dangling .zshrc
"$sl" config diff satty vim zsh >out
grep -Fq -- '-mine = true' out
grep -Fq '权限 640 → 600' out
grep -Fq '软链接 → outside' out
grep -Fq '软链接 → dangling' out
grep -Fq '目标冲突' out
if grep -Fq 'outside-marker' out; then exit 1; fi
reject reconcile --choose vim=merge -y
reject reconcile --choose kitty=merge,satty=overwrite -y
grep -Fq '合并冲突' out
reject reconcile -y
reject reconcile kitty -y
reject reconcile --choose kitty=overwrite,kitty=skip -y
reject reconcile kitty --choose satty=overwrite -y
reject reconcile --choose kitty=replace -y
reject reconcile --choose nonexistent=keep -y
reject status kitty --choose kitty=overwrite -y
"$sl" config reconcile --choose satty=merge,kitty=keep --choose vim=overwrite --dry-run -y
"$sl" config reconcile --choose satty=skip,kitty=keep -y

# Cancel both during per-item selection and at the final confirmation. A real
# terminal is required: piping an answer only exercises the noninteractive guard.
python3 - "$sl" <<'PY'
import errno, os, pty, signal, sys
signal.alarm(6)
for answers in (b'overwrite\nq\n', b'overwrite\nmerge\nn\n'):
    pid, tty = pty.fork()
    if pid == 0:
        os.execl(sys.argv[1], sys.argv[1], 'config', 'reconcile', 'kitty', 'satty')
    os.write(tty, answers)
    output = bytearray()
    try:
        while data := os.read(tty, 4096):
            output.extend(data)
    except OSError as e:
        if e.errno != errno.EIO:
            raise
    os.close(tty)
    assert os.waitpid(pid, 0)[1] == 0 and '已取消' in output.decode(), output
PY
[[ ! -e data && ! -e state && $(readlink .vimrc) == outside && $(readlink .zshrc) == dangling ]]
[[ $(stat -c %a cfg/satty/config.toml) == 640 && $(<cfg/satty/config.toml) == $'mine = true\n# local comment' ]]
[[ $(<cfg/kitty/kitty.conf) == 'font_size 11' && $(<outside) == 'outside-marker' ]]

# A linked parent or nested link must not become a path to read or write.
mkdir foreign cfg/btop
printf 'do-not-read\n' >foreign/config
ln -s ../foreign cfg/git
ln -s ../../outside cfg/btop/btop.conf
"$sl" config diff git btop >out
grep -Fq '目标冲突' out
if grep -Eq 'do-not-read|outside-marker' out; then exit 1; fi
reject reconcile --choose git=overwrite -y
reject reconcile --choose btop=merge -y
[[ $(readlink cfg/git) == ../foreign && $(<foreign/config) == 'do-not-read' ]]
rm cfg/git cfg/btop/btop.conf
printf 'local only\n' >cfg/btop/extra
chmod 640 cfg/btop/extra
"$sl" config reconcile --choose btop=merge,satty=merge --mode copy -y
[[ -f cfg/btop/btop.conf && $(<cfg/btop/extra) == 'local only' && $(stat -c %a cfg/btop/extra) == 640 ]]
[[ ! -L cfg/satty/config.toml && $(stat -c %a cfg/satty/config.toml) == 640 ]]
grep -Fxq '# local comment' cfg/satty/config.toml
python3 - <<'PY'
import tomllib
with open('cfg/satty/config.toml', 'rb') as f:
    data = tomllib.load(f)
assert data['mine'] and data['general']['initial-tool'] == 'brush'
PY
"$sl" config reconcile --choose satty=merge --mode copy -y >out
grep -Fq '无变化' out
"$sl" restore latest -y
[[ ! -e cfg/btop/btop.conf && -f cfg/btop/extra ]]
[[ $(<cfg/satty/config.toml) == $'mine = true\n# local comment' ]]

printf '[general]\ninitial-tool = "arrow"\n' >cfg/satty/config.toml
reject reconcile --choose vim=overwrite,satty=merge -y
grep -Fq '合并冲突' out
[[ $(readlink .vimrc) == outside && $(<cfg/satty/config.toml) == $'[general]\ninitial-tool = "arrow"' ]]
"$sl" config reconcile vim satty --choose vim=overwrite --choose satty=overwrite --mode link -y
[[ -L .vimrc && -f .vimrc && -L cfg/satty/config.toml && $(<outside) == 'outside-marker' ]]
"$sl" config status vim satty >out
[[ $(grep -c '软链接.*一致' out) == 2 ]]
printf '# edited\n' >>cfg/satty/config.toml
"$sl" config diff satty >out
grep -Fq -- '-# edited' out
"$sl" restore latest -y
[[ $(readlink .vimrc) == outside && ! -L cfg/satty/config.toml && $(stat -c %a cfg/satty/config.toml) == 640 ]]

# Force a late transaction failure: each preset fits, but the manifest with
# long absolute paths exceeds RLIMIT_FSIZE *after* both originals were moved.
long=$(printf '%0200d' 0)
export XDG_CONFIG_HOME=$root/$long/$long/$long
mkdir -p "$XDG_CONFIG_HOME"/{satty,git}
printf 'old data\n' >"$XDG_CONFIG_HOME/satty/config.toml"
chmod 640 "$XDG_CONFIG_HOME/satty/config.toml"
ln -s ../missing "$XDG_CONFIG_HOME/git/config"
(
    trap '' XFSZ
    ulimit -f 1
    if "$sl" config reconcile satty git --choose satty=overwrite,git=overwrite --mode copy -y >/dev/null 2>out; then
        exit 1
    fi
)
grep -Fq 'pending.json' out
[[ $(<"$XDG_CONFIG_HOME/satty/config.toml") == 'old data' ]]
[[ $(stat -c %a "$XDG_CONFIG_HOME/satty/config.toml") == 640 ]]
[[ $(readlink "$XDG_CONFIG_HOME/git/config") == ../missing ]]
echo 'PASS: read-only config review, conservative merges, cancellation, rollback and restore'
