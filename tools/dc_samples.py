#!/usr/bin/env python3
"""Where the Dreamcast's CPU was (src/platform/dc/dc_sample.c's samples.bin):
time by function, the callers of the busiest, and the busiest source lines.

  python3 tools/dc_samples.py [pc/shots/samples.bin] [gt4.elf]

Use the ELF that took the samples."""
import bisect, collections, os, struct, subprocess, sys

samples = sys.argv[1] if len(sys.argv) > 1 else 'pc/shots/samples.bin'
elf = sys.argv[2] if len(sys.argv) > 2 else 'gt4.elf'
bindir = '/opt/toolchains/dc/sh-elf/bin/'
nm = bindir + 'sh-elf-nm' if os.path.exists(bindir + 'sh-elf-nm') else 'sh-elf-nm'
a2l = bindir + 'sh-elf-addr2line' if os.path.exists(bindir + 'sh-elf-addr2line') else 'sh-elf-addr2line'

data = open(samples, 'rb').read()
pairs = [struct.unpack_from('<II', data, i) for i in range(0, len(data) - 7, 8)]
n = len(pairs)
if not n:
    sys.exit('no samples')

syms = []
for line in subprocess.run([nm, '-n', '-S', elf], capture_output=True, text=True).stdout.splitlines():
    f = line.split()
    if len(f) >= 3 and f[-2].lower() in ('t', 'w'):
        syms.append((int(f[0], 16), f[-1]))
syms.sort()
starts = [a for a, _ in syms]

def func(addr):
    i = bisect.bisect_right(starts, addr) - 1
    return syms[i][1] if i >= 0 else '?'

by_func = collections.Counter(func(pc) for pc, _ in pairs)
print(f'{n} samples ({n / 4000:.1f} s at 4000 a second)\n')
print('  %    ms/frame@30  function')
for name, k in by_func.most_common(30):
    print(f'{100 * k / n:5.1f}  {33.3 * k / n:6.2f}  {name}')

# callers of the busiest that are small helpers (pr: the return address)
print('\ncallers (pr) of the top 8:')
for name, _ in by_func.most_common(8):
    callers = collections.Counter(func(pr) for pc, pr in pairs if func(pc) == name)
    tops = ', '.join(f'{c} {100 * k / by_func[name]:.0f}%' for c, k in callers.most_common(4))
    print(f'  {name}: {tops}')

# lines: every distinct pc once through addr2line
pcs = collections.Counter(pc for pc, _ in pairs)
order = list(pcs)
out = subprocess.run([a2l, '-e', elf] + [hex(a) for a in order], capture_output=True, text=True).stdout.split('\n')
by_line = collections.Counter()
def start(addr):
    return syms[bisect.bisect_right(starts, addr) - 1][0]
for a, where in zip(order, out):
    w = where.split('/')[-1].split(' ')[0]
    if w.startswith('??'):  # asm: the offset in the function (sh-elf-objdump -d to read it)
        w = f'+0x{a - start(a):x}'
    by_line[(func(a), w)] += pcs[a]
print('\nbusiest lines:')
for (f, where), k in by_line.most_common(40):
    print(f'{100 * k / n:5.1f}  {where:32} {f}')
