#!/usr/bin/env bash
# Arch integration: a local repository, real pacman, no host DB, network or sudo.
set -euo pipefail
sl=$(realpath "${1:?pass the dynamically linked development binary}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export HOME=$root XDG_BIN_HOME=$root/bin XDG_STATE_HOME=$root/state XDG_DATA_HOME=$root/data XDG_CONFIG_HOME=$root/config
mkdir -p tools payload/usr/bin sysroot db cache repo
cat >tools/pacman <<'SH'
#!/bin/sh
exec /usr/bin/pacman --config "$HOME/local.conf" --root "$HOME/sysroot" --dbpath "$HOME/db" \
     --cachedir "$HOME/cache" --logfile "$HOME/pacman.log" "$@"
SH
printf '#!/bin/sh\nexit 91\n' >tools/sudo
chmod +x tools/*
export PATH=$root/tools:$root/sysroot/usr/bin:/usr/bin
cat >local.conf <<EOF
[options]
Architecture = auto
SigLevel = Optional
[fixture]
Server = file://$root/repo
EOF
package() {
    local file=repo/sl-native-example-$1-1-any.pkg.tar.gz
    cat >payload/.PKGINFO <<EOF
pkgname = sl-native-example
pkgver = $1-1
pkgdesc = Native smoke test
arch = any
size = 36
EOF
    printf '#!/bin/sh\necho native-example-%s\n' "$1" >payload/usr/bin/sl-native-example
    chmod +x payload/usr/bin/sl-native-example
    bsdtar -czf "$file" -C payload .PKGINFO usr
    repo-add -q repo/fixture.db.tar.gz "$file"
}
package 1.0
cat >sample.toml <<'EOF'
spec = 1
id = "sl-native-example"
name = "Native Example"
description = "离线安装测试"
homepage = "https://example.org/project"
EOF
"$sl" plugin add sample.toml
"$sl" search 离线安装测试 | grep -F 'sl-native-example'
"$sl" install --dry-run sl-native-example | grep -F 'pacman sl-native-example'
[[ ! -e sysroot/usr/bin/sl-native-example ]]
export SL="$sl" TERM=xterm-256color
unset NO_COLOR
fakeroot -- pacman -Sy --noconfirm
fakeroot -- script -qec "\"\$SL\" install sl-native-example -y" terminal.log
pacman -Q sl-native-example
grep -Fq $'\033[38;5;115msl-native-example · 完成' terminal.log
grep -Fq '100%' terminal.log
[[ $(sysroot/usr/bin/sl-native-example) == native-example-1.0 ]]
"$sl" plugin remove sl-native-example
[[ $(sysroot/usr/bin/sl-native-example) == native-example-1.0 ]]
"$sl" plugin add sample.toml
package 2.0
fakeroot -- pacman -Syy --noconfirm
"$sl" outdated >out
grep -F '1.0-1 → 2.0-1' out
"$sl" update sl-native-example --dry-run
[[ $(sysroot/usr/bin/sl-native-example) == native-example-1.0 ]]
fakeroot -- "$sl" update sl-native-example -y
[[ $(sysroot/usr/bin/sl-native-example) == native-example-2.0 ]]
"$sl" remove sl-native-example --dry-run >out
grep -F 'usr/bin/sl-native-example' out
[[ -x sysroot/usr/bin/sl-native-example ]]
fakeroot -- "$sl" remove sl-native-example -y
[[ ! -e sysroot/usr/bin/sl-native-example ]]
"$sl" history >out
grep -F '2.0-1 → 已移除' out
echo 'PASS: real local pacman install, plugin removal, upgrade and uninstall'
