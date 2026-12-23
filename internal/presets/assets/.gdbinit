# Portable Starlight GDB configuration with PWN auto-loading.
# Pwndbg and Pwngdb are loaded when installed, and local overrides can be
# dropped into ~/.config/pwn/gdb.d/ (*.gdb or *.py) without editing this file.

python
def _starlight_pwn_init():
    import glob as _glob
    import os
    import sys
    import gdb

    home = os.path.expanduser("~")
    config = os.environ.get("XDG_CONFIG_HOME") or os.path.join(home, ".config")

    # Let GDB auto-load objfile scripts from the user's own projects.
    # (Pwndbg sets safe-path to / itself; this covers bare GDB as well.)
    if os.path.isdir(home):
        try:
            gdb.execute("add-auto-load-safe-path " + home)
        except gdb.error:
            pass

    def source(path, label):
        if not os.path.isfile(path):
            return False
        try:
            gdb.execute("source " + path)
            return True
        except Exception as exc:
            gdb.write("starlight pwn: cannot load %s (%s): %s\n" % (label, path, exc))
            return False

    # Pwndbg: explicit override first, then common system and user locations.
    if "pwndbg" not in sys.modules and not getattr(gdb, "_starlight_pwndbg_loaded", False):
        candidates = []
        if os.environ.get("PWNDBG_GDBINIT"):
            candidates.append(os.path.expanduser(os.environ["PWNDBG_GDBINIT"]))
        if os.environ.get("PWNDBG_PATH"):
            candidates.append(os.path.join(os.path.expanduser(os.environ["PWNDBG_PATH"]), "gdbinit.py"))
        candidates += [
            "/usr/share/pwndbg/gdbinit.py",
            "/usr/local/share/pwndbg/gdbinit.py",
            os.path.join(home, ".local/share/pwndbg/gdbinit.py"),
            os.path.join(home, "pwndbg/gdbinit.py"),
        ]
        for candidate in candidates:
            if source(candidate, "Pwndbg"):
                gdb._starlight_pwndbg_loaded = True
                break

    # Pwngdb: pwngdb.py plus its angelheap heap-analysis commands.
    if not getattr(gdb, "_starlight_pwngdb_loaded", False):
        roots = []
        if os.environ.get("PWNGDB_PATH"):
            roots.append(os.path.expanduser(os.environ["PWNGDB_PATH"]))
        roots += [
            "/usr/share/pwngdb",
            "/usr/local/share/pwngdb",
            os.path.join(home, ".local/share/pwngdb"),
            os.path.join(home, "pwngdb"),
        ]
        for root in roots:
            main = os.path.join(root, "pwngdb.py")
            if not os.path.isfile(main):
                continue
            if root not in sys.path:
                sys.path.insert(0, root)
            if source(main, "Pwngdb"):
                source(os.path.join(root, "angelheap", "gdbinit.py"), "Pwngdb angelheap")
                gdb._starlight_pwngdb_loaded = True
            break

    # Project-specific snippets loaded automatically on every GDB start.
    extra = os.environ.get("STARLIGHT_PWN_GDB_DIR") or os.path.join(config, "pwn", "gdb.d")
    if os.path.isdir(extra):
        for path in sorted(_glob.glob(os.path.join(extra, "*.gdb")) +
                           _glob.glob(os.path.join(extra, "*.py"))):
            source(path, "extra")

    if "pwndbg" in sys.modules:
        try:
            gdb.execute("set context-clear-screen off")
        except gdb.error:
            pass


_starlight_pwn_init()
del _starlight_pwn_init
end

# Initialize Pwngdb's heap analysis before each run when it is available.
define hook-run
python
try:
    import angelheap
    angelheap.init_angelheap()
except Exception:
    pass
end
end

set debuginfod enabled off
set pagination off
set confirm off
set detach-on-fork on
set follow-fork-mode parent
set print pretty on
set print object on
set print static-members on
set print vtbl on

define switch-mode
    if $argc == 0
        layout split
    else
        if $argc != 1
            echo Usage: switch-mode [s|d|m]\n
        else
            if $_streq("$arg0", "s")
                layout src
            else
                if $_streq("$arg0", "d")
                    layout asm
                else
                    if $_streq("$arg0", "m")
                        layout split
                    else
                        echo Usage: switch-mode [s|d|m]\n
                    end
                end
            end
        end
    end
end
document switch-mode
Select a native GDB TUI layout: s = source, d = assembly, m = mixed (default).
Use `tui disable` to return to the command line.
end
