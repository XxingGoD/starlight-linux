#!/usr/bin/env python3
"""Drive the full wizard and each standalone picker in a real pseudo-terminal."""
import base64
import errno
import os
from pathlib import Path
import pty
import re
import select
import subprocess
import sys
import tempfile
import termios
import time


F1 = b'\x1bOP'
BACK_TAB = b'\x1b[Z'
PAGES = {
    # Use mixed case so the query cannot be mistaken for an item name.
    'apps': ('软件中心', 'CuRL', 'curl'),
    'config': ('个人配置', 'sTaRsHiP', 'Starship Lite'),
    'scripts': ('脚本工具', 'tiMeR', 'timer'),
}


def plain(data):
    return re.sub(rb'\x1b\[[0-?]*[ -/]*[@-~]', b'', data).decode(errors='replace')


def read_output(fd, keys=b'', *, plan=False, raw=False):
    if keys:
        os.write(fd, keys)
    deadline = time.monotonic() + 5
    data = bytearray()
    while True:
        remaining = deadline - time.monotonic()
        if remaining <= 0 or not select.select([fd], [], [], remaining)[0]:
            raise AssertionError(f'timeout after {keys!r}: {plain(data)}')
        try:
            block = os.read(fd, 65536)
        except OSError as e:
            if e.errno != errno.EIO:  # Linux reports PTY hangup as EIO.
                raise
            block = b''
        if not block:
            if plan:
                # Do not satisfy plan assertions with text from the picker.
                return plain(data.rsplit(b'\0', 1)[-1])
            raise AssertionError(f'picker exited after {keys!r}: {plain(data)}')
        data.extend(block)
        # FTXUI flushes each complete fullscreen redraw with a NUL. Ignore
        # terminal setup sequences flushed before the first visible page.
        if not plan and data.endswith(b'\0'):
            frame = data.rsplit(b'\0', 2)[-2]
            if b'\n' in frame:
                return bytes(frame) if raw else plain(frame)


def copy_selection(fd, home, colored, screen):
    def copy(key, expected):
        frame = read_output(fd, key, raw=True)
        if colored:
            assert '已复制到剪贴板' in plain(frame), plain(frame)
            value = (home / 'selection').read_bytes()
        else:
            match = re.search(rb'\x1b\]52;c;([^\x07]+)\x07', frame)
            assert match, frame
            value = base64.b64decode(match[1], validate=True)
        assert value == expected.encode(), value

    def point(token, offset):
        for y, row in enumerate(screen.replace('\r', '').split('\n'), 1):
            if token in row:
                return f'{row.index(token) + offset + 1};{y}'.encode()
        raise AssertionError(screen)

    # Drag backwards over a line break: neither ANSI nor the gutter is source.
    start = point('scan_timeout', 3)
    end = point('add_newline', 4)
    read_output(fd, b'\x1b[<0;' + start + b'M')
    read_output(fd, b'\x1b[<32;' + end + b'M')
    marked = read_output(fd, b'\x1b[<0;' + end + b'm', raw=True)
    if colored:
        assert b'48;2;150;218;254' in marked, marked
    copy(b'y', 'newline = false\nscan')
    read_output(fd, b' ')
    read_output(fd, b' j')
    copy(b'c', "# One line, no network checks, runtime probes or working-tree scan.\n"
               "format = '$directory$git_branch$jobs$cmd_duration$character'")
    read_output(fd, b'a')
    original = Path(__file__).resolve().parents[1] / 'internal/presets/assets/starship-lite.toml'
    copy(b'y', original.read_text().rstrip('\n'))
    read_output(fd, b' ')


def exercise(fd, home, command, colored):
    pages = [command] if command else list(PAGES)

    def page(keys, name, *, checked=False, editing=False):
        screen = read_output(fd, keys)
        title, query, item = PAGES[name]
        assert 'F1 帮助' in screen and '快捷键帮助' not in screen, screen
        assert f'›{title} {int(checked)}' in screen, screen
        for key, (label, _, _) in PAGES.items():
            assert (f'{label} ' in screen) == (key in pages), screen
        if editing:
            assert query + '▏' in screen, screen
        elif checked:
            assert query in screen and '▏' not in screen, screen
            assert f'> [x] {item}' in screen, screen

    for index, name in enumerate(pages):
        page(b'\t' if index else b'', name)
        _, query, _ = PAGES[name]
        page(b'/' + query.encode(), name, editing=True)
        # Select the second Starship result, not the default cursor position.
        page(b'\r' + (b'j' if name == 'config' else b'') + b' ', name, checked=True)
        help_screen = read_output(fd, F1)
        assert '快捷键帮助' in help_screen, help_screen
        assert ('切换页面' in help_screen) == (not command), help_screen
        page(F1, name, checked=True)
        if name == 'config':
            frame = read_output(fd, b'v', raw=True)
            screen = plain(frame)
            assert 'STARLIGHT' not in screen and 'F1 帮助' not in screen, screen
            assert '配置内容 · Starship Lite' in screen and '3 │ add_newline = false' in screen, screen
            assert '2 │ format = \'$directory$git_branch$jobs$cmd_duration$character\'' in screen, screen
            row = next(line for line in frame.splitlines() if b'add_newline' in line)
            colors = set(re.findall(rb'38;[25];[0-9;]+', row))
            assert (len(colors) >= 3 if colored else not colors), row
            copy_selection(fd, home, colored, screen)
            screen = read_output(fd, b'\x1b[6~')
            assert 'vimcmd_symbol' in screen and 'add_newline' not in screen, screen
            screen = read_output(fd, b'\x1b[5~')
            assert '3 │ add_newline = false' in screen, screen
            page(b'v', name, checked=True)

    if command:
        page(b'\t', command, checked=True)
        page(BACK_TAB, command, checked=True)
    else:
        page(b'\t', 'apps', checked=True)
        page(BACK_TAB, 'scripts', checked=True)
        page(BACK_TAB, 'config', checked=True)
        # An unfinished replacement search survives Tab and F1. Cancelling it
        # restores the previous query, cursor and check mark on this page.
        screen = read_output(fd, b'\x06\x15no-such-choice')
        assert '未找到结果' in screen, screen
        page(b'\t', 'scripts', checked=True)
        screen = read_output(fd, BACK_TAB)
        assert 'no-such-choice▏' in screen, screen
        screen = read_output(fd, F1)
        assert '快捷键帮助' in screen, screen
        screen = read_output(fd, b'\x1b')
        assert '快捷键帮助' not in screen and 'no-such-choice▏' in screen, screen
        page(b'\x1b', 'config', checked=True)

    plan = read_output(fd, b'\r', plan=True)
    assert '仅预览' in plan, plan
    assert bool(re.search(r'(?m)^ +[✓+] curl +', plan)) == ('apps' in pages), plan
    assert (f'{home}/cfg/starship-lite.toml' in plan) == ('config' in pages), plan
    assert (f'{home}/bin/timer' in plan) == ('scripts' in pages), plan


def run(binary, home, command, colored=False):
    # Keep catalog probes off the host PATH. Dry runs need no external commands.
    env = dict(HOME=home, PATH=home / 'bin', TERM='xterm-256color', LANG='C.UTF-8',
               NO_COLOR='1', XDG_CONFIG_HOME=home / 'cfg', XDG_BIN_HOME=home / 'bin',
               XDG_STATE_HOME=home / 'state', XDG_CACHE_HOME=home / 'cache', XDG_DATA_HOME=home / 'data')
    if colored:
        del env['NO_COLOR']
        env['COLORTERM'] = 'truecolor'
        env['WAYLAND_DISPLAY'] = 'fixture'
        helper = home / 'bin/wl-copy'
        helper.parent.mkdir()
        helper.write_text('#!/bin/sh\nexec /bin/cat >"$HOME/selection"\n')
        helper.chmod(0o700)
    args = [binary] + ([command] if command else []) + ['--dry-run']
    master, slave = pty.openpty()
    try:
        try:
            termios.tcsetwinsize(slave, (32, 110))
            proc = subprocess.Popen(args, cwd=home, env=env, stdin=slave, stdout=slave, stderr=slave,
                                    start_new_session=True)
        finally:
            os.close(slave)
        try:
            exercise(master, home, command, colored)
            status = proc.wait(timeout=2)
            assert status == 0, (args, status)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    finally:
        os.close(master)
    assert not os.path.lexists(home / 'cfg/starship-lite.toml')
    assert not os.path.lexists(home / 'bin/timer')


if __name__ == '__main__':
    binary = Path(sys.argv[1] if len(sys.argv) > 1 else 'dist/starlight-linux-amd64').resolve(strict=True)
    for command in [None, *PAGES]:
        with tempfile.TemporaryDirectory() as root:
            run(binary, Path(root), command)
    with tempfile.TemporaryDirectory() as root:
        run(binary, Path(root), 'config', colored=True)
    print('PASS: wizard, search, tabs, F1, previews, mouse and keyboard copy, dry-run plans')
