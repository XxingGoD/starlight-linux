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

run plugin spec >spec.txt
run --lang en plugin spec >spec-en.txt
for file in spec.txt spec-en.txt; do
    grep -Fq '1.x' "$file"
    grep -Fq 'spec = 1' "$file"
done
for key in 'spec = 1' display_name category_name version author license status indexes.toml sha256; do
    grep -Fq "$key" spec.txt
done
run plugin new sl-note
run plugin doctor sl-note.toml
cp sl-note.toml original
reject plugin new sl-note
cmp original sl-note.toml
reject plugin new ../bad
reject plugin new git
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

# The description remains intact when disabled. A consumer must be disabled first.
reject plugin disable tree
grep -Fq disk-view err
run plugin disable disk-view
reject plan disk-view
run plugin disable tree
cmp tree.toml "$index/tree.toml"
reject search '以树形结构展示目录和文件'
run plugin info tree >out
grep -Fq '已停用' out
reject plugin enable disk-view
grep -Fq tree err
run plugin enable tree
run plugin enable disk-view
run plan disk-view >out
[[ $(awk '$1=="+"{print $2}' out) == $'tree\ngit\ndisk-view' ]]

sed 's/^category = .*/category = "sl-notes"/' original >sl-note.toml
cat >>sl-note.toml <<'EOF'
display_name = "随手记"
category_name = "个人笔记"
version = "2.1.3"
author = "测试作者"
license = "MIT"
status = "维护中"
EOF
run plugin add sl-note.toml
run plugin info sl-note >out
for value in 随手记 个人笔记 2.1.3 测试作者 MIT 维护中 https://example.org/sl-note 本地插件 依赖; do
    grep -Fq "$value" out
done
run search --categories 随手记 >out
grep -Fxq $'sl-notes\t个人笔记\t1' out
run search --category sl-notes 个人笔记 >out
[[ $(cut -f2 out) == sl-note ]]
for change in 'display_name = "tReE"' 'category_name = "其他笔记"' 'category = "cli"' 'category = "another"'; do
    key=${change%% *}
    sed -e "/^$key =/d" -e 's/^id = .*/id = "sl-other"/' -e 's/^display_name = .*/display_name = "不重名"/' \
        sl-note.toml >collision.toml
    printf '%s\n' "$change" >>collision.toml
    reject plugin add collision.toml
    grep -Fq '冲突' err
done
run plugin remove sl-note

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
sed 's/^spec = .*/spec = 23/' original >"$index/future.toml"
sed 's/^deps = .*/deps = ["sl-unavailable"]/' original >"$index/sl-note.toml"
reject plugin doctor
for value in '依赖成环' 'broken.toml' 'sl-unavailable' 'future.toml' '不兼容'; do
    grep -Fq "$value" err
done
# Unrelated failures must not prevent registration of a healthy recipe.
run plugin new sl-independent 2>err
run plugin add sl-independent.toml 2>err
run plugin info sl-independent >out 2>err
grep -Fq sl-independent out
run plugin remove sl-independent 2>err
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
