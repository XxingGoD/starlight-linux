#!/usr/bin/env bash
# Install only the CLI, or fetch one standalone archive without deploying it.
set -euo pipefail
repo=https://github.com/XxingGoD/starlight-linux
# Release pins maintained by tools/installer.py. Never trust a downloaded manifest.
version=v1.0.0
amd64_digest=fb6ddfab859b81eed020194df2e7be83f96240394863bc7bbe5cbe75b336b21b
arm64_digest=150f7315b5d1b10aef4cc14c1d50049ab96886b7b3061a5c80282a8c01042a7a
configs_digest=a0f63becfc6b7afa0919b32520735330a3fbbe25eacd921fadf51de574a1315e
scripts_digest=b05a2e0f62f53a3728f86657d5f3b1293a1861b97025d2ded12b576dddb3981b
source_digest=7ef15a7658f6435576533c16698082af0b899d6ee77d16d1e21b346816d24685
local_dir=
archive=
while (($#)); do
  case $1 in
    --from-dir) local_dir=${2:?请指定本地发行包目录}; shift 2 ;;
    --configs|--scripts)
      [[ -z $archive ]] || { echo '每次只下载一个压缩包。' >&2; exit 2; }
      archive=${1#--}; shift ;;
    *) echo '用法：bash install.sh [--configs|--scripts] [--from-dir dist]' >&2; exit 2 ;;
  esac
done
if [[ -n $archive ]]; then
  asset=starlight-$archive.tar.gz
  case $archive in
    configs) digest=$configs_digest ;;
    scripts) digest=$scripts_digest ;;
  esac
  dir=$PWD
  dest=$dir/$asset
else
  case $(uname -sm) in
    'Linux x86_64') asset=starlight-linux-amd64; digest=$amd64_digest ;;
    'Linux aarch64'|'Linux arm64') asset=starlight-linux-arm64; digest=$arm64_digest ;;
    *) echo '需要 Linux x86_64 或 ARM64。' >&2; exit 1 ;;
  esac
  dir=${XDG_BIN_HOME:-$HOME/.local/bin}
  [[ $dir == /* ]] || { echo 'XDG_BIN_HOME 必须是绝对路径。' >&2; exit 1; }
  dest=$dir/starlight
fi
mkdir -p -- "$dir"
tmp=$(mktemp -d "$dir/.starlight-XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT

build_from_source() {
  echo "发行包下载失败，改用固定源码构建 $version。" >&2
  git -c http.version=HTTP/1.1 -c http.followRedirects=false -c advice.detachedHead=false clone --quiet --depth 1 \
      --branch "$version" "$repo.git" "$tmp/src"
  (
    cd "$tmp/src"
    export LC_ALL=C
    # Build only from the files hashed here, never directly from the checkout.
    find assets src internal tools build.mcpp mcpp.toml mcpp.lock -type l -print -quit >"$tmp/links"
    [[ ! -s $tmp/links ]] || { echo '源码包含符号链接。' >&2; exit 1; }
    shopt -s globstar nullglob dotglob
    inputs=(build.mcpp mcpp.toml mcpp.lock tools/{artifact,embed}.py assets/banner.ansi
            src/**/*.{cpp,cppm,h,hpp} internal/desktop internal/packages/{*,*/*}.toml
            internal/presets/{standard.list,nvim.zip,yazi.zip})
    while IFS= read -r file || [[ -n $file ]]; do
      [[ $file =~ ^[A-Za-z0-9_./-]+$ && $file != /* && $file != *..* ]] || exit 1
      inputs+=("internal/presets/assets/$file")
    done <internal/presets/standard.list
    find "${inputs[@]}" -name __pycache__ -prune -o -type f ! -name '*.py[co]' -print0 | sort -zu >"$tmp/files"
    actual=$(xargs -0 sha256sum --zero <"$tmp/files" | sha256sum)
    [[ ${actual%% *} == "$source_digest" ]] || { echo '源码校验失败。' >&2; exit 1; }
    mkdir "$tmp/build"
    xargs -0 cp --parents -t "$tmp/build" -- <"$tmp/files"
    cd "$tmp/build"
    mcpp build --release --locked
    cp -- "$(python3 -I tools/artifact.py)" "$tmp/$asset"
  )
}

curl_status=0
if [[ -n $local_dir ]]; then
  cp -- "$local_dir/$asset" "$tmp/$asset"
else
  curl -q -fsSL --proto '=https' --proto-redir '=https' --connect-timeout 15 --retry 2 \
    --max-time 300 "$repo/releases/download/$version/$asset" -o "$tmp/$asset" || curl_status=$?
fi
# Only network/HTTP failures can select the separately pinned source path.
case $curl_status in
  0) (cd "$tmp" && printf '%s  %s\n' "$digest" "$asset" | sha256sum -c -) ;;
  5|6|7|16|18|22|28|52|55|56|92)
    if [[ -n $archive ]] || ! command -v git >/dev/null || ! command -v mcpp >/dev/null || ! command -v python3 >/dev/null; then
      echo "未能获取 $asset，请检查发行包地址或使用 --from-dir。" >&2; exit 1
    fi
    build_from_source ;;
  *) echo "下载 $asset 失败。" >&2; exit 1 ;;
esac
if [[ -n $archive ]]; then
  chmod 644 "$tmp/$asset"
else
  chmod 755 "$tmp/$asset"
  if ! actual=$("$tmp/$asset" --version) || [[ $actual != "starlight ${version#v}" ]]; then
    echo "可执行文件版本不匹配：需要 $version。" >&2; exit 1
  fi
fi
if [[ -e $dest || -L $dest ]]; then
  if [[ -L $dest || ! -f $dest || ( -z $archive && ! -x $dest ) ]] || ! cmp -s "$tmp/$asset" "$dest"; then
    echo "保留已有文件：$dest，请先手动移走。" >&2; exit 1
  fi
else
  ln -T -- "$tmp/$asset" "$dest"
fi
if [[ -n $archive ]]; then printf '压缩包已校验，尚未部署：%q\n' "$dest"; else printf '启动：%q\n' "$dest"; fi
