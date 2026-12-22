#!/usr/bin/env bash
# Install just the Starlight CLI. Application and configuration changes require
# a separate confirmed action, even when this script is piped into bash.
set -euo pipefail
version=v0.4.0
case $(uname -sm) in
  'Linux x86_64') arch=amd64 ;;
  'Linux aarch64'|'Linux arm64') arch=arm64 ;;
  *) echo '需要 Linux x86_64 或 ARM64。' >&2; exit 1 ;;
esac
bin=${XDG_BIN_HOME:-$HOME/.local/bin}
[[ $bin == /* ]] || { echo 'XDG_BIN_HOME 必须是绝对路径。' >&2; exit 1; }
mkdir -p -- "$bin"
tmp=$(mktemp -d "$bin/.starlight-XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
base="https://github.com/XxingGoD/starlight-linux/releases/download/$version"
asset="starlight-linux-$arch"
get() { curl -fsSL --proto '=https' --proto-redir '=https' --connect-timeout 15 --retry 2 --max-time 300 "$base/$1" -o "$tmp/$1"; }
get SHA256SUMS
get "$asset"
(cd "$tmp" && awk -v file="$asset" '$2==file && length($1)==64 {print $1"  "file}' SHA256SUMS | sha256sum -c -)
chmod 755 "$tmp/$asset"
if [[ -e $bin/starlight || -L $bin/starlight ]]; then
  cmp -s "$tmp/$asset" "$bin/starlight" && [[ -x $bin/starlight ]] || { echo "保留已有文件：$bin/starlight，请先手动移走。" >&2; exit 1; }
else
  ln -- "$tmp/$asset" "$bin/starlight"
fi
printf '启动：%q\n' "$bin/starlight"
