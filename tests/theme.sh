#!/usr/bin/env bash
# No inherited display, bus, running compositor, package manager or user config.
set -euo pipefail
sl=$(realpath "${1:?pass the development binary}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
mkdir -p tools bin config/{gtk-3.0,kitty,matugen,yazi,nvim}
run() {
    env -i PATH="$root/tools" HOME="$root" XDG_STATE_HOME="$root/state" XDG_BIN_HOME="$root/bin" \
        XDG_DATA_HOME="$root/data" XDG_CONFIG_HOME="$root/config" "$@"
}
plasma() { run "$sl" desktop plasma --experimental "$@"; }
reject() { if "$@" >out 2>&1; then echo '意外接受失败场景' >&2; exit 1; fi; }
# These are availability fixtures only. Invoking either is a test failure.
for cmd in startplasma-wayland dms; do
    cat >"tools/$cmd" <<'SH'
#!/bin/sh
: >"$HOME/unexpected"; exit 91
SH
done
cat >tools/plasma-apply-wallpaperimage <<'SH'
#!/bin/sh
[ "$#" = 1 ] || exit 92
printf '%s\n' "$1" >"$HOME/last-wallpaper"
[ ! -e "$HOME/fail-set" ]
SH
cat >bin/sl-action <<'SH'
#!/bin/sh
[ "$#" = 3 ] && [ "$1" = set-wallpaper ] && [ "$2" = dms ] || exit 93
printf '%s\n' "$3" >"$HOME/last-wallpaper"
[ ! -e "$HOME/fail-set" ]
SH
chmod +x tools/* bin/sl-action
ln -s "$sl" bin/starlight
printf 'font_size 13' >config/kitty/kitty.conf
printf 'label { padding: 7px; }\n' >config/gtk-3.0/gtk.css
printf '[Settings]\ngtk-font-name=Private\n' >config/gtk-3.0/settings.ini
printf '[mgr]\ncwd = { bold = true }\n' >personal
ln -s ../../personal config/yazi/theme.toml
printf 'vim.g.personal = true\n' >config/nvim/init.lua
printf 'not valid TOML [\n' >config/matugen/config.toml
cp -a config original
plasma --theme dark --dry-run >out
diff -r original config
[[ ! -e state && ! -e data ]]
plasma --theme dark -y >out
cp config/kitty/kitty.conf included
cp config/starship.toml dark-prompt
printf '\n# personal setting\n' >>config/starship.toml
cp config/starship.toml edited-prompt
plasma --theme light -y >out
cmp included config/kitty/kitty.conf
grep -Fxq 'font_size 13' included
[[ $(grep -c '^include ' included) == 1 ]]
[[ $(grep -c '^@import ' config/gtk-3.0/gtk.css) == 1 ]]
grep -Fxq 'label { padding: 7px; }' config/gtk-3.0/gtk.css
cmp original/gtk-3.0/settings.ini config/gtk-3.0/settings.ini
cmp edited-prompt config/starship.toml
cmp original/nvim/init.lua config/nvim/init.lua
[[ $(readlink config/yazi/theme.toml) == ../../personal ]]
grep -Fxq 'cwd = { bold = true }' personal
if cmp -s dark-prompt config/starlight/theme/starship.toml; then
    echo '切换明暗模式未刷新 Starship 配色' >&2
    exit 1
fi
grep -Fq "background = 'light'" config/nvim/plugin/starlight.lua
grep -Fxq 'gtk-application-prefer-dark-theme=0' config/gtk-4.0/settings.ini

# Use an image created here, not the host wallpaper. Include shell punctuation.
image="$root/夜空 ' \$(touch unexpected).png"
run /usr/bin/python3 -I - "$image" <<'PY'
import struct, sys, zlib

def chunk(name, data):
    return struct.pack('>I', len(data)) + name + data + struct.pack('>I', zlib.crc32(name + data))

with open(sys.argv[1], 'wb') as f:
    f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', 32, 32, 8, 2, 0, 0, 0)))
    f.write(chunk(b'IDAT', zlib.compress((b'\0' + bytes([201, 35, 117]) * 32) * 32)))
    f.write(chunk(b'IEND', b''))
PY
if [[ -x /usr/bin/matugen ]]; then
    ln -s /usr/bin/matugen tools/matugen
else
    # Exercise the same transaction on systems without the optional package.
    cat >tools/matugen <<'PY'
#!/usr/bin/python3 -I
import json, sys
assert '--dry-run' in sys.argv and sys.argv[sys.argv.index('--config') + 1] == '/dev/stdin'
assert '[config]' in sys.stdin.read()
roles = 'primary on_primary secondary outline error surface on_surface surface_container primary_container surface_variant on_surface_variant surface_container_lowest surface_container_low surface_container_high surface_container_highest'
print(json.dumps({'colors': {role: {mode: {'color': f'#{i+130:02x}4b94'} for mode in ['light', 'dark']} for i, role in enumerate(roles.split())}}))
PY
    chmod +x tools/matugen
fi
plasma --theme dark --wallpaper "$image" --dry-run >out
[[ ! -e last-wallpaper ]]
cp -a config before
touch fail-set
reject plasma --theme dark --wallpaper "$image" -y
[[ $(<last-wallpaper) == "$image" ]]
diff -r before config
rm fail-set last-wallpaper
run "$sl" desktop niri --theme-only --theme dark --dms --wallpaper "$image" -y >out
[[ $(<last-wallpaper) == "$image" ]]
run /usr/bin/python3 -I - <<'PY'
import json, pathlib, tomllib
c = pathlib.Path('config')
t = c / 'starlight/theme'
settings = json.loads((c / 'dms/config.d/starlight-theme.json').read_text())
accent = json.loads(pathlib.Path(settings['customThemeFile']).read_text())['primary']
assert accent != '#89d4ff'
for filename in ['niri.kdl', 'kitty.conf', 'gtk.css', 'starship.toml', 'yazi.toml', 'nvim.lua']:
    text = (t / filename).read_text()
    assert accent in text, filename
    if filename.endswith('.toml'):
        tomllib.loads(text)
PY
rm last-wallpaper
cp -a config good
cp "$image" 'next.png'
touch fail-set
reject run "$root/bin/sl-theme" "$root/next.png"
[[ $(<last-wallpaper) == "$root/next.png" ]]
diff -r good config
rm fail-set last-wallpaper tools/matugen
# Reject a palette that could inject new directives before touching any target.
cat >tools/matugen <<'SH'
#!/bin/sh
printf '%s\n' '{"colors":{"surface":{"dark":{"color":"#000000\nexec x"}}}}'
SH
chmod +x tools/matugen
reject run "$root/bin/sl-theme" "$image"
diff -r good config
[[ ! -e unexpected && ! -e last-wallpaper ]]
echo 'PASS: isolated theme switch, preserved custom files, wallpaper callback and rollback'
