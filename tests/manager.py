#!/usr/bin/env python3
"""Real PTY manager checks. Only temporary commands and an offline package fixture are on PATH."""
from contextlib import contextmanager
import os
from pathlib import Path
import pty
import re
import signal
import subprocess
import sys
import tempfile
import termios
import time
import tomllib

if __package__:
    from . import wizard
else:
    from importlib import import_module
    wizard = import_module('wizard')

F1 = wizard.F1

binary = Path(sys.argv[1]).resolve(strict=True)
F2, F3, ESC = b'\x1bOQ', b'\x1bOR', b'\x1b'


def environment(root: Path):
    return dict(HOME=str(root), PATH=str(root / 'tools'), XDG_BIN_HOME=str(root / 'bin'),
                XDG_CONFIG_HOME=str(root / 'cfg'), XDG_STATE_HOME=str(root / 'state'),
                XDG_DATA_HOME=str(root / 'data'), LANG='C.UTF-8', TERM='xterm-256color')


def cli(root: Path, *args: str, fail: bool = False, **extra: str) -> str:
    p = subprocess.run([binary, *args], cwd=root, env=environment(root) | extra, capture_output=True,
                       text=True, timeout=8)
    assert bool(p.returncode) == fail, (args, p.stdout, p.stderr)
    return p.stdout + p.stderr


@contextmanager
def session(root: Path, *args: str, **extra: str):
    master, slave = pty.openpty()
    termios.tcsetwinsize(slave, (32, 112))
    proc = subprocess.Popen([binary, *args], cwd=root, env=environment(root) | extra,
                            stdin=slave, stdout=slave, stderr=slave, start_new_session=True)
    os.close(slave)

    def frame(keys: bytes = b'', *expected: str, raw: bool = False, wait: bool = False) -> str:
        deadline = time.monotonic() + 6
        while True:
            data = wizard.read_output(master, keys, raw=True)
            assert isinstance(data, bytes)
            text = wizard.plain(data).replace('\r', '')
            if all(s in text for s in expected):
                return data.decode() if raw else text
            assert wait and time.monotonic() < deadline, (keys, expected, text.splitlines())
            keys = b''

    def resize(rows: int, cols: int) -> str:
        termios.tcsetwinsize(master, (rows, cols))
        proc.send_signal(signal.SIGWINCH)
        return frame()

    try:
        yield frame, resize
        wizard.read_output(master, b'q', plan=True)
        assert proc.wait(timeout=4) == 0
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        os.close(master)


def fixture(root: Path):
    for directory in ['tools', 'bin', 'cfg/starlight/packages.d']:
        (root / directory).mkdir(parents=True)
    (root / 'cfg/starlight/ui.toml').write_text('accent = "#f38d52"\nsuccess = "#55ffbb"\nhighlight = "#163047"\n')
    for name in ['ui-present', 'ui-missing']:
        description = '中英混排 ABCDEFGHIJKLMNOPQRSTUVWXYZ 终端窗口文字宽度测试 last-word'
        (root / f'cfg/starlight/packages.d/{name}.toml').write_text(f'''spec = 1
id = "{name}"
name = "{name}"
category = "cli"
description = "{description}"
homepage = "https://example.org/{name}"
''')
    manager = root / 'tools/manager'
    manager.write_text('''#!/bin/bash
set -eu
case ${0##*/} in
    sudo) [[ $1 == -n && $2 == -- ]]; shift 2; exec "$@" ;;
    dpkg-query|rpm)
        [[ -f "$HOME/bin/${!#}" ]]
        case $1 in
            -L|-ql) echo "$HOME/bin/${!#}" ;;
            -W) printf 'installed\\t1\\n' ;;
            -q) echo 1 ;;
        esac
        exit ;;
    apt-cache) printf 'ui-present:\\n  Installed: 1\\n  Candidate: 2\\n'; exit ;;
    dpkg) [[ $1 == --compare-versions && $2 == 1 && $3 == lt && $4 == 2 ]]; exit ;;
    dnf|apt-get)
        if [[ " $* " == *' repoquery '* ]]; then echo 'ui-present 2'; exit; fi
        [[ $1 != update ]] || exit 0
        [[ $1 == install ]] ;;
    pacman) case $1 in
        -Qu) echo 'ui-present 1 -> 2'; exit ;;
        -Qlq) echo "$HOME/bin/${!#}"; exit ;;
        -Q) [[ -f "$HOME/bin/${!#}" ]]; echo "${!#} 1"; exit ;;
        -Sy|-Si) exit ;;
        -S) ;;
        *) exit 1;;
    esac ;;
    *) exit 1 ;;
esac
[[ ${!#} == ui-missing ]]
[[ ! -t 0 && ! -t 1 && ! -t 2 ]]
echo 'WAITING' >"$HOME/started"
read -r response <"$HOME/gate"
[[ $response == proceed ]]
printf '#!/bin/sh\\nexit 0\\n' >"$HOME/bin/ui-missing"
/bin/chmod +x "$HOME/bin/ui-missing"
''')
    manager.chmod(0o755)
    for command in ['sudo', 'pacman', 'apt-get', 'apt-cache', 'dpkg', 'dpkg-query', 'rpm', 'dnf']:
        (root / f'tools/{command}').symlink_to(manager)
    (root / 'bin/ui-present').write_text('#!/bin/sh\nexit 0\n')
    (root / 'bin/ui-present').chmod(0o755)
    os.mkfifo(root / 'gate')


def navigation(root: Path):
    with session(root, '--dry-run', COLORTERM='truecolor') as (frame, resize):
        initial = frame(b'', 'F2 管理', 'F3 全局', raw=True)
        assert '38;2;243;141;82' in initial and '48;2;22;48;71' in initial, initial
        assert '38;2;85;255;187' in frame(b' ', raw=True)
        frame(b' ', '> [ ]')
        frame(F2, '管理中心', '软件中心', '个人配置', '脚本工具', '桌面', '开发环境', '主题', '插件', '任务', '诊断', '备份', '设置')
        frame(b'jjjjj\r', '琥珀', '[x] 自定义')
        frame(b'j\r', '[x] 琥珀')
        frame(ESC, '管理中心')
        frame(ESC, 'F1 帮助')
        frame(b'c', '展开分类')
        frame(b'c', '全部软件')
        frame(b'/ui-\r', 'ui-missing', 'ui-present')
        frame(b'i', '已安装', '> [ ] ui-present')
        assert 'ui-present' not in frame(b's', '内置', '未找到结果')
        frame(b's', '本地插件', '已安装', 'ui-present')
        frame(b'i', '未安装', 'ui-missing')
        frame(b'i', '可更新', 'ui-present')
        screen = frame(b'x/ui-\r', 'ui-missing', 'ui-present')
        y = next(i for i, row in enumerate(screen.splitlines(), 1) if '[ ] ui-present' in row)
        frame(f'\x1b[<35;23;{y}M'.encode(), '> [ ] ui-present')
        frame(f'\x1b[<64;23;{y}M'.encode(), '> [ ] ui-missing')
        frame(b' ', '> [x] ui-missing')
        narrow = resize(14, 36)
        assert 'ui-' in narrow and '> [x] ui-missing' in narrow, narrow
        detail = frame(b'd', '项目详情', '中英混排', 'last-word', '本地插件')
        assert '\ufffd' not in detail and 'ABCDEFGHIJKLMNOPQRSTUVWXYZ' in detail, detail
        frame(b'd', 'ui-missing')
        wide = resize(37, 135)
        assert 'ui-' in wide and '> [x] ui-missing' in wide, wide
        frame(F3 + b'timer', '全局搜索', '脚本 · timer')
        frame(b'\r', '›脚本工具', '> [ ] timer')
        frame(b'\t', 'ui-', '> [x] ui-missing')
        frame(F3 + b'no-such-software', '未找到结果')
        frame(ESC, 'ui-missing')
        frame(b'fb', '仅预览', wait=True)
        frame(b'y', '仅预览')
        frame(ESC, 'ui-missing')
        frame(b'L', 'F1 Help', 'Software')
        frame(F1, 'Keyboard shortcuts', 'Global search', 'Switch language')
        frame(F1, 'F1 Help')
        # Drive the other management entries through their actual CLI output.
        frame(F2 + b'jjj\r\r', 'KDE Plasma', 'GNOME', wait=True)
        frame(ESC, 'Desktop')
        frame(F2 + b'jjjj\r\r', 'cmake', wait=True)
        frame(b'\x1b[F', 'Preview only', wait=True)
        frame(ESC, 'Development')
        frame(F2 + b'jjjjjj\r\r', 'ui-present', 'ui-missing', wait=True)
        frame(ESC, 'Plugins')
        frame(F2 + b'jjjjjjjj\r\r', 'PATH', wait=True)
        frame(ESC, 'Diagnostics')
        frame(F2 + b'jjjjjjjjj\r\r', 'No recoverable', wait=True)
        frame(ESC, 'Backups')
        frame(F2 + b'\x1b[F\rj\r', str(root / 'state'), wait=True)
        frame(ESC, 'Settings')
        frame(ESC, 'Management center')
        frame(ESC, 'Software')
    assert not (root / 'state').exists() and not (root / 'started').exists()
    for settings in [dict(NO_COLOR='', COLORTERM='truecolor'), dict(TERM='linux')]:
        with session(root, '--dry-run', **settings) as (frame, _):
            screen = frame(b'', 'F1 帮助', '> [ ]', raw=True)
            assert not re.search(r'(?:38|48);[25];', screen), screen
            if 'NO_COLOR' in settings:
                assert not re.search(r'\x1b\[(?:\d+;)*(?:3[0-7]|4[0-7]|9[0-7])m', screen), screen
            else:
                assert re.search(r'\x1b\[(?:\d+;)*(?:3[0-7]|9[0-7])m', screen), screen
    print('PASS: wide/narrow, resize, keyboard, hover, wheel, details, global search, filters, color modes, dry-run')


def persist(root: Path):
    with session(root, NO_COLOR='1') as (frame, _):
        frame()
        frame(b'F', '收藏夹', '未找到结果')
        frame(ESC, '软件中心')
        frame(b'/ui-missing\r f', '> [x] ui-missing', '*')
        frame(b'L', 'F1 Help')
    with session(root, NO_COLOR='1') as (frame, _):
        frame(b'', 'F1 Help')
        frame(b'F', 'Favorites', 'ui-missing')
        frame(b'f', 'No results')
        frame(ESC, 'Software')
        frame(b'r', 'Recent', 'ui-missing')
        frame(b'\r', '> [ ] ui-missing')
    assert 'Terminal manager' in cli(root, '--help')
    assert '查看帮助' in cli(root, '--lang', 'zh', '--help')
    assert 'Unknown software' in cli(root, 'install', 'ui-invalid', '--dry-run', fail=True)
    assert '仅预览' in cli(root, 'plan', 'ui-present', '--lang=zh')
    assert 'Preview only' in cli(root, 'setup', 'ui-missing', '--dry-run')
    assert 'non-interactive' in cli(root, 'setup', 'ui-missing', fail=True)
    for language, prompt, canceled in [('en', 'Proceed with these changes?', 'Canceled.'),
                                       ('zh', '执行上述操作？', '已取消。')]:
        master, slave = pty.openpty()
        try:
            with subprocess.Popen([binary, '--lang', language, 'setup', 'ui-missing'], cwd=root,
                                  env=environment(root), stdin=slave, stdout=slave, stderr=slave) as child:
                os.close(slave)
                output = wizard.read_output(master, b'n\n', plan=True)
                assert isinstance(output, str) and prompt in output and canceled in output, output
                assert child.wait(timeout=3) == 0 and not (root / 'started').exists()
        finally:
            os.close(master)
    assert 'expects zh or en' in cli(root, '--lang', 'zz', fail=True, STARLIGHT_LANG='en')
    state = root / 'state/starlight/ui.toml'
    assert tomllib.loads(state.read_text())['recent'] == ['apps:ui-missing']
    print('PASS: favorites, recent, language persistence, help, errors and CLI overrides')


def background(root: Path):
    with session(root, NO_COLOR='1') as (frame, _):
        frame()
        frame(b'/ui-missing\r b', 'Confirm background job', 'ui-missing', wait=True)
        frame(ESC, 'Software')
        assert not (root / 'started').exists()
        frame(b'b', 'Confirm background job', wait=True)
        frame(b'y', '[Running]', wait=True)
        frame(b'\t', '›Configurations', '[Running]', wait=True)
        frame(b'tj\r', 'Running', 'task.log', wait=True)
        frame(ESC, 'Task history', wait=True)
        frame(ESC, 'Management center', wait=True)
        frame(ESC, '›Configurations', wait=True)
        assert (root / 'started').read_text().strip() == 'WAITING'
        assert not (root / 'bin/ui-missing').exists()
        fd = os.open(root / 'gate', os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, b'proceed\n')
        os.close(fd)
        frame(b'', '[Done]', wait=True)
        frame(b'\t\t', '> [x] ui-missing', 'Installed', wait=True)
    assert (root / 'bin/ui-missing').is_file()
    assert 'Completed' in cli(root, 'task', 'list')
    log = cli(root, 'task', 'log')
    assert 'Installing' in log and '[1/1]' in log and 'Completed' in log, log
    assert '完成' in cli(root, '--lang', 'zh', 'task', 'list')
    with session(root, NO_COLOR='1') as (frame, _):
        frame()
        frame(b'tj\r', 'Completed', 'task.log', wait=True)
        frame(ESC, 'Task history')
        frame(b'j\r', 'ui-missing', wait=True)
        frame(ESC, 'Tasks')
        frame(ESC, 'Management center')
        frame(ESC, 'Software')
    print('PASS: reviewed background install, switching pages during a blocked transaction, history and logs across restarts')


def unsafe_state(root: Path):
    file = root / 'state/starlight/ui.toml'
    original = file.read_bytes()
    file.unlink()
    private = root / 'private'
    private.write_bytes(original)
    file.symlink_to(private)
    with session(root, '--lang', 'en') as (frame, _):
        frame()
        frame(b'f', 'Action failed', 'refusing to overwrite')
        frame(ESC, 'Software')
    assert file.is_symlink() and private.read_bytes() == original
    file.unlink()
    file.write_text('invalid = [')
    with session(root, '--lang', 'en') as (frame, _):
        frame()
        frame(b'L', 'Action failed', 'refusing to overwrite')
        frame(ESC, 'Software')
    assert file.read_text() == 'invalid = ['
    print('PASS: malformed preferences and symlinked state are not overwritten')


with tempfile.TemporaryDirectory() as directory:
    root = Path(directory)
    fixture(root)
    navigation(root)
    persist(root)
    background(root)
    unsafe_state(root)
