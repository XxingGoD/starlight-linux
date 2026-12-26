#!/usr/bin/env bash
# 隔离会话和 PATH：只有测试替身能响应输出查询和启动命令。
set -euo pipefail
sl=$(realpath "${1:?请提供开发版程序路径}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
mkdir tools
cat >tools/display <<'SH'
#!/bin/sh
case "${0##*/}:$*" in
    'niri:msg --json outputs'|'hyprctl:-j monitors'|'kscreen-doctor:-j') printf '%s\n' "$OUTPUTS" ;;
    *) exit 1 ;;
esac
SH
cat >tools/session <<'SH'
#!/bin/sh
case "${0##*/}:$*" in
    'systemctl:--user show dms.service --property=ActiveState --value') printf '%s\n' "$SERVICE" ;;
    'dms:ipc call lock isLocked') exit "$IPC" ;;
    'dms:run') echo dms >>"$HOME/started" ;;
    'fcitx5-remote:--check') exit "$IPC" ;;
    'fcitx5:-d') echo fcitx >>"$HOME/started" ;;
    *) exit 2 ;;
esac
SH
chmod +x tools/display tools/session
for tool in niri hyprctl kscreen-doctor; do ln -s display "tools/$tool"; done
for tool in systemctl dms fcitx5-remote fcitx5; do ln -s session "tools/$tool"; done
for tool in Hyprland kitty satty wl-copy wl-paste orbit bgpicker python3 fuzzel notify-send \
            wl-screenrec slurp wpctl brightnessctl thunar grim; do
    ln -s /bin/false "tools/$tool"
done
isolated=(env -i "HOME=$root" "PATH=$root/tools" "XDG_CONFIG_HOME=$root/config"
          "XDG_STATE_HOME=$root/state" "XDG_DATA_HOME=$root/data" "XDG_BIN_HOME=$root/my bin")
run() {
    "${isolated[@]}" "OUTPUTS=${outputs-}" "${session[@]}" "$sl" "$@"
}
niri=config/starlight/niri/config.kdl
hypr=config/starlight/hyprland/hyprland.conf
session=(XDG_CURRENT_DESKTOP=niri XDG_SESSION_TYPE=wayland "NIRI_SOCKET=$root/not-a-socket")
outputs='{
    "Virtual-3":{"current_mode":1,"logical":{"scale":1.25},"modes":[
        {"width":1280,"height":720,"refresh_rate":60000},
        {"width":2560,"height":1440,"refresh_rate":59940}]},
    "Panel-8":{"current_mode":0,"logical":{"scale":2},"modes":[
        {"width":3840,"height":2160,"refresh_rate":120000}]},
    "Offline":{"current_mode":null,"logical":null,"modes":[]},
    "Invalid":{"current_mode":7,"logical":{"scale":1},"modes":[]},
    "Unsafe\"; spawn-at-startup \"oops":{"current_mode":0,"logical":{"scale":1},"modes":[
        {"width":800,"height":600,"refresh_rate":60000}]}
}'
opts=(desktop niri --dms --bgpicker --orbit)
run "${opts[@]}" --dry-run >preview
grep -Fq '2560x1440@59.940' preview
[[ ! -e config && ! -e state && ! -e 'my bin' && ! -e started ]]
run "${opts[@]}" -y
[[ $(<config/niri/config.kdl) == 'include "../starlight/niri/config.kdl"' ]]
[[ $(grep -c '^output ' "$niri") == 2 ]]
grep -Fq 'output "Virtual-3" { mode "2560x1440@59.940"; scale 1.25;' "$niri"
grep -Fq 'output "Panel-8" { mode "3840x2160@120.000"; scale 2;' "$niri"
if grep -Eq 'Unsafe|Invalid|Offline|oops' "$niri"; then exit 1; fi
grep -Fq 'spawn "orbit"' "$niri"
grep -Fq 'spawn "bgpicker"' "$niri"
grep -Fq 'move-window-to-workspace "desk-4"' "$niri"
[[ $(grep -c '^spawn-at-startup .*"dms"' "$niri") == 1 && ! -e started ]]
# 在用户服务启动中、已有手动启动的实例、两者都不存在时分别执行会话入口。
start() { "${isolated[@]}" "SERVICE=$1" "IPC=$2" "$root/my bin/starlight-session-start" dms; }
start activating 1
start inactive 0
[[ ! -e started ]]
start inactive 1
[[ $(<started) == dms ]]
for status in 0 1; do
    "${isolated[@]}" "IPC=$status" "$root/my bin/starlight-session-start" fcitx5
done
[[ $(<started) == $'dms\nfcitx' ]]
run "${opts[@]}" -y
[[ $(grep -c '^include ' config/niri/config.kdl) == 1 ]]
# IPC 中断不残留旧输出；新会话登录时让 Niri 自动选择。
outputs='not-json'
run desktop niri -y
if grep -Eq '^output |spawn "(orbit|bgpicker|dms)"|^spawn-at-startup' "$niri"; then exit 1; fi
cp "$niri" previous
session=(XDG_CURRENT_DESKTOP=Hyprland XDG_SESSION_TYPE=wayland HYPRLAND_INSTANCE_SIGNATURE=fixture)
outputs='[{"name":"New-7","width":1920,"height":1080,"refreshRate":143.998,"scale":1.5},
          {"name":"Bad,disable","width":800,"height":600,"refreshRate":60,"scale":1}]'
run desktop hyprland --experimental --bgpicker -y
grep -Fq 'monitor = New-7,1920x1080@143.998,auto,1.5' "$hypr"
grep -Fq 'monitor = ,preferred,auto,auto' "$hypr"
if grep -Fq 'Bad,disable' "$hypr"; then exit 1; fi
grep -Fq "'$root/my bin/sl-action'" "$hypr"
grep -Fq 'movetoworkspace, 4' "$hypr"
cmp previous "$niri"
run restore -y
[[ ! -e config/hypr/hyprland.conf && ! -e $hypr ]]
cmp previous "$niri"
# A Lua-capable installation must not mask an existing hyprlang entry.
mkdir -p share/hypr
: >share/hypr/hyprland.lua
printf '# personal\n' >config/hypr/hyprland.conf
run desktop hyprland --experimental --theme dark -y
[[ ! -e config/hypr/hyprland.lua && $(<config/hypr/hyprland.conf) == '# personal' ]]
run restore -y
rm config/hypr/hyprland.conf
run desktop hyprland --experimental --theme dark -y
lua=config/starlight/hyprland/hyprland.lua
grep -Fq "$root/$lua" config/hypr/hyprland.lua
grep -Fq "output='New-7', mode='1920x1080@143.998', position='auto', scale=1.5" "$lua"
grep -Fq "hl.bind('SUPER+SHIFT+4', hl.dsp.window.move({workspace=4}))" "$lua"
grep -Fq "$root/config/starlight/theme/hyprland.lua" "$lua"
run desktop hyprland --theme-only --theme light -y
grep -Fq 'rgb(005f86)' config/starlight/theme/hyprland.lua
run restore -y
grep -Fq 'rgb(89d4ff)' config/starlight/theme/hyprland.lua
run restore -y
[[ ! -e config/hypr/hyprland.lua && ! -e $lua ]]
cmp previous "$niri"
rm share/hypr/hyprland.lua
session=(XDG_CURRENT_DESKTOP=KDE WAYLAND_DISPLAY=test-only)
outputs='{"outputs":[
 {"connected":true,"enabled":true,"name":"A-1","currentModeId":"2","scale":1.5,"modes":[
 {"id":"1","size":{"width":800,"height":600},"refreshRate":60},
 {"id":"2","size":{"width":2560,"height":1440},"refreshRate":120}]},
 {"name":"B-1","connected":true,"enabled":false}]}'
run desktop niri -y
grep -Fq 'output "A-1" { mode "2560x1440@120.000"; scale 1.5;' "$niri"
[[ $(grep -c '^output ' "$niri") == 1 ]]
run restore -y
cmp previous "$niri"
# 现有入口和指向个人配置的链接均不接管。
printf 'binds { Mod+Q { quit; } }\n' >config/niri/config.kdl
cp config/niri/config.kdl personal
session=()
run desktop niri -y
cmp personal config/niri/config.kdl
mkdir -p config/hypr
ln -s "$root/personal" config/hypr/hyprland.conf
run desktop hyprland --experimental -y
[[ -L config/hypr/hyprland.conf ]]
cmp personal config/niri/config.kdl
echo 'PASS: compositor output selection, isolated sessions, guarded DMS startup and recovery'
