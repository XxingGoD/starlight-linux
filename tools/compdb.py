#!/usr/bin/env python3
"""Export the native mcpp compile commands for Clang-based editors."""
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
commands = json.loads(subprocess.check_output(
    ['mcpp', 'emit', 'build-database', '--spec', 'compile-commands', '--offline'], cwd=root
))
for entry in commands:
    # GCC's module map is not a Clang driver option.
    entry['arguments'] = [arg for arg in entry['arguments'] if not arg.startswith('-fmodule-mapper=')]

with TemporaryDirectory(dir=root) as tmp:
    database = Path(tmp) / 'compile_commands.json'
    with database.open('w') as out:
        json.dump(commands, out, indent=2)
        out.write('\n')
    database.replace(root / database.name)
