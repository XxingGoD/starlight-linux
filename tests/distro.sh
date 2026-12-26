#!/usr/bin/env bash
# Guest only: /sl-ci contains read-only inputs from the candidate build. No network.
set -euo pipefail
[[ $# == 2 && ($2 == plan || $2 == install) ]] || { echo 'usage: distro.sh DISTRO plan|install' >&2; exit 2; }
# Never perform system transactions when invoked directly on a developer workstation.
[[ $EUID == 0 && -x /sl-ci/starlight && -f /sl-ci/timer && -f /sl-ci/distro.sh ]] || exit 2
if [[ ! -e /.dockerenv && ! -e /run/.containerenv ]]; then
    read -r _ _ count </proc/self/uid_map
    [[ ${container:-} == bwrap && $count == 1 ]] || exit 2
fi
# shellcheck source=/dev/null
source /etc/os-release
case $1:$ID:${VERSION_ID:-} in
    arch:arch:*) manager=pacman ;;
    debian:debian:13|ubuntu24:ubuntu:24.04|ubuntu26:ubuntu:26.04) manager=apt ;;
    fedora:fedora:44) manager=dnf ;;
    *) echo "Wrong distribution for $1: $PRETTY_NAME" >&2; exit 1 ;;
esac
printf '%s | %s | %s\n' "$PRETTY_NAME" "$manager" "$2"
export HOME=/tmp/sl-user PATH=/usr/bin:/bin LANG=C STARLIGHT_LANG=en DEBIAN_FRONTEND=noninteractive
export XDG_CONFIG_HOME=$HOME/config XDG_STATE_HOME=$HOME/state XDG_BIN_HOME=$HOME/bin XDG_DATA_HOME=$HOME/data
pkg=sl-ci-timer
mkdir -p "$XDG_CONFIG_HOME/starlight/packages.d"
cat >"$XDG_CONFIG_HOME/starlight/packages.d/$pkg.toml" <<EOF
spec = 1
id = "$pkg"
name = "Starlight matrix timer"
category = "cli"
description = "Isolated timer package"
homepage = "https://example.org/starlight-matrix"
EOF
cd "$HOME"
[[ ! -e /usr/bin/$pkg && ! -L /usr/bin/$pkg ]]
if [[ $2 == plan ]]; then
    /sl-ci/starlight install "$pkg" --dry-run >plan
    cat plan
    grep -Fq "+ $pkg  $manager $pkg" plan
    grep -Fq 'Preview only' plan
    [[ ! -e /usr/bin/$pkg && ! -e $XDG_STATE_HOME ]]
    echo 'PASS: plan'
    exit 0
fi

# Use the native manager and database. Only this disposable guest sees the test repository.
mkdir -p repo tools payload/usr/bin
cp /sl-ci/timer "payload/usr/bin/$pkg"
chmod 755 "payload/usr/bin/$pkg"
case $manager in
    apt)
        mkdir payload/DEBIAN
        cat >payload/DEBIAN/control <<EOF
Package: $pkg
Version: 1.0-1
Architecture: all
Maintainer: Starlight CI <ci@example.org>
Description: Offline matrix timer
EOF
        dpkg-deb --build --root-owner-group payload repo/timer.deb
        cat payload/DEBIAN/control >repo/Packages
        printf 'Filename: ./timer.deb\nSize: %s\nSHA256: %s\n\n' "$(stat -c %s repo/timer.deb)" \
            "$(sha256sum repo/timer.deb | cut -d' ' -f1)" >>repo/Packages
        echo "deb [trusted=yes] file:$HOME/repo ./" >local.list
        export APT_CONFIG=$HOME/apt.conf
        cat >apt.conf <<EOF
Dir::Etc::sourcelist "$HOME/local.list";
Dir::Etc::sourceparts "-";
APT::Sandbox::User "root";
Acquire::Languages "none";
EOF
        apt-get update
        ;;
    pacman)
        cat >payload/.PKGINFO <<EOF
pkgname = $pkg
pkgver = 1.0-1
pkgdesc = Offline matrix timer
arch = any
size = $(stat -c %s /sl-ci/timer)
EOF
        file=repo/$pkg-1.0-1-any.pkg.tar.gz
        bsdtar -czf "$file" -C payload .PKGINFO usr
        repo-add -q repo/fixture.db.tar.gz "$file"
        cat >pacman.conf <<EOF
[options]
Architecture = auto
SigLevel = Optional
[fixture]
Server = file://$HOME/repo
EOF
        printf '%s\n' '#!/bin/sh' 'exec /usr/bin/pacman --config "$HOME/pacman.conf" "$@"' >tools/pacman
        chmod 755 tools/pacman
        tools/pacman -Sy --noconfirm
        ;;
    dnf)
        mkdir repos
        cat >repos/fixture.repo <<EOF
[fixture]
name=Offline matrix timer
baseurl=file:///sl-ci/rpm
enabled=1
gpgcheck=0
EOF
        printf '%s\n' '#!/bin/sh' 'exec /usr/bin/dnf --setopt="reposdir=$HOME/repos" "$@"' >tools/dnf
        chmod 755 tools/dnf
        ;;
esac
export PATH=$HOME/tools:$PATH
/sl-ci/starlight install "$pkg" --yes
case $manager in
    apt) [[ $(dpkg-query -W -f='${db:Status-Status}' "$pkg") == installed ]] ;;
    pacman) pacman -Q "$pkg" ;;
    dnf) rpm -q "$pkg" ;;
esac
[[ $("/usr/bin/$pkg" 0.001s ready) == ready ]]
/sl-ci/starlight install "$pkg" --yes >again
grep -Fq 'All software requirements are met' again
echo 'PASS: native installation, executable and no-op replay'
