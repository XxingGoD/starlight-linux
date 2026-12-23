#!/usr/bin/env python3
"""Starlight PWN pwntools exploit template.

Copy it with `pwn-exp`, then edit exploit(). Usage:
    python3 exp.py                 # run locally
    python3 exp.py GDB             # debug locally with GDB
    python3 exp.py REMOTE          # connect to HOST:PORT
Environment overrides: BIN, LIBC, HOST, PORT, LOG, ARCH, GDBSCRIPT,
PWN_TERMINAL (for example "kitty --hold -e" outside tmux).
"""

from __future__ import annotations

import os
import shutil
from pathlib import Path

from pwn import *

HOST = os.environ.get("HOST", "127.0.0.1")
PORT = int(os.environ.get("PORT", "1337"))


def _find_binary() -> str:
    override = os.environ.get("BIN") or os.environ.get("PWN_BIN")
    if override:
        return override
    candidates = []
    for path in sorted(Path(".").iterdir()):
        if not path.is_file() or not os.access(path, os.X_OK):
            continue
        name = path.name
        if name.startswith(("libc.so", "ld-linux", "ld-")) or name.endswith((".so", ".py")):
            continue
        try:
            with path.open("rb") as stream:
                if stream.read(4) != b"\x7fELF":
                    continue
        except OSError:
            continue
        candidates.append(path)
    if len(candidates) == 1:
        return str(candidates[0])
    if not candidates:
        raise SystemExit("未找到 ELF；请把题目放到当前目录，或设置 BIN=/path/to/chall")
    raise SystemExit("找到多个 ELF，请设置 BIN=/path/to/chall：" +
                     ", ".join(str(path) for path in candidates))


def _find_libc() -> str | None:
    override = os.environ.get("LIBC")
    if override:
        return override
    for path in sorted(Path(".").iterdir()):
        if path.is_file() and path.name.startswith(("libc.so", "libc-")):
            return str(path)
    return None


context.arch = os.environ.get("ARCH", "amd64")
context.log_level = os.environ.get("LOG", "info")
if "TMUX" in os.environ and shutil.which("tmux"):
    context.terminal = ["tmux", "splitw", "-h"]
elif os.environ.get("PWN_TERMINAL"):
    context.terminal = os.environ["PWN_TERMINAL"].split()

BIN = _find_binary()
LIBC = _find_libc()
elf = context.binary = ELF(BIN, checksec=False)
libc = ELF(LIBC, checksec=False) if LIBC else None

io = None


def start():
    if args.REMOTE:
        return remote(HOST, PORT)
    if args.GDB:
        script = os.environ.get("GDBSCRIPT", "set pagination off\nb main\ncontinue\n")
        return gdb.debug(elf.path, gdbscript=script)
    return process(elf.path)


def debug(gdbscript: str = "b main\ncontinue\n", stop: bool = True):
    """Attach GDB to the local process; Pwndbg/Pwngdb load from ~/.gdbinit."""
    if not isinstance(io, process):
        log.warning("debug() 仅支持本地 process()")
        return
    gdb.attach(io, gdbscript=gdbscript)
    if stop:
        pause()


def sla(prompt: bytes, data: bytes):
    io.sendlineafter(prompt, data)


def sa(prompt: bytes, data: bytes):
    io.sendafter(prompt, data)


def ru(data: bytes) -> bytes:
    return io.recvuntil(data)


def rl() -> bytes:
    return io.recvline()


def rn(data: int) -> bytes:
    return io.recvn(data)


def leak(name: str, address: int):
    log.info("%s = %#x", name, address)


def exploit():
    # Write the exploit here. Example:
    # sla(b"name: ", b"A" * 0x20 + p64(elf.sym["win"]))
    pass


if __name__ == "__main__":
    io = start()
    exploit()
    io.interactive()
