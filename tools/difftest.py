#!/usr/bin/env python3
"""Differential test: armrecomp emitters vs Unicorn (little-endian memory in both). usage: difftest.py [N] [seed]"""
import sys, os, random, struct, ctypes, subprocess
sys.path.insert(0, os.path.dirname(__file__))
import armrecomp as A
from unicorn import *
from unicorn.arm_const import *

N = int(sys.argv[1]) if len(sys.argv) > 1 else 4000
random.seed(int(sys.argv[2]) if len(sys.argv) > 2 else 1)
ADDR = 0x200000 + 0x200000          # guest pc of tested insn
MEMTOP = 0x1000000
class FakeImg:
    def __init__(s, w): s.w_ = w; s.mem = b''
    def W(s, a): return s.w_
def rnd32():
    k = random.random()
    if k < 0.15: return random.choice([0, 1, 0xffffffff, 0x80000000, 0x7fffffff, 0x80000001, 0xfffffffe, 31, 32, 33, 255, 256])
    return random.getrandbits(32)
def win(): return random.randrange(0x300000, 0x340000) & ~3

def gen():
    k = random.random()
    cond = random.choice([14] * 6 + list(range(14)))
    if k < 0.45:   # data processing
        while True:
            op = random.randrange(16); S = random.randrange(2)
            if 8 <= op <= 11: S = 1
            rn = random.randrange(15); rd = random.randrange(15)
            if random.random() < 0.5:
                w = (cond << 28) | (1 << 25) | (op << 21) | (S << 20) | (rn << 16) | (rd << 12) | random.getrandbits(12)
            else:
                rm = random.randrange(15)
                typ = random.randrange(4)
                if random.random() < 0.5:
                    w = (cond << 28) | (op << 21) | (S << 20) | (rn << 16) | (rd << 12) | (random.randrange(32) << 7) | (typ << 5) | rm
                else:
                    rs = random.randrange(15)
                    w = (cond << 28) | (op << 21) | (S << 20) | (rn << 16) | (rd << 12) | (rs << 8) | (typ << 5) | 0x10 | rm
            return w, 'dp'
    if k < 0.55:   # mul
        while True:
            rd = random.randrange(15); rm = random.randrange(15); rs = random.randrange(15); rn = random.randrange(15)
            if rd == rm: continue
            acc = random.randrange(2); S = random.randrange(2)
            return (cond << 28) | (acc << 21) | (S << 20) | (rd << 16) | (rn << 12) | (rs << 8) | 0x90 | rm, 'mul'
    if k < 0.8:    # ldr/str
        while True:
            I = random.randrange(2); P = random.randrange(2); U = random.randrange(2); B = random.randrange(2)
            Wb = random.randrange(2) if P else 0; L = random.randrange(2)
            rn = random.randrange(15); rd = random.randrange(15)
            if rn == rd and (Wb or not P): continue
            if I:
                rm = random.randrange(15)
                if rm == rn and (Wb or not P): continue
                off = (random.randrange(4) << 7) | (random.randrange(4) << 5) | rm
                if (off >> 5) & 3 and False: pass
            else: off = random.randrange(0x100)
            return (cond << 28) | (0x2 << 25 if not I else 0x3 << 25) | (P << 24) | (U << 23) | (B << 22) | (Wb << 21) | (L << 20) | (rn << 16) | (rd << 12) | off, 'ldst'
    while True:    # ldm/stm
        P = random.randrange(2); U = random.randrange(2); Wb = random.randrange(2); L = random.randrange(2)
        rn = random.randrange(15); rl = random.getrandbits(15) & random.getrandbits(15) | 1 << random.randrange(15)
        if Wb and (rl >> rn) & 1: continue
        if (rl >> rn) & 1 and not L: continue
        return (cond << 28) | (0x4 << 25) | (P << 24) | (U << 23) | (Wb << 21) | (L << 20) | (rn << 16) | rl, 'ldm'

tests = []
while len(tests) < N:
    w, cat = gen()
    tests.append((w, cat))

# ---- build C
fi = FakeImg(0); fi.ro = 0x10000000; fi.entry = 0
rc = A.Recomp(fi)
rc.img = FakeImg(0); rc.cur_entry = None; rc.cur_set = set(); rc.entries = set(); rc.code_end = 0x10000000
A.LOAD = 0x200000
src = ['#define RT_LE\n#define RT_TEST\n#include "rt.h"\n']
for i, (w, cat) in enumerate(tests):
    rc.img = FakeImg(w)
    cond, stm = rc.emit_insn(0x200000)
    c_ = A.CONDS[cond]
    body = ' '.join(stm)
    src.append('void t%d(Cpu*c){%s}\n' % (i, body if cond == 14 else ('if(%s){%s}' % (c_, body) if c_ != '0' else '')))
src.append('typedef void(*TF)(Cpu*);\nTF tf[]={%s};\n' % ','.join('t%d' % i for i in range(len(tests))))
os.makedirs('difftest_tmp', exist_ok=True)
open('difftest_tmp/t.c', 'w').write(''.join(src) + r'''
#include <stdlib.h>
u8* g_mem; static u32 wl[256*3]; static int nwl;
void test_wlog(u32 a,u32 sz,u32 v){ if(nwl<250){ wl[nwl*3]=a; wl[nwl*3+1]=sz; wl[nwl*3+2]=v; } nwl++; }
void rt_call(Cpu*c,u32 t){} void rt_jump(Cpu*c,u32 t){} void rt_swi(Cpu*c,u32 n){} void rt_unknown(Cpu*c,u32 a){} void rt_undef(Cpu*c,u32 a){}
u32 rt_mrs(Cpu*c){return 0;} void rt_msr(Cpu*c,u32 m,u32 v){}
static u8* P;
__declspec(dllexport) void init(u8* pat,u32 n){ g_mem=calloc(1,MEM_SIZE); memcpy(g_mem,pat,n); P=malloc(n); memcpy(P,pat,n);}
__declspec(dllexport) void restore(u32 a,u32 sz){ memcpy(g_mem+a,P+a,sz); }
__declspec(dllexport) int run(int i,u32* regs,u32 fl,u32* outr,u32* outfl,u32* log){
  Cpu c; memset(&c,0,sizeof c); memcpy(c.r,regs,15*4); c.r[15]=0;
  c.N=fl>>3&1; c.Z=fl>>2&1; c.C=fl>>1&1; c.V=fl&1; nwl=0;
  tf[i](&c);
  memcpy(outr,c.r,15*4); *outfl=(c.N<<3)|(c.Z<<2)|(c.C<<1)|c.V;
  int n=nwl>250?250:nwl; memcpy(log+1,wl,n*12); log[0]=n; return 0; }
''')
r = subprocess.run(['gcc', '-O1', '-shared', '-I', 'rt', 'difftest_tmp/t.c', '-o', 'difftest_tmp/t.dll'], capture_output=True, text=True)
if r.returncode: print(r.stderr[:3000]); sys.exit(1)
dll = ctypes.CDLL(os.path.abspath('difftest_tmp/t.dll'))
pat = bytearray(random.getrandbits(8) for _ in range(0x1000)) * (MEMTOP // 0x1000)
dll.init(ctypes.c_char_p(bytes(pat)), MEMTOP)

mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
mu.mem_map(0, MEMTOP); mu.mem_write(0, bytes(pat))
wr = []
unal = [0]
def hook(uc, access, addr, size, val, ud):
    if size == 4 and addr & 3: unal[0] = 1
    wr.append((addr, size, val & ((1 << 8 * size) - 1)))
def rhook(uc, access, addr, size, val, ud):
    if size == 4 and addr & 3: unal[0] = 1
mu.hook_add(UC_HOOK_MEM_WRITE, hook)
mu.hook_add(UC_HOOK_MEM_READ, rhook)
REGS = [UC_ARM_REG_R0 + i for i in range(13)] + [UC_ARM_REG_SP, UC_ARM_REG_LR]
bad = 0; skipped = 0
RA = (ctypes.c_uint32 * 15); LG = (ctypes.c_uint32 * (1 + 250 * 3))
for i, (w, cat) in enumerate(tests):
    if cat in ('ldst', 'ldm'):
        regs = [win() for _ in range(15)]
    else:
        regs = [rnd32() for _ in range(15)]
    fl = random.getrandbits(4)
    # unicorn
    mu.mem_write(ADDR, struct.pack('<I', w))
    for k in range(15): mu.reg_write(REGS[k], regs[k])
    mu.reg_write(UC_ARM_REG_CPSR, 0x10 | (fl << 28))
    wr.clear(); unal[0] = 0
    try:
        mu.emu_start(ADDR, ADDR + 4, count=1)
    except UcError as e:
        skipped += 1; continue
    ur = [mu.reg_read(REGS[k]) for k in range(15)]
    ufl = mu.reg_read(UC_ARM_REG_CPSR) >> 28
    uw = list(wr)
    for (a, sz, v) in wr: mu.mem_write(a, bytes(pat[a:a + sz]))
    if unal[0]: skipped += 1; continue
    # C
    outr = RA(); outfl = ctypes.c_uint32(); lg = LG()
    dll.run(i, RA(*regs), fl, outr, ctypes.byref(outfl), lg)
    cw = [(lg[1 + 3 * k], lg[2 + 3 * k], lg[3 + 3 * k]) for k in range(lg[0])]
    # restore C memory writes: pattern restore via re-init is costly; the writes are tiny -> ignore drift by re-writing pattern
    # (C side memory shares addresses; write pattern back)
    for (a, sz, v) in cw: dll.restore(ctypes.c_uint32(a), ctypes.c_uint32(sz))
    if list(outr) != ur or outfl.value != ufl or sorted(cw) != sorted(uw):
        bad += 1
        if bad <= 15:
            print('MISMATCH #%d %s %08x cond=%d' % (i, cat, w, w >> 28))
            print('  regs', [hex(x) for x in regs], 'fl', fl)
            print('  uni ', [hex(x) for x in ur], ufl, uw[:4])
            print('  C   ', [hex(x) for x in outr], outfl.value, cw[:4])
print('tests', len(tests), 'skipped', skipped, 'mismatches', bad)
