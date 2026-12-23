#!/usr/bin/env python3
"""Decodes the game's own code from your prepared copy into a folder of text files, one per 64 KB, for looking
things up beside source-machine-code/README.md. The result is the game's code: keep it to yourself.

    python tools/list_machine_code.py out/game/eboot.elf "Source Machine Code"
"""
import re
import shutil
import subprocess
import sys
from pathlib import Path


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    elf, out = Path(sys.argv[1]), Path(sys.argv[2])
    tool = next((t for t in ('llvm-objdump', 'llvm-objdump-18', 'objdump') if shutil.which(t)), None)
    if not tool:
        sys.exit('llvm-objdump or objdump is needed')
    out.mkdir(parents=True, exist_ok=True)
    args = [tool, '-d', '--no-show-raw-insn'] + ([] if tool == 'objdump' else ['--x86-asm-syntax=intel'])
    if tool == 'objdump':
        args += ['-M', 'intel']
    part, file = None, None
    with subprocess.Popen([*args, str(elf)], stdout=subprocess.PIPE, text=True, errors='replace') as run:
        for line in run.stdout:
            at = re.match(r'\s*([0-9a-f]+):', line)
            if not at:
                continue
            if int(at[1], 16) >> 16 != part:
                part = int(at[1], 16) >> 16
                if file:
                    file.close()
                file = open(out / f'{part << 16:06x}.txt', 'w', encoding='utf-8', newline='\n')
            file.write(line)
    if file:
        file.close()


if __name__ == '__main__':
    main()
