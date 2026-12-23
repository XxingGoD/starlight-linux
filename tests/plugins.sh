#!/usr/bin/env bash
# Exercise the local overlay without the host's packages, profiles or PATH.
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
export HOME=$root XDG_CONFIG_HOME="$root/user config" XDG_STATE_HOME="$root/state"
export XDG_BIN_HOME="$root/bin" XDG_DATA_HOME="$root/data"
cd "$root"
run() { PATH=/nonexistent "$sl" "$@"; }
reject() {
    if run "$@" >out 2>err; then
        echo "unexpected success: $*" >&2
        exit 1
    fi
    [[ -s err ]]
}
run search --category base git >baseline
index=$(run plugin dir)
[[ $index == "$XDG_CONFIG_HOME/starlight/packages.d" ]]
run plugin example >tree.toml
run plugin check tree.toml
reject search '以树形结构展示目录和文件'
[[ ! -e $XDG_CONFIG_HOME && ! -e $XDG_STATE_HOME ]]

mkdir incoming
cp tree.toml incoming/z-tree.toml
cat >incoming/a-viewer.toml <<'EOF'
spec = 1
id = "disk-view"
name = "ncdu"
category = "tui"
description = "交互式查看磁盘使用情况"
homepage = "https://dev.yorhel.nl/ncdu"
package = "ncdu"
binary = "ncdu"
deps = ["tree", "git"]
EOF
run plugin check incoming
run plugin add incoming
run plugin add tree.toml
cmp tree.toml "$index/tree.toml"
run plugin list >out
[[ $(cut -f1 out) == $'disk-view\ntree' ]]
run search --category tui 交互式查看磁盘 >out
[[ $(cut -f2,4 out) == $'disk-view\thttps://dev.yorhel.nl/ncdu' ]]
run search 本地插件 >out
[[ $(cut -f2 out) == $'disk-view\ntree' ]]
run plan disk-view git tree >steps.txt
[[ $(awk '$1=="+"{print $2}' steps.txt) == $'tree\ngit\ndisk-view' ]]
grep -Eq '^  \+ disk-view  (apt|pacman|dnf) ncdu · 本地插件$' steps.txt
run install disk-view --dry-run >install-plan
printf 'packages = ["disk-view"]\n' >profile.toml
run apply profile.toml --dry-run >apply-plan
cmp install-plan apply-plan
reject plugin remove tree
grep -Fq disk-view err
reject plugin remove git
reject plugin remove ../tree
[[ -f tree.toml && -f $index/tree.toml ]]

# Even an invalid override for a different distro must be rejected before registration.
for bad in 'ubuntu = "--option"' 'arm64_arch = "bad/name"' 'package = "remove-"' \
           'install = "run"' 'binary = "../ncdu"' 'deps = ["not-present"]' \
           'homepage = "file:///tmp/other"' 'homepage = "https://?bad"' 'name = "test\u001b[0m"' 'id = "git"' \
           'category = "security"' 'spec = 2'; do
    key=${bad%% *}
    sed -e "/^$key =/d" -e 's/^id = "tree"/id = "other"/' tree.toml >bad.toml
    printf '%s\n' "$bad" >>bad.toml
    reject plugin check bad.toml
done
sed 's/^name = .*/name = "Another"/' tree.toml >conflict.toml
reject plugin add conflict.toml
cmp tree.toml "$index/tree.toml"
mkdir batch
sed 's/^id = "tree"/id = "third"/' tree.toml >batch/third.toml
sed 's/^id = "tree"/id = "git"/' tree.toml >batch/git.toml
reject plugin add batch
[[ ! -e $index/third.toml && ! -e $index/git.toml ]]
run search --category base git >after
cmp baseline after

# Loading user-managed files must isolate errors from unrelated tools.
for pair in 'first second' 'second first'; do
    read -r a b <<<"$pair"
    sed -e "s/^id = .*/id = \"$a\"/" -e "s/^deps = .*/deps = [\"$b\"]/" tree.toml >"$index/$a.toml"
done
printf 'not toml\n' >"$index/broken.toml"
ln -s "$root/tree.toml" "$index/link.toml"
reject plugin check
grep -Fq '依赖成环' err
grep -Fq 'broken.toml' err
grep -Fq 'link.toml' err
run search --category base git >after 2>err
cmp baseline after
run search 本地插件 >out 2>err
[[ $(cut -f2 out) == $'disk-view\ntree' ]]
reject plan first
run plugin remove disk-view 2>err
run plugin remove tree 2>err
[[ -f tree.toml && -f incoming/a-viewer.toml && -L $index/link.toml && ! -e $index/tree.toml ]]
reject plan disk-view
echo 'PASS: offline plugin registry, search, dependencies, manifests, isolation and removal'
