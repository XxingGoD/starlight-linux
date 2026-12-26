#!/usr/bin/env bash
# Offline installer regression. Only curl, git and the source build are fixtures.
set -euo pipefail
project=$(realpath "$(dirname "$0")/..")
dist=$(realpath "${1:?pass the generated release directory}")
installer=$dist/install.sh
generator=$project/tools/installer.py
python3 "$generator" check "$dist"
case $(uname -m) in
  x86_64) native=starlight-linux-amd64 ;;
  aarch64|arm64) native=starlight-linux-arm64 ;;
  *) echo 'Unsupported installer test host' >&2; exit 1 ;;
esac
version=$(python3 -c 'import sys,tomllib; print(tomllib.load(open(sys.argv[1], "rb"))["package"]["version"])' "$project/mcpp.toml")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export project dist native expected_version=$version HOME=$root XDG_BIN_HOME="$root/local bin"
export XDG_CONFIG_HOME=$root/config XDG_STATE_HOME=$root/state XDG_DATA_HOME=$root/data XDG_CACHE_HOME=$root/cache
mkdir tools altered downloads
cat >tools/curl <<'SH'
#!/usr/bin/env bash
set -euo pipefail
url=${@: -3:1}
[[ $* == *'--proto =https --proto-redir =https '* && ${@: -2:1} == -o ]]
[[ $url == "https://github.com/XxingGoD/starlight-linux/releases/download/v$expected_version/"* ]]
: >"$HOME/requested"
case $download in
  ok) cp -- "$dist/${url##*/}" "${!#}" ;;
  corrupt) cp -- "$HOME/altered/${url##*/}" "${!#}" ;;
  unavailable) exit 7 ;;
  write-error) exit 23 ;;
esac
SH
cat >tools/git <<'SH'
#!/usr/bin/env bash
set -euo pipefail
[[ $* == *"--branch v$expected_version https://github.com/XxingGoD/starlight-linux.git "* ]]
: >"$HOME/cloned"
dest=${!#}
mkdir "$dest"
cd "$project"
# No Git metadata, dist, target, or nonstandard presets in this checkout.
inputs=(assets/banner.ansi src internal/{desktop,packages} tools/{artifact,embed}.py
        build.mcpp mcpp.toml mcpp.lock internal/presets/{standard.list,nvim.zip,yazi.zip})
while IFS= read -r name || [[ -n $name ]]; do
  inputs+=("internal/presets/assets/$name")
done <internal/presets/standard.list
cp -R --parents -- "${inputs[@]}" "$dest/"
cd "$dest"
mkdir -p internal/desktop/__pycache__
: >internal/desktop/__pycache__/ignored.pyc
: >tools/unrelated.py
if [[ $fallback == tamper ]]; then
  chmod u+w internal/desktop/sl-theme
  printf '\n# damaged\n' >>internal/desktop/sl-theme
fi
SH
cat >tools/mcpp <<'SH'
#!/usr/bin/env bash
set -euo pipefail
: >"$HOME/built"
[[ $* == 'build --release --locked' && $fallback == ok ]]
[[ -f internal/desktop/sl-theme && -f src/main.cpp && -f tools/embed.py ]]
[[ ! -e tools/unrelated.py && ! -e internal/desktop/__pycache__ ]]
# Replay mcpp's successful result with the real native binary. The installer
# still has to resolve it through the verified tools/artifact.py.
mkdir target
python3 - <<'PY'
import json, os
from pathlib import Path
artifact = {'name': 'starlight', 'kind': 'bin', 'path': os.path.join(os.environ['dist'], os.environ['native'])}
result = 'target/result.json'
Path(result).write_text(json.dumps({'data': {'artifacts': [artifact]}}))
Path('target/.last-result.json').write_text(json.dumps({'data': {'status': 'ok', 'result': result}}))
PY
SH
chmod +x tools/*
export PATH=$root/tools:/usr/bin:/bin download=ok fallback=ok
reject() {
  if "$@" >"$root/log" 2>&1; then
    echo "unexpected installer success: $*" >&2
    exit 1
  fi
}

# Local installs are idempotent, not replacements, and archives stay packed.
cli=$XDG_BIN_HOME/starlight
"$installer" --from-dir "$dist"
[[ -x $cli && $("$cli" --version) == "starlight $version" ]]
cmp "$cli" "$dist/$native"
inode=$(stat -c %i "$cli")
"$installer" --from-dir "$dist"
[[ $(stat -c %i "$cli") == "$inode" ]]
for kind in configs scripts; do
  archive=starlight-$kind.tar.gz
  "$installer" --from-dir "$dist" "--$kind"
  "$installer" "--$kind" --from-dir "$dist"
  cmp "$archive" "$dist/$archive"
  [[ ! -e starlight-$kind ]]
done
reject "$installer" --configs --scripts --from-dir "$dist"
reject "$installer" --from-dir "$root/missing"
[[ ! -e requested && ! -e cloned ]]

# Reject stale installer content, missing manifest entries and bad asset bytes.
assets=(starlight-linux-{amd64,arm64} starlight-{configs,scripts}.tar.gz)
(cd "$dist" && cp -- install.sh SHA256SUMS "${assets[@]}" "$root/altered/")
chmod u+w altered/*
python3 "$generator" check altered
printf '\n# altered\n' >>altered/install.sh
reject python3 "$generator" check altered
cp -- "$installer" altered/install.sh
head -n 3 "$dist/SHA256SUMS" >altered/SHA256SUMS
reject python3 "$generator" generate altered
cp -- "$dist/SHA256SUMS" altered/SHA256SUMS
# This payload would report the expected version if executed before verification.
printf '#!/bin/sh\n: >"$HOME/unverified"\necho "starlight %s"\n' "$version" >"altered/$native"
printf damaged >>altered/starlight-configs.tar.gz
reject python3 "$generator" generate altered
(cd altered && sha256sum "${assets[@]}" >SHA256SUMS)
reject python3 "$generator" check altered
(
  cd downloads
  export XDG_BIN_HOME=$root/downloads/bin
  reject "$installer" --from-dir "$root/altered"
  reject "$installer" --configs --from-dir "$root/altered"
  [[ ! -e $root/requested && ! -e $root/cloned ]]
  export download=corrupt
  reject "$installer"
  reject "$installer" --configs
  [[ -e $root/requested && ! -e $root/unverified && ! -e $root/cloned ]]
  [[ ! -e bin/starlight && ! -e starlight-configs.tar.gz ]]
)

# A genuine, digest-matching executable must also identify the pinned version.
sed 's/^version=.*/version=v0.0.0-mismatch/' "$installer" >wrong-version.sh
XDG_BIN_HOME=$root/fresh reject bash wrong-version.sh --from-dir "$dist"
grep -Fq 'v0.0.0-mismatch' log
[[ ! -e fresh/starlight && ! -e cloned && ! -e unverified ]]

# A previous executable must survive both conflicts and any failed fallback.
printf '#!/bin/sh\necho previous\n' >previous
chmod +x previous
rm "$cli"
cp previous "$cli"
reject "$installer" --from-dir "$dist"
cmp previous "$cli"
download=write-error reject "$installer"
export download=unavailable
reject "$installer" --scripts
[[ ! -e cloned ]]
fallback=tamper reject "$installer"
grep -Fq '源码校验失败' log
[[ -e cloned && ! -e built ]]
cmp previous "$cli"
fallback=failed-build reject "$installer"
[[ -e built ]]
cmp previous "$cli"
[[ -x $cli ]]

# Success requires the actual source checksum and a verified, isolated build tree.
rm built cloned
export XDG_BIN_HOME=$root/fallback
"$installer"
[[ -e cloned && -e built && -x fallback/starlight ]]
cmp fallback/starlight "$dist/$native"
rm built cloned
export download=ok XDG_BIN_HOME=$root/remote
"$installer"
cmp remote/starlight "$dist/$native"
[[ ! -e cloned && ! -e built && ! -e unverified ]]
echo 'PASS: pinned installer, offline archives, version checks, no-clobber and verified source fallback'

# A green build is not sufficient authority to publish. No API calls here.
(
  cd "$project"
  export RELEASE_TAG=v$version ASSET_SCOPE="${assets[*]} install.sh SHA256SUMS"
  export GRAPHICAL_VM='not-run: headless regression' CHANGE_NOTES='Review test candidate' ROLLBACK_PLAN='Restore previous binary'
  review=(python3 -B -m tools.review "$dist")
  "${review[@]}" >"$root/review"
  grep -Fq "$ROLLBACK_PLAN" "$root/review"
  grep -Fq "$GRAPHICAL_VM" "$root/review"
  reject "${review[@]}" --publish
  CHANGE_NOTES=' ' reject "${review[@]}"
  ASSET_SCOPE='' reject "${review[@]}"
  ASSET_SCOPE='starlight-linux-amd64' reject "${review[@]}"
  reject python3 -B -m tools.review "$root/altered"
  RELEASE_TAG=v0.0.0-wrong reject "${review[@]}"
  ROLLBACK_PLAN='' reject "${review[@]}"
  GRAPHICAL_VM='' reject "${review[@]}"
  export GRAPHICAL_VM='passed: offline review test only'
  if [[ $version == *-* ]] || ! cmp -s "$project/install.sh" "$installer"; then
    reject "${review[@]}" --publish
  else
    "${review[@]}" --publish >"$root/approved"
    grep -Fq "$CHANGE_NOTES" "$root/approved"
    grep -Fq "$ROLLBACK_PLAN" "$root/approved"
    grep -Fq "$GRAPHICAL_VM" "$root/approved"
  fi
)
echo 'PASS: explicit artifact scope, tag, changes, rollback and independent VM gate'
