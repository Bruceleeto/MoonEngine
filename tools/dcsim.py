#!/usr/bin/env python3
"""Who holds the memory in a make dcsim heap file.

  tools/dcsim.py <heap file> [lines]    largest first: KB, blocks, the calls
"""
import collections, re, subprocess, sys
exe = 'build/dcsim/MoonEngine'
lines = open(sys.argv[1]).read().splitlines()
top = int(sys.argv[2]) if len(sys.argv) > 2 else 25
head = lines[0].split()
rows = [l.split() for l in lines[1:]]
addrs = sorted({a for r in rows for a in r[2:]})
# return addresses: the call is just before
out = subprocess.run(['addr2line', '-fse', exe] + [hex(int(a, 16) - 1) for a in addrs] if len(addrs) < 5000
                     else sys.exit('too many addresses'), capture_output=True, text=True).stdout.splitlines()
name = {a: (re.sub(r'\..*', '', out[i * 2]), out[i * 2 + 1].split(' ')[0]) for i, a in enumerate(addrs)}
ram, most, size, vram, vsize = (int(head[i]) // 1024 for i in (2, 3, 4, 6, 7))
print(f'RAM {ram} KB of {size} KB (most so far {most});  VRAM {vram} KB of {vsize} KB')
skip = {'moon_main', 'game_thread', 'start_thread', '??', 'main'}
for kind, title in (('M', 'RAM'), ('V', 'VRAM')):
    kb, n = collections.Counter(), collections.Counter()
    for r in rows:
        if r[0] == kind:
            chain = []
            for a in r[2:]:
                f, where = name[a]
                if f not in skip and (not chain or chain[-1][0] != f):
                    chain.append((f, where))
            key = (chain[0][1] if chain else '?') + '  ' + ' < '.join(c[0] for c in chain[:6])
            kb[key] += int(r[1])
            n[key] += 1
    print(f'\n{title}')
    for k, v in kb.most_common(top):
        print(f'{v / 1024:8.0f} KB {n[k]:6}  {k}')
