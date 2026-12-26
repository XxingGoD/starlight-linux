#!/usr/bin/env bash
# Desktop input planning runs only against local fixtures, never the caller's session.
set -euo pipefail
sl=$(realpath "$1")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
mkdir -p tools share/fcitx5/addon share/applications
: >share/fcitx5/addon/rime.conf
: >share/applications/org.fcitx.Fcitx5.desktop
ln -s /usr/bin/env tools/env
for cmd in startplasma-wayland fcitx5 fcitx5-remote; do
    printf '#!/bin/sh\nexit 1\n' >"tools/$cmd"
done
cat >tools/locale <<'SH'
#!/bin/sh
[ "$1" = -a ] || exit 1
printf '%s\n' C en_US.utf8 "$LOCALE_FIXTURE"
SH
cat >tools/fc-list <<'SH'
#!/bin/sh
[ "$FONTCONFIG_FILE" = /proc/self/fd/0 ] || exit 1
printf '%s\n' "$FONT_FIXTURE"
SH
chmod +x tools/startplasma-wayland tools/fcitx5 tools/fcitx5-remote tools/locale tools/fc-list
home=$root/existing
locale=zh_CN.utf8
fonts=$'Proportional\t0\t20-7e 4e00-6000\nSymbols Nerd Font\t0\tf120'
language=(LANG=en_US.UTF-8)
run() {
    env -i HOME="$home" XDG_CONFIG_HOME="$home/config" XDG_DATA_HOME="$home/data" \
        XDG_STATE_HOME="$home/state" XDG_BIN_HOME="$home/bin" XDG_DATA_DIRS="$root/share" \
        XDG_CONFIG_DIRS="$root/etc" PATH="$root/tools" LOCALE_FIXTURE="$locale" \
        FONT_FIXTURE="$fonts" "${language[@]}" "$sl" "$@"
}
plan() { run desktop plasma --experimental "$@"; }

# Existing settings and learned words must survive both install and restore.
rime=$home/data/fcitx5/rime
mkdir -p "$rime/rime_ice.userdb" "$home/config/fcitx5" "$home/config/fontconfig/conf.d"
printf 'Name=personal\n' >"$home/config/fcitx5/profile"
printf 'personal rules\n' >"$home/config/fontconfig/conf.d/99-starlight.conf"
printf 'custom KWin\n' >"$home/config/kwinrc"
printf 'mine\n' >"$rime/rime_ice.userdb/CURRENT"
printf 'custom phrase\n' >"$rime/custom_phrase.txt"
printf 'patch: {menu/page_size: 9}\n' >"$rime/default.custom.yaml"
mkdir -p 'ice source'/{cn_dicts,lua,opencc,rime_ice.userdb,build}
cd 'ice source'
printf 'schema: {schema_id: rime_ice}\n' >rime_ice.schema.yaml
printf 'name: rime_ice\n' >rime_ice.dict.yaml
printf 'schema_list: [{schema: rime_ice}]\n' >default.yaml
printf '拼音\n' >cn_dicts/base.dict.yaml
printf 'return {}\n' >lua/lunar.lua
printf '{}\n' >opencc/emoji.json
printf 'unrelated\n' >rime_ice.userdb/LOG
printf 'owner\n' >installation.yaml
printf 'upstream\n' >custom_phrase.txt
printf 'cache\n' >build/unused.schema.yaml
cd ..
existing() {
    [[ $(<"$home/config/fcitx5/profile") == Name=personal ]]
    [[ $(<"$home/config/fontconfig/conf.d/99-starlight.conf") == 'personal rules' ]]
    [[ $(<"$home/config/kwinrc") == 'custom KWin' ]]
    [[ $(<"$rime/rime_ice.userdb/CURRENT") == mine ]]
    [[ $(<"$rime/custom_phrase.txt") == 'custom phrase' ]]
    [[ $(<"$rime/default.custom.yaml") == 'patch: {menu/page_size: 9}' ]]
    [[ ! -e $rime/rime_ice.userdb/LOG && ! -e $rime/installation.yaml && ! -e $rime/build && ! -e $rime/default.yaml ]]
    [[ ! -e $home/config/environment.d/60-starlight-locale.conf ]]
}
plan --locale --rime 'ice source' --dry-run >preview
existing
[[ ! -e $rime/rime_ice.schema.yaml && ! -e $home/config/environment.d && ! -e $home/state ]]
grep -Fq '保留已有语言设置：LANG' preview
grep -Fq '中文缺字' preview
grep -Fq '等宽对齐有风险' preview
grep -Fq '缺少等宽 Nerd Fonts' preview
grep -Fq 'Emoji 缺字' preview
plan --locale --rime 'ice source' -y >result
existing
for file in rime_ice.schema.yaml rime_ice.dict.yaml cn_dicts/base.dict.yaml lua/lunar.lua opencc/emoji.json; do
    cmp "ice source/$file" "$rime/$file"
done
run restore -y
existing
[[ ! -e $rime/rime_ice.schema.yaml ]]

# A source link must not expose external files or leave a partial installation.
home=$root/clean
mkdir "$home"
ln -s "$root/existing/config/kwinrc" 'ice source/lua/escape.lua'
if plan --rime 'ice source' -y >rejected 2>&1; then exit 1; fi
grep -Fq 'lua/escape.lua' rejected
[[ ! -e $home/config && ! -e $home/data ]]

# A system-provided schema needs only a user selection patch. No LANG is selected here.
mkdir -p share/rime-data
: >share/rime-data/rime_ice.schema.yaml
language=()
fonts=$'JetBrains Mono\t100\t20-7e\nNoto Sans Mono CJK SC\t90\t4e00-9fff\nSymbols Nerd Font Mono\t100\tf120\nNoto Color Emoji\t\t1f600-1f64f'
locale=zh_CN.UTF-8
plan --chinese --dry-run >preview
grep -Fq '字形和等宽属性抽查通过' preview
if grep -Fq '60-starlight-locale.conf' preview; then exit 1; fi
plan --locale -y >result
grep -Fq "LANG=\${LANG:-zh_CN.UTF-8}" "$home/config/environment.d/60-starlight-locale.conf"
grep -Fq 'InputMethod='"$root/share/applications/org.fcitx.Fcitx5.desktop" "$home/config/kwinrc"
grep -Fq 'DefaultIM=rime' "$home/config/fcitx5/profile"
grep -Fq 'schema: rime_ice' "$home/data/fcitx5/rime/default.custom.yaml"
[[ ! -e $home/data/fcitx5/rime/rime_ice.schema.yaml ]]
for family in 'Noto Sans CJK SC' 'Symbols Nerd Font Mono' 'Noto Color Emoji'; do
    grep -Fq "$family" "$home/config/fontconfig/conf.d/99-starlight.conf"
done
run restore -y
locale=zh_TW.utf8
if plan --locale -y >rejected 2>&1; then exit 1; fi
grep -Fq 'zh_CN.UTF-8' rejected
[[ ! -e $home/config/environment.d/60-starlight-locale.conf ]]

# GNOME uses a session-specific autostart; never shadow an existing disabled entry.
home=$root/gnome
mkdir -p "$home/config/autostart"
printf '#!/bin/sh\nexit 1\n' >tools/gnome-session
chmod +x tools/gnome-session
entry=$home/config/autostart/org.fcitx.Fcitx5.desktop
run desktop gnome --experimental --chinese -y >result
grep -Fq 'OnlyShowIn=GNOME;' "$entry"
grep -Fq 'QT_IM_MODULE=' "$home/config/environment.d/60-starlight-input.conf"
run restore -y
printf '[Desktop Entry]\nHidden=true\n' >"$entry"
run desktop gnome --experimental --chinese -y >result
grep -Fxq 'Hidden=true' "$entry"
echo 'PASS: isolated language, input and font planning'
