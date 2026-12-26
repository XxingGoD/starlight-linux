#!/usr/bin/env bash
# Run against a real older build, not a version-printing wrapper. No host installs.
set -euo pipefail
[[ $# == 2 ]] || { echo 'usage: upgrade.sh DIST PREVIOUS_BINARY' >&2; exit 2; }
dist=$(realpath -- "$1")
previous=$(realpath -- "$2")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
export HOME=$root XDG_BIN_HOME=$root/bin XDG_CONFIG_HOME=$root/config XDG_STATE_HOME=$root/state
export XDG_DATA_HOME=$root/data XDG_CACHE_HOME=$root/cache PATH=/usr/bin:/bin STARLIGHT_LANG=zh
cd "$root"
mkdir bin
cli=$XDG_BIN_HOME/starlight
cp -p "$previous" "$cli"
old=$("$cli" --version)
[[ $old == 'starlight 0.'* ]]
# Preserve the user's original file, disabled recipe, and a genuine backup batch.
printf 'personal preferences\n' >.vimrc
chmod 640 .vimrc
"$cli" plugin example >tree.toml
"$cli" plugin add tree.toml
"$cli" plugin disable tree
"$cli" config vim -y
[[ -L .vimrc ]]
batch=$("$cli" backups)
[[ -n $batch ]]
if [[ $old == 'starlight 0.9.'* ]]; then
    "$cli" export-env --configs btop -o old.toml --lock old.toml.lock -y
fi
# A direct install must refuse replacement. Verify the new CLI before switching.
if "$dist/install.sh" --from-dir "$dist"; then exit 1; fi
cmp "$cli" "$previous"
stage=$(mktemp -d "$XDG_BIN_HOME/.starlight-upgrade.XXXXXXXX")
XDG_BIN_HOME=$stage "$dist/install.sh" --from-dir "$dist"
new=$("$stage/starlight" --version)
[[ $new == 'starlight 1.'* ]]
"$stage/starlight" plan git
cp -p "$cli" "$stage/previous"
mv -T "$stage/starlight" "$cli"
"$dist/install.sh" --from-dir "$dist"
[[ $("$cli" backups) == "$batch" ]]
"$cli" plugin doctor
cmp tree.toml "$("$cli" plugin dir)/tree.toml"
if PATH=/nonexistent "$cli" plan tree; then exit 1; fi
"$cli" plugin enable tree
PATH=/nonexistent "$cli" plan tree
if [[ -e old.toml ]]; then
    if "$cli" import-env old.toml --locked -y 2>err; then exit 1; fi
    grep -q config_version err
    [[ ! -e config/btop ]]
    "$cli" import-env old.toml --dry-run
    "$cli" export-env --configs btop -o new.toml --lock new.toml.lock -y
    "$cli" import-env new.toml --locked -y
    "$cli" restore latest -y
    [[ ! -e config/btop ]]
fi
"$cli" restore "$batch" --dry-run
[[ -L .vimrc ]]
"$cli" rollback "$batch" --yes
[[ ! -L .vimrc && $(<.vimrc) == 'personal preferences' && $(stat -c %a .vimrc) == 640 ]]
mv -T "$stage/previous" "$cli"
cmp "$cli" "$previous"
[[ $("$cli" --version) == "$old" ]]
PATH=/nonexistent "$cli" plan tree
echo "PASS: $old -> $new, plugin state, previous backup and executable rollback"
