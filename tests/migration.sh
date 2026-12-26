#!/usr/bin/env bash
# Two fresh user roots; only lock already installed native software. No sudo or network.
set -euo pipefail
sl=$(realpath "${1:?pass the starlight executable}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export PATH=/usr/bin:/bin TMPDIR=$root/tmp NO_COLOR=1
mkdir tmp
machine() {
    export HOME=$root/$1
    export XDG_CONFIG_HOME=$HOME/cfg XDG_DATA_HOME=$HOME/data XDG_STATE_HOME=$HOME/state
    export XDG_CACHE_HOME=$HOME/cache XDG_BIN_HOME=$HOME/bin
    mkdir -p "$HOME"
}
reject() {
    if "$sl" "$@" </dev/null >out 2>err; then echo "unexpected success: $*" >&2; exit 1; fi
    [[ -s err ]]
}
machine source
printf 'private source preferences\n' >source/.vimrc
"$sl" export-env --packages bash --configs vim,btop --scripts timer -o env.toml --lock env.toml.lock --dry-run >out
[[ ! -e env.toml && ! -e env.toml.lock ]]
"$sl" export-env --packages bash --configs vim,btop --scripts timer -o env.toml --lock env.toml.lock -y
reject export-env --configs bash -o env.toml -y
reject export-env --configs vim -o same --lock ./same -y
[[ ! -e same && ! -e source/state && ! -e source/data ]]
python3 - <<'PY'
import os, pathlib, re, tomllib
text = pathlib.Path('env.toml.lock').read_text()
assert os.getcwd() not in text and 'private source' not in text
manifest = tomllib.loads(pathlib.Path('env.toml').read_text())
assert manifest == dict(spec=1, packages=['bash'], configs=['vim', 'btop'], scripts=['timer'], mode='link', with_deps=False)
lock = tomllib.loads(text)
assert set(lock) == {'spec', 'config_version', 'arch', 'distro', 'index_sha256', 'manifest_sha256', 'packages', 'scripts', 'configs'}
assert lock['spec'] == 1 and lock['config_version']
bash = lock['packages']['bash']
assert set(bash) == {'source', 'version', 'index', 'index_version', 'definition_sha256'}
assert bash['source'] == 'native' and bash['index_version'] and bash['version']
for value in (lock['index_sha256'], lock['manifest_sha256'], bash['definition_sha256'],
              lock['scripts']['timer'], lock['configs']['vim'], lock['configs']['btop']):
    assert re.fullmatch('[0-9a-f]{64}', value)
for field in ('version', 'index_version', 'config_version', 'index_sha256', 'definition_sha256',
              'manifest_sha256', 'distro', 'arch', 'source', 'vim', 'timer'):
    changed, count = re.subn('^' + field + ' = .*$', field + ' = "changed"', text, flags=re.M)
    assert count == 1, field
    pathlib.Path('bad-' + field).write_text(changed)
PY
machine target
# Keep a hand-written v1 fixture independent of the current exporter. Do not
# silently downgrade an unknown version to the unversioned legacy format.
printf 'spec=1\nconfigs=["vim"]\n' >v1.toml
"$sl" apply v1.toml --dry-run
"$sl" import-env v1.toml --dry-run
for spec in 0 2 1.0 true '"1"'; do
    printf 'spec=%s\nconfigs=["vim"]\n' "$spec" >invalid.toml
    reject import-env invalid.toml -y
    reject apply invalid.toml -y
    sed "s/^spec = .*/spec = $spec/" env.toml.lock >invalid.lock
    reject import-env env.toml --lock invalid.lock -y
done
sed '/^spec = /d' env.toml.lock >invalid.lock
reject import-env env.toml --lock invalid.lock -y
for field in 'bootstrap=true' 'dotfiles=[]' 'with_deps=1' 'mode="other"' 'configs=["vim","vim"]'; do
    printf 'spec=1\npackages=["bash"]\n%s\n' "$field" >invalid.toml
    reject import-env invalid.toml -y
    reject apply invalid.toml -y
done
"$sl" import-env env.toml --locked --dry-run >out
grep -Fq '已有 (1)' out
grep -Fq '待安装 / 部署 (3)' out
reject import-env env.toml --locked
for bad in bad-*; do
    reject import-env env.toml --lock "$bad" -y
    case $bad in
        bad-index_version|bad-version|bad-definition_sha256) grep -Fq "bash 的 ${bad#bad-} 不匹配" err ;;
    esac
done
sed 's/link/copy/' env.toml >changed.toml
reject import-env changed.toml --lock env.toml.lock -y
ln -s env.toml.lock link.lock
reject import-env env.toml --lock link.lock -y
for field in 'bootstrap=true' 'dotfiles=[]' 'scripts=["../bin"]' 'packages=["bash","bash"]'; do
    printf 'configs=["vim"]\n%s\n' "$field" >invalid.toml
    reject import-env invalid.toml -y
done
[[ -z $(ls -A target) ]]
"$sl" import-env env.toml --locked -y
[[ -L target/.vimrc && -L target/cfg/btop && -L target/bin/timer && -x target/bin/timer ]]
[[ $(<source/.vimrc) == 'private source preferences' && $(<target/.vimrc) != 'private source preferences' ]]
first=$("$sl" backups)
[[ -n $first && ! -e target/state/starlight/software.jsonl ]]
find target -printf '%i %T@ %p %l\n' | sort >before
"$sl" import-env env.toml --locked -y >out
grep -Fq '已满足清单' out
find target -printf '%i %T@ %p %l\n' | sort >after
diff before after
"$sl" restore latest -y
[[ ! -e target/.vimrc && ! -e target/cfg/btop && ! -e target/bin/timer ]]

machine conflict
printf 'mine\n' >conflict/.vimrc
chmod 640 conflict/.vimrc
printf 'packages=["bash","unknown-fixture"]\nconfigs=["vim","satty"]\n' >mixed.toml
"$sl" import-env mixed.toml --dry-run >out
for group in 已有 '待安装 / 部署' 冲突 不支持; do grep -Fq "$group (1)" out; done
reject import-env mixed.toml --backup-conflicts -y
reject import-env env.toml --locked -y
[[ ! -e conflict/state && ! -e conflict/cfg && $(<conflict/.vimrc) == mine ]]
"$sl" import-env env.toml --locked --backup-conflicts -y
"$sl" restore latest -y
[[ $(<conflict/.vimrc) == mine && $(stat -c %a conflict/.vimrc) == 640 ]]
"$sl" export-env --configs satty --mode copy -o copy.toml --lock copy.lock -y
"$sl" import-env copy.toml --lock copy.lock -y
[[ -f conflict/cfg/satty/config.toml && ! -L conflict/cfg/satty/config.toml ]]
"$sl" import-env copy.toml -y >out
grep -Fq '已满足清单' out
mkdir -p conflict/bin
printf '#!/bin/sh\ntouch "%s/executed"\n' "$HOME" >conflict/bin/bash
chmod +x conflict/bin/bash
reject import-env env.toml --locked --dry-run
reject export-env --packages bash -o shadow --lock shadow.lock -y
[[ ! -e conflict/executed && ! -e shadow && ! -e shadow.lock ]]
echo 'PASS: clean migration, strict software/resource locks, no-op replay, conflict protection and recovery'
