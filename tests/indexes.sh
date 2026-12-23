#!/usr/bin/env bash
# Exercise index transactions without a network, native tools or the user's state.
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
export HOME=$root XDG_CONFIG_HOME="$root/user config" XDG_STATE_HOME="$root/state"
export XDG_BIN_HOME="$root/bin" XDG_DATA_HOME="$root/data" TMPDIR="$root/temp"
cd "$root"
config=$XDG_CONFIG_HOME/starlight/indexes.toml
mkdir -p "${config%/*}" "$TMPDIR" tools
ln -s "$(command -v sha256sum)" tools/sha256sum
run() { PATH="$root/tools" "$sl" "$@"; }
reject() {
    if run "$@" >out 2>err; then
        echo "unexpected success: $*" >&2
        exit 1
    fi
    [[ -s err ]]
}
local_config() {
    cat >"$config" <<EOF
spec = 1
[[source]]
name = "books"
priority = 20
path = "$root/books.toml"
EOF
}
local_config
cat >books.toml <<'EOF'
spec = 1
source = "books"
version = 1
[[item]]
spec = 1
id = "sl-shelf"
category = "sl-books"
category_name = "个人书架"
name = "书目管理器"
description = "索引旧版条目"
homepage = "https://example.org/books"
package = "tree"
EOF
cp books.toml initial
run plugin sources >out
grep -Fq $'books\t优先级 20' out
run plugin update --dry-run >out
grep -Fq '+ sl-shelf' out
run plugin update </dev/null >out
grep -Fq '仅预览' out
reject search '索引旧版条目'
[[ ! -e $XDG_STATE_HOME ]]
run plugin update --yes
old_available() {
    run search --category sl-books 索引旧版条目 >out
    [[ $(cut -f2 out) == sl-shelf ]]
    run plugin info sl-shelf >out
    grep -Fq '索引:books' out
}
old_available
run install sl-shelf --dry-run >out
grep -Eq 'sl-shelf  (pacman|apt|dnf) tree · 索引:books' out
run plugin update --yes >out
grep -Fq '已是最新' out
reject plugin remove sl-shelf
run plugin disable sl-shelf
reject plan sl-shelf
run plugin enable sl-shelf

# Never read a changing source as the live catalog. Even a syntactically valid
# file is rejected on identity, version, dependency, or namespace mismatch.
rm books.toml
reject plugin update --yes
old_available
printf 'not a table\n' >books.toml
reject plugin update --yes
old_available
for bad in 's/source = "books"/source = "another"/' 's/索引旧版条目/同版本修改/' \
           's/spec = 1/spec = 2/' 's/sl-shelf/git/' 's/name = "书目管理器"/name = "Git"/'; do
    sed "$bad" initial >books.toml
    reject plugin update -y
done
cp initial books.toml
printf 'deps = ["missing-id"]\n' >>books.toml
reject plugin update -y
grep -Fq 'missing-id' err
old_available

# Force SIGXFSZ while writing a new, oversized snapshot. Neither a partial
# staging file nor an abandoned temporary directory may affect readers.
sed -e 's/version = 1/version = 2/' -e 's/索引旧版条目/索引第二版/' initial >books.toml
printf '# %04096d\n' 0 >>books.toml
run plugin update --dry-run >out
grep -Fq '~ sl-shelf' out
grep -Fq '版本 1 → 2' out
ulimit -c 0
if (ulimit -f 1; PATH="$root/tools" exec "$sl" plugin update -y) >/dev/null 2>err; then
    echo 'update unexpectedly survived file-size limit' >&2
    exit 1
fi
old_available
run plugin update -y
run search 索引第二版 >out
[[ $(cut -f2 out) == sl-shelf ]]
cp books.toml second
cp initial books.toml
reject plugin update -y
grep -Fq '版本回退' err
cp second books.toml

# Deterministic HTTPS transport fixture: verify the selected endpoint, pin,
# priority and all-or-nothing update across both sources. No real curl on PATH.
cat >tools/curl <<'EOF'
#!/bin/sh
for arg do last=$arg; done
[ "$last" = https://packages.example.org/index.toml ] || exit 2
[ -f "$HOME/remote.toml" ] || exit 7
exec /bin/cat "$HOME/remote.toml"
EOF
chmod +x tools/curl
sed -e 's/source = "books"/source = "remote"/' -e 's/索引旧版条目/远程优先条目/' initial >remote.toml
remote_config() {
    local_config
    cat >>"$config" <<EOF
[[source]]
name = "remote"
priority = $1
url = "https://packages.example.org/index.toml"
sha256 = "$(sha256sum remote.toml | cut -d' ' -f1)"
EOF
}
remote_config 20
reject plugin update -y
grep -Fq 'ID 冲突' err
remote_config 30
sed -i '/sha256/d' "$config"
reject plugin update -y
grep -Fq sha256 err
remote_config 30
sed -i 's|https://|http://|' "$config"
reject plugin update -y
grep -Fq HTTPS err
remote_config 30
printf '# changed\n' >>remote.toml
reject plugin update --yes
grep -Fq SHA256 err
run search 索引第二版 >out
remote_config 30
run plugin update -y >out
grep -Fq '同名 ID sl-shelf' out
grep -Fq '采用 索引:remote' out
run plugin info sl-shelf >out
grep -Fq '索引:remote' out
mv remote.toml offline
sed -i 's/version = 2/version = 3/' books.toml
reject plugin update -y
grep -Fq 下载失败 err
run search 远程优先条目 >out
[[ $(cut -f2 out) == sl-shelf ]]
run plugin sources >out
grep -Fq $'已启用\tbooks\t优先级 20\t版本 2' out

# A valid new snapshot cannot orphan an installed local definition.
run plugin new sl-reader
sed -i 's/deps = \[\]/deps = ["sl-shelf"]/' sl-reader.toml
run plugin add sl-reader.toml
printf 'spec = 1\nsource = []\n' >"$config"
reject plugin update -y
grep -Fq sl-reader err
run plan sl-reader >out
[[ $(awk '$1=="+"{print $2}' out) == $'sl-shelf\nsl-reader' ]]
run plugin remove sl-reader
run plugin update -y >out
grep -Fq -- '- sl-shelf' out
reject plan sl-shelf
run search --category base git >out
echo 'PASS: index preview, atomic switch, priority, integrity, offline and interrupted rollback'
