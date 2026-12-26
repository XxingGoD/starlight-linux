#!/usr/bin/env bash
# Read-only discovery and portable manifests in an isolated user environment.
set -euo pipefail
sl=$(realpath "${1:?pass the starlight executable}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
cd "$root"
export HOME=$root XDG_CONFIG_HOME=$root/cfg XDG_DATA_HOME=$root/data XDG_STATE_HOME=$root/state
export XDG_CACHE_HOME=$root/cache XDG_BIN_HOME=$root/bin XDG_CURRENT_DESKTOP=FixtureSession
export PATH=$root/bin:/usr/bin:/bin
mkdir -p bin cfg/{fish,systemd/user,starlight/packages.d} data/{themes/FixtureTheme,fonts/sub} .ssh
printf 'private-value\n' >cfg/fish/config.fish
printf 'private-value\n' >.ssh/id_ed25519
printf 'private-value\n' >.bash_history
printf 'private-value\n' >.git-credentials
touch cfg/systemd/user/fixture.service data/fonts/sub/Fixture.ttf
ln -s missing .vimrc
mkdir .zshrc
cat >cfg/starlight/packages.d/fixture-app.toml <<'EOF'
spec = 1
id = "fixture-app"
category = "fixture-group"
name = "Inventory Fixture"
description = "Test application"
homepage = "https://example.org/fixture"
binary = "fixture-command"
EOF
for cmd in fixture-command nvim docker pacman dpkg-query rpm systemctl timer private-command; do
    printf '#!/bin/sh\ntouch "$HOME/executed"\nexit 1\n' >"bin/$cmd"
    chmod +x "bin/$cmd"
done
printf 'private-value\n' >bin/video2gif
reject() { if "$sl" export-env "$@" >out 2>&1; then echo "unexpected success: $*" >&2; exit 1; fi; }
"$sl" scan >report
for word in PATH 系统软件 用户命令 开发工具链 Shell 编辑器 桌面 用户级服务 个人脚本 字体 主题 缺失 无法识别 \
            fixture-app fixture-command fixture.service FixtureTheme Fixture.ttf FixtureSession; do
    grep -Fq "$word" report
done
grep -Eq '无法识别 +vim$' report
if grep -q private-value report; then exit 1; fi
"$sl" export-env >default.toml
"$sl" export-env --category fixture-group >category.toml
"$sl" export-env --category configs,scripts >resources.toml
"$sl" export-env --category packages >packages.toml
"$sl" export-env --category shell --scripts video2gif >mixed.toml
"$sl" export-env --profile minimal --packages git --configs bash,vim --scripts video2gif >explicit.toml
"$sl" export-env --configs bash --dry-run -o preview.toml >preview
[[ ! -e preview.toml ]]
grep -q bash preview
reject --configs bash -o unconfirmed.toml </dev/null
[[ ! -e unconfirmed.toml ]]
"$sl" export-env --configs bash -o saved.toml -y
reject --packages unknown-fixture-id
reject --configs timer
reject --scripts fish
reject --category shell,not-a-category
python3 - <<'PY'
import pathlib, tomllib

def read(name):
    text = pathlib.Path(name + '.toml').read_text()
    for private in (str(pathlib.Path.home()), 'private-', 'fixture-command', 'fixture.service', 'Fixture.ttf',
                    'FixtureTheme', 'id_ed25519', 'history', 'credentials', 'FixtureSession'):
        assert private not in text, (name, private)
    table = tomllib.loads(text)
    assert 'dotfiles' not in table
    return tuple(table.get(key, []) for key in ('packages', 'configs', 'scripts'))

packages, configs, scripts = read('default')
assert {'fixture-app', 'neovim'} <= set(packages)
assert configs == ['fish'] and scripts == ['timer']
assert read('category') == (['fixture-app'], [], [])
assert read('resources') == ([], configs, scripts)
assert read('packages') == (packages, [], [])
assert read('mixed')[1:] == (['fish'], ['video2gif'])
packages, configs, scripts = read('explicit')
assert sorted(packages) == sorted(['git', 'curl', 'unzip', 'jq', 'rg', 'fd', 'fzf'])
assert configs == ['bash', 'vim'] and scripts == ['video2gif']
assert read('saved') == ([], ['bash'], [])
PY
[[ ! -e executed && ! -e state && ! -e data/starlight && -L .vimrc ]]
[[ $(<cfg/fish/config.fish) == private-value ]]
echo 'PASS: read-only inventory, portable selections and export review'
