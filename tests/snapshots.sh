#!/usr/bin/env bash
# 快照仅使用临时 HOME 中真实部署产生的备份，不读取宿主机的用户配置。
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export HOME=$root XDG_CONFIG_HOME=$root/cfg XDG_STATE_HOME=$root/state XDG_DATA_HOME=$root/data
export XDG_CACHE_HOME=$root/cache XDG_BIN_HOME=$root/bin PATH=/usr/bin:/bin
snap() { "$sl" snapshot "$@"; }
reject() { if snap "$@" >out 2>&1; then echo "unexpected success: $*" >&2; exit 1; fi; }
snap list >out
[[ ! -s out && ! -e state ]]
reject create --dry-run
reject restore ../bad -y
[[ ! -e state ]]

# 文件与目录私有渲染链接；目录中用户后来添加的文件不属于部署清单。
"$sl" config kitty btop -y
kitty=$(readlink cfg/kitty/kitty.conf)
btop=$(readlink cfg/btop)
cp cfg/kitty/kitty.conf kitty.initial
cp cfg/btop/btop.conf btop.initial
cp cfg/btop/themes/starlight.theme theme.initial
printf 'personal\n' >cfg/btop/other.conf
printf 'other\n' >cfg/unmanaged.conf
printf 'outside\n' >outside
ln -s "$root/outside" cfg/btop/other.link

# 同时覆盖自定义模板、独立复制的配置和自定义目录；排除外部链接和敏感条目。
mkdir sources
printf 'color=blue\n' >sources/colors.conf
chmod 640 sources/colors.conf
printf 'not-for-archive\n' >sources/token.txt
printf 'password=not-for-archive\n' >sources/prefs.conf
printf '#!/bin/sh\nexit 0\n' >sources/runner.sh
ln -s "$root/outside" sources/outside.link
printf 'user={{.Home}}\n' >template
cat >copy.toml <<'EOF'
mode="copy"
configs=["vim"]
[[dotfiles]]
source="sources"
target="editor"
EOF
cat >link.toml <<'EOF'
[[dotfiles]]
source="template"
target="example/preferences"
template=true
[[dotfiles]]
source="outside"
target="external/preferences"
EOF
"$sl" apply copy.toml -y
"$sl" apply link.toml -y
printf 'also personal\n' >cfg/editor/other.conf
snap create --dry-run >out
grep -Fq "$root/.vimrc" out
grep -Fq 'cfg/editor/colors.conf' out
grep -Fq 'cfg/example/preferences' out
if grep -Eq 'other\.conf|unmanaged|runner\.sh|outside\.link|external/preferences|token\.txt|prefs\.conf' out; then exit 1; fi
archive=state/starlight/snapshots
[[ ! -e $archive ]]
snap create
first=$(snap list)
[[ -f $archive/$first.json && $(stat -c %a "$archive/$first.json") == 600 ]]
if grep -Eq 'not-for-archive|outside\.link|runner\.sh|other\.conf' "$archive/$first.json"; then exit 1; fi
snap diff "$first" >out
grep -Fq '无差异' out

printf 'changed kitty\n' >cfg/kitty/kitty.conf
printf 'changed btop\n' >cfg/btop/btop.conf
printf 'changed theme\n' >cfg/btop/themes/starlight.theme
printf 'changed template\n' >cfg/example/preferences
chmod 600 cfg/editor/colors.conf
rm .vimrc
snap diff "$first" >live
grep -Fq '修改' live
grep -Fq '权限' live
grep -Fq "删除 $root/.vimrc" live
snap create
mapfile -t ids < <(snap list)
[[ ${#ids[@]} == 2 && ${ids[1]} == "$first" ]]
second=${ids[0]}
snap diff "$first" "$second" >between
diff <(grep -E '^  [-~+] ' live) <(grep -E '^  [-~+] ' between)
snap diff "$second" "$first" --software vim >out
grep -Fq "新增 $root/.vimrc" out

before=$("$sl" backups)
snap restore "$first" --software kitty,btop --file btop/btop.conf --dry-run >out
grep -Fq 'btop/btop.conf' out
if grep -Eq 'kitty\.conf|starlight\.theme' out; then exit 1; fi
reject restore "$first" --software bogus -y
reject restore "$first" --file '../outside' -y
reject restore "$first" --file "$root/cfg/unmanaged.conf" -y
reject restore "$first" --file btop/btop.conf,missing -y
reject restore "$first" --software kitty --file btop/btop.conf -y
reject restore "$first" --software kitty </dev/null
[[ $("$sl" backups) == "$before" && $(<cfg/btop/btop.conf) == 'changed btop' ]]
snap restore "$first" --file "$root/cfg/btop/btop.conf" -y
cmp cfg/btop/btop.conf btop.initial
[[ $(readlink cfg/btop) == "$btop" && $(<cfg/btop/themes/starlight.theme) == 'changed theme' ]]
[[ $(<cfg/btop/other.conf) == personal && $(<cfg/kitty/kitty.conf) == 'changed kitty' ]]
"$sl" restore latest -y
[[ $(<cfg/btop/btop.conf) == 'changed btop' ]]
snap restore "$first" --software kitty,example -y
cmp cfg/kitty/kitty.conf kitty.initial
[[ $(readlink cfg/kitty/kitty.conf) == "$kitty" && $(<cfg/example/preferences) == "user=$root" ]]
[[ $(<cfg/btop/btop.conf) == 'changed btop' ]]
snap restore "$first" -y
cmp cfg/btop/themes/starlight.theme theme.initial
cmp cfg/btop/btop.conf btop.initial
[[ -s .vimrc && $(stat -c %a cfg/editor/colors.conf) == 640 && $(<cfg/editor/other.conf) == 'also personal' ]]
before=$("$sl" backups)
snap restore "$first" -y
[[ $("$sl" backups) == "$before" ]]

# 指向外部的配置链接、祖先链接、快照替身和篡改后的路径都不能通过预检。
ln -sfn "$root/outside" cfg/kitty/kitty.conf
reject restore "$first" --software kitty -y
[[ $(readlink cfg/kitty/kitty.conf) == "$root/outside" && $(<outside) == outside ]]
ln -sfn "$kitty" cfg/kitty/kitty.conf
mv cfg/btop/themes real-themes
ln -s "$root/real-themes" cfg/btop/themes
reject restore "$first" --file btop/themes/starlight.theme -y
rm cfg/btop/themes
mv real-themes cfg/btop/themes
mv "$archive/$first.json" original.json
ln -s "$root/original.json" "$archive/$first.json"
reject restore "$first" -y
reject diff "$first" "$second"
rm "$archive/$first.json"
for target in "$root/outside" "$root/cfg/../outside" "$root/cfg/unmanaged.conf" "$root/bin/command"; do
    python3 - "$target" "$archive/$first.json" <<'PY'
import json, sys
with open('original.json') as f:
    data = json.load(f)
data['files'][0]['target'] = sys.argv[1]
with open(sys.argv[2], 'w') as f:
    json.dump(data, f)
PY
    reject restore "$first" -y
done
[[ $(<outside) == outside && $(<cfg/unmanaged.conf) == other && ! -e bin/command ]]
mv original.json "$archive/$first.json"

# 部署撤销后保留历史快照，不能借旧快照重新接管用户的文件。
mapfile -t backups < <("$sl" backups)
for backup in "${backups[@]}"; do "$sl" restore "$backup" -y; done
mkdir -p cfg/kitty
printf 'user-owned\n' >cfg/kitty/kitty.conf
reject restore "$first" --software kitty -y
[[ $(<cfg/kitty/kitty.conf) == user-owned ]]
snap diff "$first" "$second" --software kitty >out
grep -Fq 'kitty.conf' out
echo 'PASS: managed configuration snapshots, comparison, filtering, safety and recovery'
