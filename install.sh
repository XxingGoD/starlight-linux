#!/usr/bin/env bash
# Install just the Starlight CLI. Application and configuration changes require
# a separate confirmed action, even when this script is piped into bash.
set -euo pipefail
version=v0.4.0
revision=10c53cadb7136325b9eb6f797b60436fd1e10e7f
case $(uname -sm) in
  'Linux x86_64') arch=amd64; digest=e0ca1ea780b85c813883f59b93f43a37fc7e4511d6a8bfdd0c04eea95119f6fa ;;
  'Linux aarch64'|'Linux arm64') arch=arm64; digest=66dbe92e4ead03bba3d323500e778d43cf8bd54e5db2f1f64cea3560f97df85d ;;
  *) echo '需要 Linux x86_64 或 ARM64。' >&2; exit 1 ;;
esac
bin=${XDG_BIN_HOME:-$HOME/.local/bin}
[[ $bin == /* ]] || { echo 'XDG_BIN_HOME 必须是绝对路径。' >&2; exit 1; }
mkdir -p -- "$bin"
tmp=$(mktemp -d "$bin/.starlight-XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
repo=https://github.com/XxingGoD/starlight-linux
asset="starlight-linux-$arch"
if command -v curl >/dev/null && curl -fsSL --proto '=https' --proto-redir '=https' \
    --connect-timeout 15 --retry 2 --max-time 300 "$repo/releases/download/$version/$asset" -o "$tmp/$asset"; then
  # A checksum error must stop installation, never switch to another source.
  (cd "$tmp" && printf '%s  %s\n' "$digest" "$asset" | sha256sum -c -)
else
  if ! command -v git >/dev/null || ! command -v go >/dev/null; then
    echo '发行包下载失败。请检查 GitHub 连接，或安装 Git 和 Go 1.24+ 后重试。' >&2
    exit 1
  fi
  echo "发行包下载失败，改用固定源码构建 $version。" >&2
  git -c http.version=HTTP/1.1 -c advice.detachedHead=false clone --quiet --depth 1 \
      --branch "$version" "$repo.git" "$tmp/src"
  [[ $(git -C "$tmp/src" rev-parse HEAD) == "$revision" ]] || { echo '源码版本不匹配。' >&2; exit 1; }
  (cd "$tmp/src" && GOWORK=off CGO_ENABLED=0 GOOS=linux GOARCH="$arch" go build -mod=readonly \
      -trimpath -buildvcs=false -ldflags='-s -w' -o "$tmp/$asset" ./cmd/starlight)
fi
chmod 755 "$tmp/$asset"
if [[ -e $bin/starlight || -L $bin/starlight ]]; then
  cmp -s "$tmp/$asset" "$bin/starlight" && [[ -x $bin/starlight ]] || { echo "保留已有文件：$bin/starlight，请先手动移走。" >&2; exit 1; }
else
  ln -- "$tmp/$asset" "$bin/starlight"
fi
printf '启动：%q\n' "$bin/starlight"
