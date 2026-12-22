#!/bin/sh
# go generate ./internal/presets — regenerate only the unmodified Linux runtime
# assets. Files adapted for portability live in assets/ and are not overwritten.
set -eu
pin=81286c89a8de312a42170f692401cb76174cdc21
repo=https://github.com/XxingGoD/dotfiles.git
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
git init -q --bare "$work/repo"
git -C "$work/repo" fetch -q --depth=1 --no-tags "$repo" "$pin"
[ "$(git -C "$work/repo" rev-parse FETCH_HEAD)" = "$pin" ]

archive() {
    name=$1
    shift
    git -C "$work/repo" archive --format=zip --mtime=2026-01-01T00:00:00Z \
        "$pin:$name/.config/$name" "$@" > "$work/$name.zip"
}

# Keep the upstream license, plugin lock, snippets, tutorial and optional
# bootstrap scripts. Private workspace overrides are not part of this preset.
archive nvim LICENSE after init.lua lazy-lock.json lua scripts/install.sh \
    scripts/releases.sh scripts/bootstrap.lua snips stylua.toml tutor \
    ':(exclude)lua/user/configs/lsp-servers/ruff.lua' \
    ':(exclude)lua/user/configs/lsp-servers/basedpyright.lua' \
    ':(exclude)lua/user/python.lua' ':(exclude)**/.gitkeep'
archive yazi 'plugins/*/*.lua' 'plugins/*/LICENSE' 'flavors/*/LICENSE*' \
    'flavors/*/flavor.toml' 'flavors/*/tmtheme.xml' ':(exclude)plugins/duckdb.yazi/main.lua'
mv "$work/nvim.zip" "$work/yazi.zip" .
