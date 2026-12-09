"""usage: refs.py <Launchme> <hexoff> [before after]  -> show code that references (adr/literal) the file offset and disassemble around"""
import struct, sys
from capstone import *
d = open(sys.argv[1], 'rb').read(); md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
W = lambda o: struct.unpack('>I', d[o:o + 4])[0]
def ror(v, n): n &= 31; return ((v >> n) | (v << (32 - n))) & 0xffffffff if n else v
tgt = int(sys.argv[2], 16); before = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x60; after = int(sys.argv[4], 0) if len(sys.argv) > 4 else 0x20
hits = []
for o in range(0x80, 0x1fe28, 4):
    w = W(o)
    if (w >> 25) & 7 == 1 and (w >> 16) & 15 == 15 and (w >> 21) & 15 in (4, 2) and ror(w & 0xff, ((w >> 8) & 15) * 2) + (o + 8) * (1 if (w >> 21) & 15 == 4 else 0) == tgt + (0 if (w >> 21) & 15 == 4 else 0) and (w >> 21) & 15 == 4: hits.append(o)
    if (w >> 26) & 3 == 1 and (w >> 16) & 15 == 15 and (w >> 20) & 1:
        off = w & 0xfff; a = o + 8 + (off if (w >> 23) & 1 else -off)
        if a < 0x1fe28 and W(a) == tgt: hits.append(o)
print('refs at', [hex(h) for h in hits])
for h in hits[:2]:
    for o in range(h - before, h + after, 4):
        w = W(o)
        for i in md.disasm(struct.pack('<I', w), o): print(hex(o), f'{w:08x}', i.mnemonic, i.op_str)
    print('---')
