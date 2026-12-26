#!/usr/bin/env bash
# 只执行隔离环境中的桌面命令替身，不访问宿主显示、会话、软件源或个人目录。
set -euo pipefail
sl=$(realpath "${1:?需要开发版可执行文件}")
root=$(mktemp -d)
trap 'wait; rm -rf -- "$root"' EXIT
cd "$root"
mkdir -m 700 tools run home
ln -s /usr/bin/python3 tools/python3
cat >tools/fixture <<'PY'
#!/usr/bin/env -S python3 -I
from pathlib import Path
import os, signal, sys

cmd = Path(sys.argv[0]).name
args = sys.argv[1:]
if cmd == 'fuzzel':
    lines = sys.stdin.read()
    message = args[args.index('--mesg') + 1] if '--mesg' in args else ''
    Path('menu').write_text(message + lines)
    if os.getenv('CANCEL'):
        sys.exit(2)
    print(os.getenv('CONFIRM', '0') if '确认录屏  ' in args else os.getenv('CHOICE', '0'))
elif cmd == 'niri':
    if args[:2] == ['msg', 'action']:
        assert args[3:] == ['--stdout'] + ([] if args[2] == 'screenshot' else ['--write-to-disk', 'false'])
        sys.stdout.write(args[2])
elif cmd == 'hyprctl':
    print('{"at":[-50,12],"size":[640,400]}')
elif cmd == 'grim':
    assert args == ['-g', '-50,12 640x400', '-']
    sys.stdout.write('hypr-window')
elif cmd == 'satty':
    if os.getenv('CANCEL'):
        sys.exit(0)
    assert args[args.index('--actions-on-enter') + 1] == 'save-to-file,exit'
    sys.stdout.buffer.write(b'\x89PNG\r\n\x1a\nannotated:' + sys.stdin.buffer.read())
elif cmd == 'wl-copy':
    if os.getenv('FAIL_COPY'):
        sys.exit(7)
    Path('clipboard').write_bytes(sys.stdin.buffer.read())
elif cmd == 'slurp':
    print('DP-2' if '-o' in args else '-100,5 600x300')
elif cmd == 'wf-recorder':
    target = Path(args[args.index('-f') + 1])
    assert str(target) in Path('menu').read_text() and not target.exists()
    assert args[:2] == ['-g', '-100,5 600x300']
    signal.signal(signal.SIGINT, lambda *_: sys.exit(0))
    signal.alarm(5)
    target.write_text('fixture recording')
    Path('ready').write_text('started\n')
    signal.pause()
elif cmd in ('awww', 'dms', 'sl-theme'):
    if args == ['query']:
        sys.exit(0)
    Path('wall').write_text('\n'.join([cmd, *args]))
    if os.getenv('FAIL_THEME'):
        sys.exit(9)
PY
chmod +x tools/fixture
for cmd in niri kitty satty wl-copy wl-paste fuzzel notify-send wf-recorder slurp wpctl brightnessctl thunar hyprctl grim; do
    ln -s fixture "tools/$cmd"
done
isolated=(env -i PATH="$root/tools" HOME="$root/home" TMPDIR="$root" XDG_RUNTIME_DIR="$root/run"
          XDG_CONFIG_HOME="$root/config" XDG_STATE_HOME="$root/state" XDG_DATA_HOME="$root/data" XDG_BIN_HOME="$root/bin")
action=$root/bin/sl-action
run() { "${isolated[@]}" "$@"; }
reject() { if run "$@" >out 2>err; then echo "意外成功：$*" >&2; exit 1; fi; [[ -s err ]]; }
run "$sl" desktop niri -y
run "$action" help "$root/config/starlight/niri-keys.txt"
grep -q 'Mod+Shift+4 .*移动窗口' menu
grep -q 'Print .*区域截图' menu
if grep -Eq 'BgPicker|Orbit|控制中心' menu; then exit 1; fi
[[ -z $(cut -d' ' -f1 menu | sort | uniq -d) ]]

# 三种原生截图、标注后的剪贴板和磁盘内容应一致；连续操作及取消均不覆盖旧文件。
shots=home/Pictures/Screenshots
mkdir -p "$shots"
printf keep >"$shots/old.png"
for scope in region window screen; do
    expected=screenshot
    if [[ $scope != region ]]; then expected+=-$scope; fi
    run "$action" shot niri "$scope"
    [[ $(tail -n1 clipboard) == "annotated:$expected" ]]
    cmp clipboard "$(grep -alFx "annotated:$expected" "$shots"/*.png)"
done
run "$action" shot hyprland window
[[ $(tail -n1 clipboard) == annotated:hypr-window ]]
run CANCEL=1 "$action" shot niri screen
files=("$shots"/*.png)
[[ ${#files[@]} == 5 && $(<clipboard) == *annotated:hypr-window && $(<"$shots/old.png") == keep ]]
reject FAIL_COPY=1 "$action" shot niri screen
files=("$shots"/*.png)
[[ ${#files[@]} == 6 && $(<clipboard) == *annotated:hypr-window ]]

# 取消、缺少可选组件、文件名中的 shell 字符及动态主题失败不能触发其他后端。
images=$root/home/Pictures/Wallpapers
mkdir "$images"
image="$images/a \$(touch bad); quote\".PNG"
printf image >"$image"
reject "$action" wallpaper random awww
grep -q awww err
ln -s fixture tools/awww
ln -s fixture tools/dms
ln -s ../tools/fixture bin/sl-theme
run CANCEL=1 "$action" wallpaper choose dms
[[ ! -e wall ]]
run "$action" wallpaper choose dms
[[ $(<wall) == $'dms\nipc\ncall\nwallpaper\nset\n'"$image" ]]
run "$action" wallpaper random awww
[[ $(<wall) == $'awww\nimg\n'"$image" ]]
reject FAIL_THEME=1 "$action" wallpaper random theme
[[ $(<wall) == $'sl-theme\n'"$image" && ! -e bad ]]

# 拒绝伪造的停止通道、非私有目录、重复启动。只向本任务的录制子进程发送停止信号。
printf keep >unrelated
ln -s "$root/unrelated" run/starlight-record.stop
reject "$action" record stop
reject "$action" record region
[[ $(<unrelated) == keep ]]
rm run/starlight-record.stop
chmod 755 run
reject "$action" record region
chmod 700 run
run CHOICE=1 CONFIRM=1 "$action" record menu
grep -q 'DP-2' menu
[[ ! -e home/Videos ]]
mkfifo ready
exec 3<>ready
run "$action" record region &
recording=$!
read -rt 3 -u 3 state
[[ $state == started ]]
reject "$action" record screen
run CHOICE=2 "$action" record menu
wait "$recording"
reject "$action" record stop
videos=(home/Videos/*/*.mp4)
[[ ${#videos[@]} == 1 && $(<"${videos[0]}") == 'fixture recording' ]]
echo 'PASS: isolated desktop actions'
