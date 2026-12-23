#!/usr/bin/python3
"""Isolated scheduler tests: only fixture executables are visible on PATH."""
import fcntl
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile


def fixture(root: Path, command: str, args: list[str]) -> int:
    if command == 'sudo':
        assert args[0] == '--'
        os.execvp(args[1], args[1:])
    if command == 'curl':
        path = Path(args[args.index('-o') + 1])
        name = path.name
        with (root / 'transfers').open('a') as stream:
            def event(kind: str) -> None:
                fcntl.flock(stream, fcntl.LOCK_EX)
                print(kind, name, file=stream, flush=True)
                fcntl.flock(stream, fcntl.LOCK_UN)
            event('begin')
            if name != 'mcpp':
                Path(args[args.index('-D') + 1]).write_bytes(b'HTTP/2 302\r\nContent-Length: 0\r\n\r\n'
                                                            b'HTTP/2 200\r\ncontent-length: 12\r\n\r\n')
            path.write_bytes(b'invalid data')
            # The first two downloads must overlap. Neither can finish alone.
            if name == 'xlings':
                with (root / 'gate').open('w') as gate:
                    gate.write('ready')
            if name == 'mcpp':
                assert (root / 'gate').read_text() == 'ready'
            event('end')
        return 22 if name == 'clice' else 0
    if command in ('pacman', 'apt-get', 'dnf'):
        if args[0] in ('-Sy', 'update'):
            return 0
        if args[0] not in ('-S', 'install'):
            return 1
        name = args[-1]
        assert name.startswith('job-'), args
        with (root / 'transactions').open('a') as log:
            fcntl.flock(log, fcntl.LOCK_EX | fcntl.LOCK_NB)
            print(name, file=log, flush=True)
            if os.getenv('BLOCK') == name:
                print('READY', name, flush=True)
                if input() != 'commit':
                    return 17
            if os.getenv('FAIL') == name:
                return 17
            path = root / 'bin' / name
            path.write_text('#!/bin/sh\nexit 0\n')
            path.chmod(0o755)
        return 0
    return 1


def run_case(sl: Path, root: Path, action: str) -> None:
    tools = root / 'tools'
    tools.mkdir()
    (root / 'bin').mkdir()
    for tool in ('sudo', 'pacman', 'apt-get', 'dnf', 'curl'):
        (tools / tool).symlink_to(Path(__file__).resolve())
    for tool in ('sha256sum', 'sha512sum'):
        (tools / tool).symlink_to('/usr/bin/' + tool)
    env = dict(HOME=root, XDG_CONFIG_HOME=root / 'cfg', XDG_DATA_HOME=root / 'data',
               XDG_STATE_HOME=root / 'state', XDG_BIN_HOME=root / 'bin', PATH=tools, NO_COLOR='1')

    def run(*args: str, fail: bool = False, **extra: str) -> str:
        proc = subprocess.run([sl, *args], env=env | extra, text=True, capture_output=True, timeout=10)
        result = proc.stdout + proc.stderr
        assert (proc.returncode != 0) == fail, (args, result)
        return result

    if action == 'download':
        os.mkfifo(root / 'gate')
        for arg, value in [('--jobs', '0'), ('--jobs', '9'), ('--retries', '4'), ('--retries', '-1')]:
            run('install', 'xlings', arg, value, '-y', fail=True)
        assert not (root / 'state').exists()
        text = run('install', 'xlings', 'mcpp', 'clice', '--jobs', '2', '--retries', '1', '-y', fail=True)
        assert '摘要校验失败' in text and 'curl 下载失败：22' in text, text
        events = (root / 'transfers').read_text().splitlines()
        count = peak = 0
        for line in events:
            count += 1 if line.startswith('begin') else -1
            peak = max(peak, count)
        assert count == 0 and peak == 2 and events.count('begin clice') == 2, events
        log = run('task', 'log')
        assert '失败摘要' in log and '校验 SHA256' in log and '下载重试 1/1' in log, log
        for name in ('xlings', 'mcpp'):
            line = next(row for row in log.splitlines() if f'{name} · 下载 12 B' in row)
            assert 'B/s' in line and ('剩余' in line) == (name == 'xlings'), line
            assert ('%' in line) == (name == 'xlings'), line
        assert not (root / 'transactions').exists()
        return

    plugins = root / 'cfg/starlight/packages.d'
    plugins.mkdir(parents=True)
    for name, deps in [('job-first', []), ('job-next', ['job-first']), ('job-last', [])]:
        (plugins / f'{name}.toml').write_text(f'''spec = 1
id = "{name}"
name = "{name}"
description = "task fixture"
homepage = "https://example.org/{name}"
deps = {deps!r}
''')
    transactions = root / 'transactions'
    cmd = ['setup', 'job-next', 'job-last', '--configs', 'starship-lite', '-y']
    if action == 'retry':
        text = run(*cmd, FAIL='job-first', fail=True)
        assert '失败摘要' in text and '依赖失败' in text, text
        assert transactions.read_text().splitlines() == ['job-first', 'job-last']
        assert not (root / 'cfg/starship-lite.toml').exists()
        run('task', 'retry', '-y')
        assert transactions.read_text().splitlines() == ['job-first', 'job-last', 'job-first', 'job-next']
    else:
        crash = action == 'crash'
        with subprocess.Popen([sl, *cmd], env=env | {'BLOCK': 'job-next' if crash else 'job-first'}, text=True,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              start_new_session=True) as proc:
            assert proc.stdout is not None
            for line in proc.stdout:
                if line.startswith('READY '):
                    break
            else:
                raise AssertionError('fixture did not reach transaction')
            if crash:
                proc.kill()
                proc.communicate('abort\n', timeout=5)
                assert '已中断' in run('task', 'list')
            else:
                if action == 'interrupt':
                    os.killpg(proc.pid, signal.SIGINT)
                else:
                    run('task', action)
                output, _ = proc.communicate('commit\n', timeout=5)
                assert proc.returncode and ('已取消' if action == 'cancel' else '已暂停') in output, output
        assert (root / 'bin/job-first').exists()
        before = ['job-first', 'job-next'] if crash else ['job-first']
        assert transactions.read_text().splitlines() == before
        assert 'job-first · 完成' in run('task', 'log')
        run('task', 'retry', '-y', fail=True)
        file = plugins / 'job-next.toml'
        original = file.read_text()
        file.write_text(original + 'package = "changed"\n')
        assert '重新规划' in run('task', 'resume', '--dry-run', fail=True)
        file.write_text(original)
        run('task', 'resume', '--dry-run')
        assert transactions.read_text().splitlines() == before
        run('task', 'resume', '-y')
        assert transactions.read_text().splitlines() == before + ['job-next', 'job-last']
    assert (root / 'cfg/starship-lite.toml').is_file()
    assert '完成' in run('task', 'list') and 'task.log' in run('task', 'log')
    run('task', 'resume', '-y', fail=True)


if __name__ == '__main__':
    if Path(sys.argv[0]).name != 'tasks.py':
        sys.exit(fixture(Path.home(), Path(sys.argv[0]).name, sys.argv[1:]))
    binary = Path(sys.argv[1]).resolve(strict=True)
    for case in ('pause', 'cancel', 'interrupt', 'crash', 'retry', 'download'):
        with tempfile.TemporaryDirectory() as tmp:
            run_case(binary, Path(tmp), case)
        print(f'PASS: {case}')
