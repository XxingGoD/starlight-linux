#!/usr/bin/env bash
# Install only the CLI, or fetch one standalone archive without deploying it.
set -euo pipefail
version=v0.5.5
repo=https://github.com/XxingGoD/starlight-linux
source_digest=210c3433f9c59b926c7c93eb00954bf4b8dedf54499ec5603ac318a6bc0f3857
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
    configs) digest=0300d2dfb967e13742db5bff824a2afe5149010eeaa65bdc6aeb02183de00166 ;;
    scripts) digest=b05a2e0f62f53a3728f86657d5f3b1293a1861b97025d2ded12b576dddb3981b ;;
  esac
  dir=$PWD
  dest=$dir/$asset
else
  case $(uname -sm) in
    'Linux x86_64')
      asset=starlight-linux-amd64
      digest=7395d71e0f560be57ba2508513631c62311d7149b6a38113b3b8d3b140275c56
      local_digest=690452b70faba295eefdaca46357eecdff05074ecf171edd33fc049a19840744 ;;
    'Linux aarch64'|'Linux arm64')
      asset=starlight-linux-arm64
      digest=3fac07b27e062aa779ebbbcf7db4a064cf6d280006d8d30c0ebd447dff101efb
      local_digest=305f4cd0b2a40a08e0e25b9b8d50829c1a6ad92fdfc8308a7464f9bd7c360138 ;;
    *) echo '需要 Linux x86_64 或 ARM64。' >&2; exit 1 ;;
  esac
  # dist/ is v0.5.9. Keep the published download and source pins until release.
  if [[ -n $local_dir ]]; then digest=$local_digest; fi
  dir=${XDG_BIN_HOME:-$HOME/.local/bin}
  [[ $dir == /* ]] || { echo 'XDG_BIN_HOME 必须是绝对路径。' >&2; exit 1; }
  dest=$dir/starlight
fi
mkdir -p -- "$dir"
tmp=$(mktemp -d "$dir/.starlight-XXXXXXXX")
trap 'rm -rf -- "$tmp"' EXIT
fetch() {
  if [[ -n $local_dir ]]; then
    cp -- "$local_dir/$asset" "$tmp/$asset"
  else
    curl -fsSL --proto '=https' --proto-redir '=https' --connect-timeout 15 --retry 2 \
      --max-time 300 "$repo/releases/download/$version/$asset" -o "$tmp/$asset"
  fi
}
if fetch; then
  (cd "$tmp" && printf '%s  %s\n' "$digest" "$asset" | sha256sum -c -)
elif [[ -z $archive && -z $local_dir ]] && command -v git >/dev/null && command -v mcpp >/dev/null && command -v python3 >/dev/null; then
  echo "发行包下载失败，改用固定源码构建 $version。" >&2
  git -c http.version=HTTP/1.1 -c advice.detachedHead=false clone --quiet --depth 1 \
      --branch "$version" "$repo.git" "$tmp/src"
  (
    cd "$tmp/src"
    export LC_ALL=C
    [[ -z $(find assets src internal tools build.mcpp mcpp.toml mcpp.lock -type l -print -quit) ]] || exit 1
    inputs=(assets src internal/packages internal/presets/{standard.list,nvim.zip,yazi.zip} tools build.mcpp mcpp.toml mcpp.lock)
    while IFS= read -r file; do
      [[ $file =~ ^[A-Za-z0-9_./-]+$ && $file != /* && $file != *..* ]] || exit 1
      inputs+=("internal/presets/assets/$file")
    done <internal/presets/standard.list
    actual=$(find "${inputs[@]}" -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum)
    [[ ${actual%% *} == "$source_digest" ]] || { echo '源码校验失败。' >&2; exit 1; }
    mkdir "$tmp/build"
    cp -R --parents -- "${inputs[@]}" "$tmp/build/"
    cd "$tmp/build"
    mcpp build --release
    cp -- "$(python3 tools/artifact.py)" "$tmp/$asset"
  )
else
  echo "未能获取 $asset，请检查发行包地址或使用 --from-dir。" >&2; exit 1
fi
if [[ -n $archive ]]; then chmod 644 "$tmp/$asset"; else chmod 755 "$tmp/$asset"; fi
if [[ -e $dest || -L $dest ]]; then
  if ! cmp -s "$tmp/$asset" "$dest" || [[ -z $archive && ! -x $dest ]]; then
    echo "保留已有文件：$dest，请先手动移走。" >&2; exit 1
  fi
else
  ln -T -- "$tmp/$asset" "$dest"
fi
if [[ -n $archive ]]; then printf '压缩包已校验，尚未部署：%q\n' "$dest"; else printf '启动：%q\n' "$dest"; fi
