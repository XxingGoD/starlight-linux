#!/usr/bin/env python3
"""Desktop selection and rollback. No user session, real package manager or bus."""
import os
from pathlib import Path
import platform
import pty
import subprocess
import sys
import tempfile
import termios

if __package__:
    from .wizard import read_output
else:
    from importlib import import_module
    read_output = import_module('wizard').read_output


binary = Path(sys.argv[1]).resolve(strict=True)
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    home, tools = root / 'home', root / 'tools'
    home.mkdir()
    tools.mkdir()
    env = dict(HOME=str(home), PATH=str(tools), TERM='xterm-256color', LANG='C.UTF-8',
               XDG_CURRENT_DESKTOP='Example', XDG_SESSION_TYPE='wayland')

    def run(*args: str, fail: bool = False) -> str:
        result = subprocess.run([binary, 'desktop', *args], env=env, text=True,
                                capture_output=True, timeout=10)
        text = result.stdout + result.stderr
        assert (result.returncode != 0) == fail, (args, text)
        return text

    def command(name: str, body: str) -> None:
        path = tools / name
        path.write_text('#!/bin/sh\nset -eu\n' + body + '\n')
        path.chmod(0o755)

    command('sudo', 'exit 87')
    command('pacman', 'test "$1" = -Si && test "$2" = niri')
    command('dnf', 'test "$1" = --cacheonly && test "$5" = niri')
    command('apt-cache', 'test "$2" = niri && echo "Candidate: 1"')
    (tools / 'env').symlink_to('/usr/bin/env')
    text = run('--list')
    assert 'Example wayland' in text and '软件源有 niri' in text, text
    for name in ['Hyprland', 'KDE Plasma', 'GNOME', 'Sway', 'XFCE', 'Cinnamon']:
        assert any(name in row and '未验证' in row for row in text.splitlines()), text
    for name in ['none', 'niri']:
        text = run(name, '--dry-run', '--with-deps')
        assert all(f'  {part}\n' in text for part in ('软件', '配置', '会话')), text
        if name == 'none':
            assert '无新增依赖' in text and 'kitty' not in text, text
        else:
            assert '待安装' in text and '阻塞项' in text, text
    if platform.freedesktop_os_release()['ID'] == 'fedora':
        args = ('niri', '--dms', '--dry-run', '--with-deps')
        missing = run(*args)
        assert 'duxlabs/dms' in missing and 'mineiro/hyprland' in missing, missing
        command('dnf', 'test "$1" = --cacheonly && case "$5" in niri|satty|dms) exit 0;; *) exit 1;; esac')
        available = run(*args)
        for pkg in ('dms', 'satty'):
            assert f'待安装 dnf {pkg}' in available, available
        assert 'copr' not in available.lower(), available
    run('none', '-y')
    run('none', '--chinese', '-y', fail=True)
    run('sway', '--experimental', fail=True)
    run('hyprland', '-y', fail=True)
    run('niri', '-y', fail=True)
    assert not list(home.iterdir())

    for keys, expected in [(b'\r', '无新增依赖'), (b'j\r', '缺少 niri'), (b'jj\rq', None)]:
        master, slave = pty.openpty()
        termios.tcsetwinsize(slave, (24, 88))
        proc = subprocess.Popen([binary, 'desktop', '--dry-run'], env=env, stdin=slave,
                                stdout=slave, stderr=slave, start_new_session=True)
        os.close(slave)
        try:
            initial = read_output(master)
            assert isinstance(initial, str)
            assert '桌面环境' in initial and '无桌面' in initial and 'Niri' in initial, initial
            output = read_output(master, keys, plan=True)
            assert isinstance(output, str)
            assert proc.wait(timeout=4) == 0, output
            assert (expected in output if expected else '仅预览' not in output), output
        finally:
            os.close(master)
            if proc.poll() is None:
                proc.kill()
                proc.wait()
    assert not list(home.iterdir())

    old = home / '.config/mimeapps.list'
    old.parent.mkdir()
    old.write_text('[Default Applications]\ntext/plain=existing.desktop\n')
    for name, launcher in [('gnome', 'gnome-session'), ('plasma', 'startplasma-wayland')]:
        command(launcher, 'exit 78')
        assert f'已安装 {launcher}' in run('--list')
        run(name, '-y', fail=True)
        args = [name, '--experimental', '-y']
        text = run(*args)
        assert '恢复配置：starlight restore ' in text, text
        script = home / '.local/bin' / f'sl-session-{name}'
        assert launcher in script.read_text()
        refused = subprocess.run([script], env=env, capture_output=True, text=True)
        assert refused.returncode == 1 and '请先注销' in refused.stderr
        assert '配置无变化' in run(*args)
        subprocess.run([binary, 'restore', '-y'], env=env, check=True)
        assert not script.exists() and 'existing.desktop' in old.read_text()
    dest = home / '.local/bin/sl-session-plasma'
    dest.write_text('personal')
    assert '拒绝覆盖' in run('plasma', '--experimental', '-y', fail=True)
    assert dest.read_text() == 'personal'
    dest.unlink()
    dest.symlink_to(old)
    assert '目标冲突' in run('plasma', '--experimental', '-y', fail=True)
    assert dest.is_symlink() and 'existing.desktop' in old.read_text()
print('PASS: inventory, no-desktop, PTY picker, gates, session coexistence, idempotence and restore')
