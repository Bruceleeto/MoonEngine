#!/usr/bin/env python3
"""make dc STACK=1: who uses the stack (GCC's .ci files, -fcallgraph-info=su).

  stack_use.py <lines> <file.ci>...

The largest functions, then the deepest chain of calls from the game's start.
Calls through pointers and into KOS or the C library are not followed, so the
chain is a least; the profiler's "stack, most used" is what really happened."""
import os, re, sys
top, size, where, calls, names = int(sys.argv[1]), {}, {}, {}, {}
for path in sys.argv[2:]:
    if not os.path.exists(path): # assembler
        continue
    for line in open(path, errors='replace'):
        m = re.match(r'node: \{ title: "([^"]*)" label: "([^"]*)"', line)
        if m:
            label = m[2].split('\\n')
            b = re.search(r'(\d+) bytes \((\w+)', m[2])
            if b:
                size[m[1]], where[m[1]], names[m[1]] = int(b[1]), label[1], label[0] + (' (and more at run time)' if b[2] == 'dynamic' else '')
            continue
        m = re.match(r'edge: \{ sourcename: "([^"]*)" targetname: "([^"]*)"', line)
        if m:
            calls.setdefault(m[1], set()).add(m[2])
if not size:
    sys.exit('no .ci files: objects from before they were made. Remove build/dc-64/obj and build again.')
print(f'\nStack by function, largest first ({len(size)} functions)')
for f in sorted(size, key=size.get, reverse=True)[:top]:
    print(f'{size[f]:9,}  {names[f]}  {where[f]}')
sys.setrecursionlimit(100000)
best, active = {}, set()
def deep(f):
    if f in best:
        return best[f]
    active.add(f)
    d = max(((deep(c)[0], c) for c in calls.get(f, ()) if c in size and c not in active), default=(0, None))
    active.discard(f)
    best[f] = (d[0] + size[f], d[1])
    return best[f]
start = next((f for f in ('moon_main', '_moon_main') if f in size), None)
if start:
    print(f'\nDeepest chain from {start}: {deep(start)[0]:,} bytes at least')
    f = start
    while f:
        print(f'{size[f]:9,}  {names[f]}')
        f = best[f][1]
