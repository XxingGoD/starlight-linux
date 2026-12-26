#!/usr/bin/env bash
# Local Git only. Keep the source, deployment, backups and Git configuration separate.
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
export HOME="$root/home" XDG_CONFIG_HOME="$root/user config" XDG_STATE_HOME="$root/state"
export XDG_BIN_HOME="$root/bin" XDG_DATA_HOME="$root/data" TMPDIR="$root/temp"
mkdir -p "$HOME" "$TMPDIR"
cd "$root"
repo="$root/source repo"
cache=$XDG_DATA_HOME/starlight/dotfiles
prefs=$XDG_CONFIG_HOME/editor/prefs
src="$repo/machines/desk"
fixture() {
    env -i PATH=/usr/bin:/bin HOME="$HOME" GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1 \
        git -c user.name=Fixture -c user.email=fixture@example.invalid -c core.fsmonitor=false \
        -c core.hooksPath=/dev/null "$@"
}
g() { fixture -C "$repo" "$@"; }
sync_files() { "$sl" dotfiles sync "$@"; }
reject() {
    if sync_files "$@" >out 2>err; then
        echo "unexpected success: $*" >&2
        exit 1
    fi
    [[ -s err ]]
}
fixture init -q --template= -b main "$repo"
mkdir -p "$src/.config/editor" "$src/.tools"
printf 'first\n' >"$src/.config/editor/prefs"
printf 'shell\n' >"$src/.profile"
printf 'line\0two\n' >"$src/.tools/raw"
chmod 755 "$src/.tools/raw"
printf 'not a dotfile\n' >"$repo/README"
g add .
g commit -qm initial
g switch -qc laptop
printf 'portable\n' >"$src/.config/editor/prefs"
g commit -qam laptop
g switch -q main
select_repo=(--repo 'source repo' --branch laptop --subdir machines/desk)
reject --offline -y
reject --repo https://example.invalid/project --offline -y
for invalid in 'http://example.invalid/project' 'file:///tmp/example' 'git@example.invalid:repo' \
               'https://user:secret@example.invalid/repo' 'ext::bad' '--help'; do
    reject --repo="$invalid" --dry-run
done
reject --repo "$repo" --branch=--help -y
reject --repo "$repo" --branch missing -y
reject --repo "$repo" --subdir ../escaped -y
reject --repo "$repo" --subdir /absolute -y
reject --repo "$repo" --subdir missing -y

# User and repository config, including Git's external file monitor, must not run.
printf '#!/bin/sh\ntouch "%s"\n' "$root/hook-ran" >monitor
chmod +x monitor
g config core.fsmonitor "$root/monitor"
printf '[core]\n\tfsmonitor = %s\n' "$root/monitor" >"$HOME/.gitconfig"
export GIT_DIR="$root/unrelated" GIT_WORK_TREE="$root/unrelated" GIT_CONFIG_COUNT=1
export GIT_CONFIG_KEY_0=core.fsmonitor GIT_CONFIG_VALUE_0="$root/monitor"
sync_files "${select_repo[@]}" --dry-run >out
grep -Fq '首次导入' out
grep -Fq 'laptop' out
grep -Fq "$prefs" out
! grep -Fq README out
sync_files "${select_repo[@]}" </dev/null >out
grep -Fq 仅预览 out
[[ ! -e $XDG_STATE_HOME && ! -e $XDG_DATA_HOME && ! -e $XDG_CONFIG_HOME && ! -e $HOME/.profile ]]
[[ ! -e hook-ran && ! -e unrelated ]]

# A non-checked-out branch is imported without switching or mutating the source.
sync_files "${select_repo[@]}" -y
[[ $(<"$prefs") == portable && $(<"$HOME/.profile") == shell && -x $HOME/.tools/raw ]]
cmp "$src/.tools/raw" "$HOME/.tools/raw"
[[ $(g branch --show-current) == main && $(<"$src/.config/editor/prefs") == first ]]
[[ ! -e $HOME/README && ! -e hook-ran ]]
first=$("$sl" backups)
sync_files -y >out
grep -Fq 已是最新 out
[[ $("$sl" backups) == "$first" ]]

# Failed updates must leave both the active files and the last approved cache usable.
mv "$repo" away
reject -y
[[ $(<"$prefs") == portable ]]
rm "$prefs"
sync_files --offline -y >out
grep -Fq 离线快照 out
[[ $(<"$prefs") == portable ]]
reject --offline --branch main -y
mv away "$repo"
printf 'untracked\n' >"$repo/untracked"
reject -y
grep -Fq 未提交 err
rm "$repo/untracked"
printf 'edited\n' >"$src/.profile"
reject -y
g add machines/desk/.profile
reject -y
printf 'main edition\n' >"$src/.config/editor/prefs"
g add machines/desk/.config/editor/prefs
g commit -qm changed
g switch -q laptop
printf 'second\n' >"$src/.config/editor/prefs"
g rm -q machines/desk/.tools/raw
g commit -qam second
printf 'local edit\n' >"$prefs"
reject -y
grep -Fq 冲突 err
[[ $(<"$prefs") == 'local edit' && $(<"$cache/files/.config/editor/prefs") == portable ]]
printf 'portable\n' >"$prefs"
sync_files --dry-run >out
grep -Fq 远端修改 out
grep -Fq 保留本地 out
[[ $(<"$prefs") == portable ]]
# Block creation of transaction backups and try again after repairing the state directory.
mv "$XDG_STATE_HOME/starlight/backups" saved
: >"$XDG_STATE_HOME/starlight/backups"
reject -y
[[ $(<"$prefs") == portable && $(<"$cache/files/.config/editor/prefs") == portable ]]
rm "$XDG_STATE_HOME/starlight/backups"
mv saved "$XDG_STATE_HOME/starlight/backups"
sync_files -y
[[ $(<"$prefs") == second && -x $HOME/.tools/raw ]]
"$sl" restore latest -y
[[ $(<"$prefs") == portable && $(<"$cache/files/.config/editor/prefs") == portable ]]
sync_files --offline -y >out
grep -Fq 已是最新 out

# A real unmerged index, changed cache and tracked source links are never overwritten.
if g merge --no-edit main >merge-log 2>&1; then exit 1; fi
reject -y
grep -Fq 冲突 err
[[ -n $(g ls-files -u) && $(<"$prefs") == portable ]]
g merge --abort
printf 'mine\n' >"$cache/files/.profile"
reject -y
reject --offline -y
[[ $(<"$cache/files/.profile") == mine ]]
printf 'shell\n' >"$cache/files/.profile"
ln -s /nonexistent "$src/.link"
g add machines/desk/.link
g commit -qm link
reject -y
grep -Fq 软链接 err
g rm -q machines/desk/.link
printf '[core]\n' >"$src/.gitconfig"
g add machines/desk/.gitconfig
g commit -qm config
reject -y
grep -Fq 'Git 配置' err
[[ ! -e hook-ran ]]

# A new machine can use a local bare repository without a network. Back up the
# exact existing file and dangling link rather than replacing their parents.
fixture clone --quiet --bare --no-hardlinks --template= "$repo" bare.git
export HOME="$root/second" XDG_CONFIG_HOME="$root/second/config" XDG_STATE_HOME="$root/state2" XDG_DATA_HOME="$root/data2"
mkdir -p "$XDG_CONFIG_HOME/editor"
prefs=$XDG_CONFIG_HOME/editor/prefs
printf 'my original\n' >"$prefs"
printf 'keep\n' >"$XDG_CONFIG_HOME/editor/other"
ln -s missing "$HOME/.profile"
bare=(--offline --repo "$root/bare.git" --branch main --subdir machines/desk)
sync_files "${bare[@]}" --dry-run >out
grep -Fq 备份后替换 out
[[ $(<"$prefs") == 'my original' && -L $HOME/.profile ]]
sync_files "${bare[@]}" -y
[[ $(<"$prefs") == 'main edition' && $(<"$HOME/.profile") == edited && $(<"$XDG_CONFIG_HOME/editor/other") == keep ]]
"$sl" restore latest -y
[[ $(<"$prefs") == 'my original' && $(readlink "$HOME/.profile") == missing && ! -e $HOME/.tools/raw ]]
fixture init -q --template= -b work "$XDG_CONFIG_HOME/editor"
reject "${bare[@]}" -y
grep -Fq 'Git 工作区' err
[[ $(<"$prefs") == 'my original' ]]
mv "$XDG_CONFIG_HOME/editor" elsewhere
ln -s "$root/elsewhere" "$XDG_CONFIG_HOME/editor"
reject "${bare[@]}" -y
[[ $(<elsewhere/prefs) == 'my original' && ! -e hook-ran ]]
# Without selection options, use the current commit and the repository root.
fixture init -q --template= -b work defaults
printf 'unselected\n' >defaults/.defaults
fixture -C defaults add .
fixture -C defaults commit -qm default
sync_files --repo defaults -y
[[ $(<"$HOME/.defaults") == unselected ]]
sync_files --offline --dry-run >out
grep -Fq 已是最新 out
echo 'PASS: dotfiles preview, first import, conflicts, offline cache, rollback and Git isolation'
