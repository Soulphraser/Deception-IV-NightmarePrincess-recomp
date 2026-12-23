#!/usr/bin/env python3
"""Decodes the game's own code from your prepared copy into a folder of text files, one per 64 KB, for looking
things up beside source-machine-code/README.md. The result is the game's code: keep it to yourself.

    python tools/list_machine_code.py out/game/eboot.elf "Source Machine Code"
"""
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    elf, out = Path(sys.argv[1]), Path(sys.argv[2])
    tool = next((t for t in ('llvm-objdump', 'llvm-objdump-18', 'objdump') if shutil.which(t)), None)
    if not tool:
        sys.exit('llvm-objdump or objdump is needed')
    out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as folder:
        args = [tool, '-d', '--no-show-raw-insn', '--x86-asm-syntax=intel', str(elf)]
        if tool == 'objdump':  # wants sections, which the image has none of: its first executable segment, bare
            image = elf.read_bytes()
            table, size, count = *struct.unpack_from('<Q', image, 32), *struct.unpack_from('<HH', image, 54)
            segments = [struct.unpack_from('<IIQQQQQQ', image, table + size * i) for i in range(count)]
            _, _, offset, address, _, length, _, _ = next(s for s in segments if s[0] == 1 and s[1] & 1)
            code = Path(folder) / 'code.bin'
            code.write_bytes(image[offset:offset + length])
            args = [tool, '-D', '-b', 'binary', '-m', 'i386:x86-64', '-M', 'intel', '--no-show-raw-insn',
                    f'--adjust-vma={address:#x}', str(code)]
        write_listing(args, out)


def write_listing(args, out):
    part, file = None, None
    with subprocess.Popen(args, stdout=subprocess.PIPE, text=True, errors='replace') as run:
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
