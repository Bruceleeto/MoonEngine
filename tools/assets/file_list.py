#!/usr/bin/env python3
"""pc/vol.lst: the files of pc/vol, for the Dreamcast (src/core/vol.c).

  tools/assets/file_list.py <pc folder>

Walking the folder through dcload asks the PC three times for every file, one
question after another: minutes on a real console. This is one file instead.
First line: "files <lines>"; then each entry, a folder before what is in it:
depth, size (- for a folder), name.
"""
import os, sys
pc = sys.argv[1]
out = []
def walk(path, depth):
    for e in sorted(os.scandir(path), key=lambda e: e.name):
        folder = e.is_dir()
        out.append(f'{depth} {"-" if folder else e.stat().st_size} {e.name}\n')
        if folder:
            walk(e.path, depth + 1)
if os.path.isdir(pc + '/vol'):
    walk(pc + '/vol', 0)
    text = f'files {len(out)}\n' + ''.join(out)
    to = pc + '/vol.lst'
    if not os.path.exists(to) or open(to, encoding='utf-8').read() != text:
        with open(to + '.part', 'w', encoding='utf-8') as f:
            f.write(text)
        os.replace(to + '.part', to)
