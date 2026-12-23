#!/usr/bin/env bash
# No host package database, elevation, network or user profile is reachable via PATH.
set -euo pipefail
sl=$(realpath "${1:-dist/starlight-linux-amd64}")
root=$(mktemp -d)
trap 'rm -rf -- "$root"' EXIT
export HOME=$root XDG_CONFIG_HOME="$root/config" XDG_STATE_HOME="$root/state"
export XDG_BIN_HOME="$root/my bin" XDG_DATA_HOME="$root/data" XDG_CACHE_HOME="$root/cache"
export DB="$root/db" FAKE="$root/fake"
mkdir "$FAKE" "$DB" "$XDG_BIN_HOME"
cd "$root"
run() { PATH=$FAKE "$sl" "$@"; }
reject() {
    if run "$@" >out 2>err; then
        echo "unexpected success: $*" >&2
        exit 1
    fi
    [[ -s err ]]
}
cat >manager <<'SH'
#!/bin/bash
set -eu
cmd=${0##*/}
last=${!#}
case $cmd in
    sudo) [[ $1 == -- ]]; shift; exec "$@" ;;
    env) exec /usr/bin/env "$@" ;;
    npm)
        [[ ! -e $DB/fail ]] || exit 73
        while [[ $1 != --prefix ]]; do shift; done
        /bin/mkdir -p "$2/bin"
        for name in codex gemini; do
            printf '#!/bin/sh\nexit 0\n' >"$2/bin/$name"
            /bin/chmod 755 "$2/bin/$name"
        done
        exit 0 ;;
    dpkg) [[ $1 == --compare-versions && $3 == lt && $2 < $4 ]]; exit ;;
    dpkg-query|rpm|pacman)
        case $1 in
            -L|-ql|-Qlq) [[ -e $DB/$last ]]; echo "$FAKE/$last"; exit ;;
            -W|-q|-Q)
                [[ -e $DB/$last ]] || exit 1
                ver=$(<"$DB/$last")
                case $cmd in
                    dpkg-query)
                        if [[ $2 == *'${Version}'* ]]; then printf 'installed\t%s' "$ver"; else printf installed; fi ;;
                    rpm) echo "$ver" ;;
                    pacman) echo "$last $ver" ;;
                esac
                exit ;;
            -Sy|-Si) exit 0 ;;
        esac ;;
esac
if [[ $cmd == apt-cache || $1 == -Qu || " $* " == *' repoquery '* ]]; then
    for name in "$@"; do
        [[ $name == lc-* ]] || continue
        ver=1.0
        if [[ -f $DB/$name.next ]]; then ver=$(<"$DB/$name.next"); fi
        case $cmd in
            apt-cache) printf '%s:\n  Candidate: %s\n' "$name" "$ver" ;;
            pacman) [[ ! -f $DB/$name.next ]] || echo "$name 1.0 -> $ver" ;;
            dnf) [[ ! -f $DB/$name.next ]] || echo "$name $ver" ;;
        esac
    done
    exit 0
fi
[[ $1 != update ]] || exit 0
if [[ $cmd == dnf && " $* " == *' list '* ]]; then exit 0; fi
op=install
case " $* " in
    *' remove '*|*' -R '*) op=remove ;;
    *' upgrade '*|*' --only-upgrade '*) op=update ;;
esac
name=${last%%=*}
name=${name%-2.0}
[[ $name == lc-* ]] || { echo "unhandled: $cmd $*" >&2; exit 90; }
if [[ $cmd == pacman && $op == install && -f $DB/$name ]]; then op=update; fi
case " $* " in
    *' -s '*|*' --print '*|*' --assumeno '*)
        echo "Transaction Summary $op $name"
        if [[ $op == remove && -e $DB/collateral ]]; then
            case $cmd in
                apt-get) echo 'Remv lc-other [1.0]' ;;
                dnf) echo 'Removing dependent packages:'; exit 1 ;;
                pacman) exit 1 ;;
            esac
        fi
        exit 0 ;;
esac
echo "$op $name" >>"$DB/changes"
[[ ! -e $DB/fail ]] || exit 73
if [[ $op == remove ]]; then
    /bin/rm -- "$DB/$name" "$FAKE/$name"
else
    ver=1.0
    if [[ $op == update ]]; then ver=$(<"$DB/$name.next"); fi
    echo "$ver" >"$DB/$name"
    printf '#!/bin/sh\nexit 0\n' >"$FAKE/$name"
    /bin/chmod 755 "$FAKE/$name"
fi
SH
chmod +x manager
for bin in env sudo dpkg dpkg-query apt-cache apt-get pacman rpm dnf npm; do
    ln -s "$root/manager" "$FAKE/$bin"
done
recipe() {
    cat >"$1.toml" <<EOF
spec = 1
id = "$1"
name = "$1"
category = "cli"
description = "本地软件生命周期测试"
homepage = "https://example.org/$1"
deps = [$2]
EOF
}
recipe lc-lib ''
recipe lc-app '"lc-lib"'
recipe lc-extra ''
recipe lc-user ''
recipe lc-os ''
recipe lc-fail ''
run plugin add ./*.toml
run info lc-app >out
grep -q '未安装' out
run history >out
grep -q '暂无' out

# Existing executables and packages are visible but must not be taken over.
printf '#!/bin/sh\nexit 0\n' >"$XDG_BIN_HOME/lc-user"
chmod +x "$XDG_BIN_HOME/lc-user"
cp "$XDG_BIN_HOME/lc-user" "$FAKE/lc-os"
echo 1.0 >"$DB/lc-os"
echo 2.0 >"$DB/lc-os.next"
run installed >out
grep -q 'lc-user.*版本未知.*用户手动安装' out
grep -q 'lc-os.*系统预装' out
run outdated >out
grep -q 'lc-os.*1.0 → 2.0' out
reject remove lc-user --yes
reject update lc-os --yes
reject remove lc-os --yes
[[ ! -e $DB/changes && -x $FAKE/lc-os && -x $XDG_BIN_HOME/lc-user ]]

# Dependency receipts, refusal on reverse dependencies and read-only previews.
run install lc-app --yes
[[ $(<"$DB/changes") == $'install lc-lib\ninstall lc-app' ]]
run info lc-app >out
grep -q 'Starlight 管理' out
grep -q '本地插件' out
grep -Fq "$FAKE/lc-app" out
run history >before
reject remove lc-lib --yes
grep -q 'lc-app 仍依赖 lc-lib' out
run remove lc-app --dry-run >out
grep -Fq "$FAKE/lc-app" out
run history >after
cmp before after
[[ -x $FAKE/lc-lib && -x $FAKE/lc-app ]]

# Removing a definition does not uninstall. Re-registering the same ID with a
# different underlying package must not transfer ownership.
run plugin remove lc-app
[[ -x $FAKE/lc-app ]]
run info lc-app >out
grep -q '定义缺失' out
reject remove lc-app --yes
printf 'package = "lc-os"\n' >>lc-app.toml
run plugin add lc-app.toml
reject remove lc-app --yes
[[ -x $FAKE/lc-os && -x $FAKE/lc-app ]]
run plugin remove lc-app
recipe lc-app '"lc-lib", "lc-extra"'
run plugin add lc-app.toml
echo 2.0 >"$DB/lc-app.next"
run outdated >out
grep -q 'lc-app.*可更新.*1.0 → 2.0' out
run update --dry-run >out
grep -q '新增依赖：lc-extra' out
[[ ! -e $DB/lc-extra && $(<"$DB/lc-app") == 1.0 ]]
run update --yes
[[ $(<"$DB/lc-app") == 2.0 && $(<"$DB/lc-os") == 1.0 && -x $FAKE/lc-extra ]]
run history >out
grep -q '更新.*lc-app.*1.0 → 2.0.*成功' out

# A solver proposing collateral removal or an unsuccessful transaction does not
# revoke ownership. Failures include the actual child exit status.
touch "$DB/collateral"
reject remove lc-app --yes
rm "$DB/collateral"
touch "$DB/fail"
reject remove lc-app --yes
reject install lc-fail --yes
rm "$DB/fail"
run history >out
grep -q '移除.*lc-app.*失败.*73' out
grep -q '安装.*lc-fail.*失败.*73' out
run remove lc-app --yes
[[ ! -e $FAKE/lc-app && -x $FAKE/lc-lib && -x $FAKE/lc-extra ]]
run history >out
grep -q '移除.*lc-app.*2.0 → 已移除.*成功' out

# A replaced native command or local link belongs to the user, even with the
# same basename. Never follow it or delete its target on update or remove.
printf '# user edit\n' >>"$FAKE/lc-lib"
reject remove lc-lib --yes
grep -q 'user edit' "$FAKE/lc-lib"
run install gemini --yes
original=$(readlink "$XDG_BIN_HOME/gemini")
printf 'user data\n' >"$original.settings"
# Replay a receipt from an older built-in pin without changing this executable
# or touching the launcher identity. A failed staging install leaves it active.
journal="$XDG_STATE_HOME/starlight/software.jsonl"
sed -i '/"id":"gemini"/s/"version":"[^"]*"/"version":"0.0.0"/' "$journal"
run update gemini --dry-run >out
grep -q 'gemini.*0.0.0 →' out
touch "$DB/fail"
reject update gemini --yes
rm "$DB/fail"
[[ $(readlink "$XDG_BIN_HOME/gemini") == "$original" && -x $original ]]
run update gemini --yes
[[ $(readlink "$XDG_BIN_HOME/gemini") != "$original" && -x $XDG_BIN_HOME/gemini ]]
run remove gemini --yes
[[ ! -L $XDG_BIN_HOME/gemini && $(<"$original.settings") == 'user data' ]]
run install codex --yes
[[ -L $XDG_BIN_HOME/codex ]]
run info codex >out
grep -q 'npm @openai/codex@' out
original=$(readlink "$XDG_BIN_HOME/codex")
ln -sfn "$XDG_BIN_HOME/lc-user" "$XDG_BIN_HOME/codex"
reject remove codex --yes
[[ -x $original && -x $XDG_BIN_HOME/lc-user && $(readlink "$XDG_BIN_HOME/codex") == "$XDG_BIN_HOME/lc-user" ]]
printf '{incomplete' >>"$journal"
reject remove lc-extra --yes
[[ -x $FAKE/lc-extra ]]
echo 'PASS: software ownership, dependency changes, updates, removals, history and user files'
