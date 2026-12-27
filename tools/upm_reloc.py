#!/usr/bin/env python3
"""Relocation table for the UPM module (16 kB, "64K UPM SYS READY").

The hardware part of the module ($0000-$1FFF) runs from the program cartridge in
page 0. The card has no cartridge lines, so the whole module is moved to $4000,
into the second bank of the 64k+'s video memory. This tool follows the code of the
module and writes every 16 bit address into it that has to grow by $4000.

    python3 upm_reloc.py upm.crt src/hbf/upm_reloc.h      (needs: pip install z80dis)
"""
import re, sys
from z80dis import z80

u = open(sys.argv[1], 'rb').read()
assert len(u) == 0x4000
w = lambda a: u[a] | u[a + 1] << 8
HW_END = 0x2000

# Jump tables of the module: (address of the first word, step, entries)
tables = [(0x1038, 2, 16), (0x1511, 3, 15), (0x1445, 4, 3), (0x1BF7, 2, 4), (0x1C32, 2, 12)]
words = [a + i * step for a, step, n in tables for i in range(n)]
# LD rr,nn that load an address (the other small constants are counters)
loads = [0x0178, 0x0344, 0x00AD, 0x00BE, 0x102F, 0x1071, 0x1077, 0x1234, 0x1238, 0x1242, 0x1257, 0x125D,
         0x1261, 0x1267, 0x126E, 0x1432, 0x14F7, 0x19C8, 0x19E8, 0x1A77, 0x1A7C, 0x1AC2, 0x1B6C, 0x1B8D,
         0x1BCB, 0x1BEC, 0x1DC3]
index_loads = [0x1DEB]
# Calls into the hardware part from the BIOS in U3 (module offset, runs at +$B800)
# (and from the interrupt routine that is copied from $034D to U3)
u3 = [0x037E, 0x0381, 0x37B4, 0x3813, 0x383D, 0x3870, 0x3897, 0x3AA1, 0x3AF4, 0x36DF]

seeds = [4, 0x20, 0x35, 0x3C, 0x3F, 0x42, 0x45, 0x48, 0x4C, 0x4F, 0x53, 0x5D, 0x60, 0x65, 0x68, 0x6B, 0x6E,
         0x71, 0x76, 0x79, 0x86, 0xA4, 0x118, 0x2D5, 0x33B, 0x19ED, 0x1B10]
seeds += [0x1000 + 3 * i for i in range(7)] + [w(a) for a in words] + [0x28]
# 0x0352, 0x0354: font addresses in the variables that are copied to $FE0F
reloc, seen, todo = set(words + [0x0352, 0x0354]), set(), list(seeds)
while todo:
    a = todo.pop()
    while a < HW_END and a not in seen:
        d = z80.decode(u[a:a + 5] + bytes(5), a)
        assert d.status == z80.DECODE_STATUS.OK, hex(a)
        seen.add(a)
        op, _, arg = z80.disasm(d).lower().partition(' ')
        m = re.search(r'0x([0-9a-f]+)$', arg)
        if op in ('jp', 'call', 'jr', 'djnz') and m and int(m.group(1), 16) < HW_END:
            todo.append(int(m.group(1), 16))
            if op in ('jp', 'call'):
                reloc.add(a + 1)
        elif re.match(r'0x[01][0-9a-f]{3},|0x[0-9a-f]{3},', arg.replace('(', '')) or op == 'ld' and \
                re.search(r'\(0x([01][0-9a-f]{3}|[0-9a-f]{1,3})\)', arg):
            print('memory access below $2000: %04X %s %s' % (a, op, arg))
        if op == 'rst' or op in ('ret', 'reti', 'retn') and not arg.strip() or op in ('jp', 'jr') and ',' not in arg:
            if op != 'rst' or arg.endswith('0x38'):
                break
        a += d.len
assert all(a in seen or a == 0xBE for a in loads + index_loads), [hex(a) for a in loads if a not in seen]
for a in loads:
    assert u[a] in (0x01, 0x11, 0x21)
    reloc.add(a + 1)
for a in index_loads:
    assert u[a] in (0xDD, 0xFD) and u[a + 1] == 0x21
    reloc.add(a + 2)
for a in u3:
    assert u[a] in (0xCD, 0xC3, 0x21), hex(a)
    reloc.add(a + 1)
r = sorted(reloc)
assert all(b - a >= 2 for a, b in zip(r, r[1:]))
out = ['#ifndef UPM_RELOC_H', '#define UPM_RELOC_H', '',
       '// Made by tools/upm_reloc.py: offsets of the 16 bit addresses in the UPM module',
       '#include <stdint.h>', '#include "pico.h" // __in_flash', '',
       'static const uint16_t __in_flash("upm_reloc") upm_reloc[%d] = {' % len(r)]
out += ['    ' + ' '.join('0x%04X,' % x for x in r[i:i + 12]) for i in range(0, len(r), 12)]
out += ['};', '', '#endif // UPM_RELOC_H', '']
open(sys.argv[2], 'w').write('\n'.join(out))
print(len(r), 'addresses')
