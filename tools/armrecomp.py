#!/usr/bin/env python3
"""ARM60 (ARMv3, big-endian) AIF -> C static recompiler (3DO).
usage: armrecomp.py <Launchme> <outdir> [--load 0x00200000]
Output: outdir/code_N.c, functab.c, game.img (relocated image, big-endian), info.h
Model: one C function per entry; guest regs in Cpu struct; BL = C call, return = C return,
indirect branch = rt_jump (tail dispatch).  See PORT_NOTES.md.
"""
import struct, sys, os, collections

LOAD = 0x00200000
CONDS = ['c->Z', '!c->Z', 'c->C', '!c->C', 'c->N', '!c->N', 'c->V', '!c->V',
         '(c->C&&!c->Z)', '(!c->C||c->Z)', '(c->N==c->V)', '(c->N!=c->V)',
         '(!c->Z&&c->N==c->V)', '(c->Z||c->N!=c->V)', None, '0']
DPN = ['AND', 'EOR', 'SUB', 'RSB', 'ADD', 'ADC', 'SBC', 'RSC', 'TST', 'TEQ', 'CMP', 'CMN', 'ORR', 'MOV', 'BIC', 'MVN']


class Img:
    def __init__(s, path):
        d = open(path, 'rb').read()
        s.raw = d
        W = lambda o: struct.unpack('>I', d[o:o + 4])[0]
        s.ro = W(0x14); s.rw = W(0x18); s.zi = W(0x20)
        s.size = s.ro + s.rw
        s.base_unreloc = 0
        # relocation list: after self-reloc code; located at (0x2e9a0+8+0x80) in this binary; find generically:
        # AIF reloc code at 4+8+off*4.  list follows the code; find via scanning for the 'add r2,pc,#0x80' form.
        rc = 4 + 8 + (W(4) & 0xffffff) * 4
        lst = None
        for o in range(rc, rc + 0x100, 4):
            w = W(o)
            if (w & 0xfffff000) == 0xe28f2000:  # add r2,pc,#imm
                imm = ((w & 0xff) << (32 - ((w >> 8) & 15) * 2) | (w & 0xff) >> (((w >> 8) & 15) * 2)) & 0xffffffff if (w >> 8) & 15 else w & 0xff
                lst = o + 8 + imm
                break
        assert lst, 'reloc list not found'
        s.rel = []
        o = lst
        while True:
            x = W(o); o += 4
            if x == 0xffffffff: break
            s.rel.append(x)
        s.relset = set(r for r in s.rel if r + 4 <= s.size)
        s.mem = bytearray(d[:s.size])
        s.W = lambda o: struct.unpack('>I', s.mem[o:o + 4])[0]
        s.entry = 0xc + 8 + (W(0xc) & 0xffffff) * 4


def sx(v, b):
    return v - (1 << b) if v & (1 << (b - 1)) else v


def ror32(v, n):
    n &= 31
    return ((v >> n) | (v << (32 - n))) & 0xffffffff if n else v


class Recomp:
    def __init__(s, img):
        s.img = img
        s.code_end = img.size
        s.cand_limit = img.ro + 0x600
        s.entries = set([img.entry])
        s.funcs = {}      # entry -> set(addr)
        s.tables = {}     # addr of add pc,pc,rX -> list of targets
        s.literals = set()
        s.unknown = []

    # ---- helpers
    def w(s, a):
        return s.img.W(a)

    def in_code(s, a):
        return 0x80 <= a < s.code_end and a % 4 == 0

    def decode_ok(s, a):
        w = s.w(a)
        cond = w >> 28
        if cond == 15: return False
        t = (w >> 25) & 7
        if t in (6, 7) and not (t == 7 and (w >> 24) & 1): return False  # coproc (not SWI)
        return True

    def is_branch(s, w):
        return (w >> 25) & 7 == 5

    def targets(s, a, entry):
        """flow successors inside function; returns (succ list, calls list, extra entries)"""
        w = s.w(a)
        cond = w >> 28
        t = (w >> 25) & 7
        succ = []; calls = []
        always = cond == 14
        if t == 5:
            tgt = (a + 8 + (sx(w & 0xffffff, 24) << 2)) & 0xffffffff
            if (w >> 24) & 1:  # BL
                calls.append(tgt); succ.append(a + 4)
            else:
                if tgt in s.entries and tgt != entry or not s.in_code(tgt):
                    calls.append(tgt)   # tail call
                else:
                    succ.append(tgt)
                if not always: succ.append(a + 4)
            return succ, calls
        wpc = s.writes_pc(w)
        if wpc:
            kind = s.pc_write_kind(a, w)
            if kind == 'table':
                tg = s.table_targets(a)
                s.tables[a] = tg
                for x in tg: succ.append(x)
                if not always: succ.append(a + 4)
                return succ, calls
            if kind == 'call':  # mov lr,pc ; <write pc>  -> returns to a+4
                succ.append(a + 4)
                return succ, calls
            if not always: succ.append(a + 4)
            return succ, calls
        succ.append(a + 4)
        return succ, calls

    def writes_pc(s, w):
        t = (w >> 25) & 7
        if t in (0, 1):
            if (w & 0x0fc000f0) == 0x00000090: return False  # mul
            if (w & 0x0f8000f0) == 0x00800090: return False  # long mul
            if (w & 0x0fb00ff0) == 0x01000090: return (w >> 12 & 15) == 15  # swp
            op = (w >> 21) & 15
            if 8 <= op <= 11 and not (w >> 20) & 1: return False  # psr transfer
            if 8 <= op <= 11: return False
            return (w >> 12) & 15 == 15
        if t in (2, 3):
            if t == 3 and (w >> 4) & 1: return False
            return bool((w >> 20) & 1) and (w >> 12) & 15 == 15
        if t == 4:
            return bool((w >> 20) & 1) and bool(w & 0x8000)
        return False

    def pc_write_kind(s, a, w):
        """'ret','call','jump','table'"""
        prev = s.w(a - 4) if a >= 0x84 else 0
        # mov lr,pc  (any cond) just before -> call
        if (prev & 0x0fffffff) == 0x01a0e00f:
            return 'call'
        t = (w >> 25) & 7
        if t == 0 or t == 1:
            op = (w >> 21) & 15
            rn = (w >> 16) & 15; rm = w & 15
            if op == 13 and not (w >> 25) & 1 and (w >> 4) & 0xff == 0 and rm == 14: return 'ret'
            if op == 4 and rn == 15 and not (w >> 25) & 1 and (w >> 7) & 31 and (w >> 4) & 1 == 0: return 'table'
            if op == 4 and rn == 15 and (w >> 25) & 1: return 'jump'
            if op == 4 and rn == 15 and not (w >> 25) & 1: return 'table'
            return 'jump'
        if t in (2, 3):
            rn = (w >> 16) & 15
            if t == 2 and rn in (11, 13) and not (w >> 25) & 1: return 'ret'   # ldr pc,[sp],#4 / [fp,#-4]
            if t == 3 and rn == 15: return 'tableabs'
            return 'jump'
        if t == 4:
            return 'ret'
        return 'jump'

    def table_targets(s, a):
        # entries are consecutive B instrs starting at a+8
        out = []
        o = a + 8
        while s.in_code(o):
            x = s.w(o)
            if (x >> 24) & 0xf != 0xa or x >> 28 != 14: break
            out.append((o + 8 + (sx(x & 0xffffff, 24) << 2)) & 0xffffffff)
            o += 4
        s.tablebr = getattr(s, 'tablebr', {}); s.tablebr[a] = (a + 8, len(out))
        return out

    def analyse_func(s, entry):
        seen = {}; todo = [entry]; calls = set()
        while todo:
            a = todo.pop()
            if a in seen or not s.in_code(a): continue
            if not s.decode_ok(a):
                seen[a] = 'bad'; continue
            seen[a] = 1
            succ, cl = s.targets(a, entry)
            for c in cl: calls.add(c)
            for x in succ: todo.append(x)
            # table branch slots are code too
            if a in s.tables:
                st, n = s.tablebr[a]
                for k in range(n): todo.append(st + 4 * k)
        return seen, calls

    def discover(s):
        img = s.img
        # reloc'd words that point to plausible code
        cands = set()
        for r in img.rel:
            if r + 4 > img.size: continue
            v = struct.unpack('>I', img.mem[r:r + 4])[0]
            if s.in_code(v) and v < s.cand_limit:
                cands.add(v)
        s.reloc_cands = cands
        for v in cands:
            ok = True
            for k in range(6):
                if not s.in_code(v + 4 * k) or not s.decode_ok(v + 4 * k): ok = False; break
            if ok:
                w0 = s.w(v)
                # skip ascii-looking
                b = struct.pack('>I', w0)
                if all(32 <= x < 127 for x in b): continue
                s.entries.add(v)
        changed = True
        adr_done = False
        while changed:
            changed = False
            if not adr_done:
                pass
            for e in sorted(s.entries):
                seen, calls = s.analyse_func(e)
                s.funcs[e] = seen
                for c in calls:
                    if s.in_code(c) and c not in s.entries:
                        s.entries.add(c); changed = True
            # adr-style address materialisation (add/sub rd,pc,#imm) pointing into code -> entries
            cov = set(a for f in s.funcs.values() for a, v in f.items() if v == 1)
            for a in sorted(cov):
                w = s.w(a)
                if (w >> 25) & 7 == 1 and (w >> 16) & 15 == 15 and ((w >> 21) & 15) in (4, 2) and (w >> 12) & 15 != 15 and w >> 28 != 15:
                    imm = ror32(w & 0xff, ((w >> 8) & 15) * 2)
                    tgt = (a + 8 + (imm if ((w >> 21) & 15) == 4 else -imm)) & 0xffffffff
                    if s.in_code(tgt) and tgt < s.cand_limit and tgt not in s.entries:
                        ok = all(s.in_code(tgt + 4 * k) and s.decode_ok(tgt + 4 * k) for k in range(4))
                        b = struct.pack('>I', s.w(tgt))
                        if ok and not all(32 <= x < 127 for x in b):
                            s.entries.add(tgt); changed = True
        # recompute final with stable entries
        for e in sorted(s.entries):
            s.funcs[e], _ = s.analyse_func(e)

    # ---- emit
    def reg(s, n, a, shiftreg=False):
        if n == 15: return '0x%xu' % ((a + (12 if shiftreg else 8) + LOAD) & 0xffffffff)
        return 'c->r[%d]' % n

    def operand2(s, w, a):
        """returns (valexpr_stmts list, val var name, carry expr or None). uses locals sv, sc"""
        if (w >> 25) & 1:
            imm = ror32(w & 0xff, ((w >> 8) & 15) * 2)
            rot = ((w >> 8) & 15) * 2
            return [], '0x%xu' % imm, ('(%du)' % (imm >> 31) if rot else None)
        rm = w & 15; typ = (w >> 5) & 3
        if (w >> 4) & 1:
            rs = (w >> 8) & 15
            rmv = s.reg(rm, a, True)
            return ['u32 sc=c->C; u32 sv=rt_shift(%d,%s,%s&0xff,&sc);' % (typ, rmv, s.reg(rs, a, True))], 'sv', 'sc'
        amt = (w >> 7) & 31
        rmv = s.reg(rm, a)
        if typ == 0:
            if amt == 0: return [], rmv, None
            return [], '(%s<<%d)' % (rmv, amt), '((%s>>%d)&1)' % (rmv, 32 - amt)
        if typ == 1:
            if amt == 0: return [], '0u', '(%s>>31)' % rmv
            return [], '(%s>>%d)' % (rmv, amt), '((%s>>%d)&1)' % (rmv, amt - 1)
        if typ == 2:
            if amt == 0: return [], '((u32)((s32)%s>>31))' % rmv, '(%s>>31)' % rmv
            return [], '((u32)((s32)%s>>%d))' % (rmv, amt), '((%s>>%d)&1)' % (rmv, amt - 1)
        if amt == 0:
            return [], '((c->C<<31)|(%s>>1))' % rmv, '(%s&1)' % rmv
        return [], 'ror32(%s,%d)' % (rmv, amt), '((%s>>%d)&1)' % (rmv, amt - 1)

    def setr(s, rd, expr, a):
        return 'c->r[%d]=%s;' % (rd, expr)

    def finish_pc(s, a, w, kind, target_expr, always, out):
        """handle write to pc. returns list of statements"""
        st = []
        if kind == 'ret':
            st.append('return;')
        elif kind == 'call':
            st.append('rt_call(c,%s);' % target_expr)   # then fallthrough to a+4 (caller continues)
        else:
            st.append('rt_jump(c,%s); return;' % target_expr)
        return st

    def emit_insn(s, a):
        w = s.w(a)
        cond = w >> 28
        t = (w >> 25) & 7
        L = []   # statements
        def label_ret():
            pass
        stm = []
        npc = a + 4
        kind = None
        if t == 5:
            tgt = (a + 8 + (sx(w & 0xffffff, 24) << 2)) & 0xffffffff
            if (w >> 24) & 1:
                stm.append('c->r[14]=0x%xu; f_%x(c);' % (npc + LOAD, tgt) if s.in_code(tgt) else 'c->r[14]=0x%xu; rt_unknown(c,0x%xu);' % (npc + LOAD, tgt + LOAD))
            else:
                if cond != 14 or True:
                    if s.cur_entry is not None and (tgt in s.cur_set) and not (tgt in s.entries and tgt != s.cur_entry):
                        stm.append('goto L%x;' % tgt)
                    elif s.in_code(tgt):
                        stm.append('f_%x(c); return;' % tgt)
                    else:
                        stm.append('rt_unknown(c,0x%xu); return;' % (tgt + LOAD))
        elif t in (0, 1):
            if (w & 0x0fc000f0) == 0x00000090:  # MUL/MLA
                rd = (w >> 16) & 15; rn = (w >> 12) & 15; rs = (w >> 8) & 15; rm = w & 15
                e = '%s*%s' % (s.reg(rm, a), s.reg(rs, a))
                if (w >> 21) & 1: e += '+%s' % s.reg(rn, a)
                stm.append('{u32 r_=%s; c->r[%d]=r_;%s}' % (e, rd, (' c->N=r_>>31; c->Z=!r_;' if (w >> 20) & 1 else '')))
            elif (w & 0x0fb00ff0) == 0x01000090:  # SWP
                rn = (w >> 16) & 15; rd = (w >> 12) & 15; rm = w & 15; b = (w >> 22) & 1
                stm.append('{u32 ad_=%s; u32 t_=%s; %s; %s}' % (s.reg(rn, a),
                           ('rd8(ad_)' if b else 'rd32(ad_)'),
                           ('wr8(ad_,%s)' % s.reg(rm, a) if b else 'wr32(ad_,%s)' % s.reg(rm, a)),
                           'c->r[%d]=t_;' % rd))
            elif (w & 0x0f8000f0) == 0x00800090 or (w & 0x0e000090) == 0x00000090 and (w & 0x60):
                stm.append('rt_undef(c,0x%xu);' % (a + LOAD))   # halfword/long mul (v4+), not on ARM60
            else:
                op = (w >> 21) & 15; S = (w >> 20) & 1
                if 8 <= op <= 11 and not S:
                    # MRS / MSR
                    if (w & 0x0fbf0fff) == 0x010f0000:
                        stm.append('c->r[%d]=rt_mrs(c);' % ((w >> 12) & 15))
                    elif (w & 0x0db0f000) == 0x0120f000 or (w & 0x0db0f000) == 0x0160f000:
                        pre, v, _ = s.operand2(w, a)
                        stm.extend(pre)
                        stm.append('rt_msr(c,0x%x,%s);' % ((w >> 16) & 15, v))
                    else:
                        stm.append('rt_undef(c,0x%xu);' % (a + LOAD))
                else:
                    stm.extend(s.emit_dp(a, w, op, S))
                    rd = (w >> 12) & 15
                    if rd == 15 and not (8 <= op <= 11):
                        # replace the assignment to r15 by pc write handling
                        stm = s.fix_pc_dp(a, w, stm)
        elif t in (2, 3):
            if t == 3 and (w >> 4) & 1:
                stm.append('rt_undef(c,0x%xu);' % (a + LOAD))
            else:
                stm.extend(s.emit_ldst(a, w))
        elif t == 4:
            stm.extend(s.emit_ldm(a, w))
        elif t == 7 and (w >> 24) & 1:
            stm.append('rt_swi(c,0x%x);' % (w & 0xffffff))
        else:
            stm.append('rt_undef(c,0x%xu);' % (a + LOAD))
        return cond, stm

    def fix_pc_dp(s, a, w, stm):
        blk = stm[-1]
        expr = 'r_'
        kind = s.pc_write_kind(a, w)
        if kind == 'table':
            st, n = s.tablebr[a]
            sw = ['switch(r_){']
            for k in range(n):
                sw.append('case 0x%xu: goto L%x;' % (st + 4 * k + LOAD, st + 4 * k))
            sw.append('default: rt_jump(c,r_); return;}')
            rep = ' '.join(sw)
        else:
            rep = ' '.join(s.finish_pc(a, w, kind, expr, True, stm))
        assert 'c->r[15]=r_;' in blk, blk
        return stm[:-1] + [blk.replace('c->r[15]=r_;', rep)]

    def emit_dp(s, a, w, op, S):
        rn = (w >> 16) & 15; rd = (w >> 12) & 15
        pre, v2, car = s.operand2(w, a)
        out = []
        shreg = (w >> 4) & 1 and not (w >> 25) & 1
        a_ = s.reg(rn, a, shreg)
        logic = op in (0, 1, 8, 9, 12, 13, 14, 15)
        B = v2
        res = None
        if op in (13, 15):
            res = B if op == 13 else '(~%s)' % B
            ex = ['u32 r_=%s;' % res]
        elif op == 0 or op == 8: ex = ['u32 r_=%s&%s;' % (a_, B)]
        elif op == 1 or op == 9: ex = ['u32 r_=%s^%s;' % (a_, B)]
        elif op == 12: ex = ['u32 r_=%s|%s;' % (a_, B)]
        elif op == 14: ex = ['u32 r_=%s&~%s;' % (a_, B)]
        else:
            ex = []
            A, Bv = a_, B
            if op == 3 or op == 7: A, Bv = B, a_   # RSB/RSC: operand order swapped
            ex.append('u32 A_=%s, B_=%s;' % (A, Bv))
            if op in (2, 3, 10):    # SUB RSB CMP
                ex.append('u64 R64=(u64)A_-(u64)B_; u32 r_=(u32)R64;')
                if S: ex.append('c->C=A_>=B_; c->V=((A_^B_)&(A_^r_))>>31;')
            elif op in (4, 11):     # ADD CMN
                ex.append('u64 R64=(u64)A_+(u64)B_; u32 r_=(u32)R64;')
                if S: ex.append('c->C=(u32)(R64>>32); c->V=(~(A_^B_)&(A_^r_))>>31;')
            elif op == 5:           # ADC
                ex.append('u32 cy_=c->C; u64 R64=(u64)A_+(u64)B_+cy_; u32 r_=(u32)R64;')
                if S: ex.append('c->C=(u32)(R64>>32); c->V=(~(A_^B_)&(A_^r_))>>31;')
            else:                   # SBC / RSC
                ex.append('u32 cy_=c->C; u64 R64=(u64)A_-(u64)B_-(1-cy_); u32 r_=(u32)R64;')
                if S: ex.append('c->C=(u32)(R64>>32)==0; c->V=((A_^B_)&(A_^r_))>>31;')
        if S and logic:
            if car is not None and rd != 15:
                ex.append('c->C=%s;' % car)
        if S and not (rd == 15 and op not in (8, 9, 10, 11)):
            ex.append('c->N=r_>>31; c->Z=!r_;')
        if op < 8 or op > 11:
            ex.append('c->r[%d]=r_;' % rd if rd != 15 else 'c->r[15]=r_;')
        out.append('{' + ' '.join(pre + ex) + '}')
        return out

    def emit_ldst(s, a, w):
        I = (w >> 25) & 1; P = (w >> 24) & 1; U = (w >> 23) & 1; B = (w >> 22) & 1; Wb = (w >> 21) & 1; Ld = (w >> 20) & 1
        rn = (w >> 16) & 15; rd = (w >> 12) & 15
        base = s.reg(rn, a)
        if not I:
            off = '%du' % (w & 0xfff)
        else:
            rm = w & 15; typ = (w >> 5) & 3; amt = (w >> 7) & 31
            rmv = s.reg(rm, a)
            if typ == 0: off = '(%s<<%d)' % (rmv, amt) if amt else rmv
            elif typ == 1: off = '(%s>>%d)' % (rmv, amt) if amt else '0u'
            elif typ == 2: off = '((u32)((s32)%s>>%d))' % (rmv, amt if amt else 31) if amt else '((u32)((s32)%s>>31))' % rmv
            else: off = 'ror32(%s,%d)' % (rmv, amt) if amt else '((c->C<<31)|(%s>>1))' % rmv
        sgn = '+' if U else '-'
        o = ['{u32 b_=%s; u32 ad_=b_%s%s;' % (base, sgn, off)]
        eff = 'ad_' if P else 'b_'
        if Ld:
            rdv = 'rd8(%s)' % eff if B else 'rdw(%s)' % eff
            if rd == 15:
                o.append('u32 v_=%s;' % rdv)
            else:
                o.append('u32 v_=%s;' % rdv)
        else:
            val = s.reg(rd, a)
            if rd == 15: val = '0x%xu' % (a + 12 + LOAD)
            o.append('%s(%s,%s);' % ('wr8' if B else 'wr32', eff, val))
        # writeback
        if (not P) or Wb:
            if rn != 15: o.append('c->r[%d]=ad_;' % rn)
        if Ld:
            if rd == 15:
                kind = s.pc_write_kind(a, w)
                if kind == 'tableabs':
                    # ldr pc,[pc,Rm,lsl #2] jump table of absolute addresses
                    o.append('rt_jump(c,v_); return;')
                else:
                    o.extend(s.finish_pc(a, w, kind, 'v_', True, o))
            else:
                o.append('c->r[%d]=v_;' % rd)
        o.append('}')
        return [' '.join(o)]

    def emit_ldm(s, a, w):
        P = (w >> 24) & 1; U = (w >> 23) & 1; Sb = (w >> 22) & 1; Wb = (w >> 21) & 1; Ld = (w >> 20) & 1
        rn = (w >> 16) & 15; rl = w & 0xffff
        n = bin(rl).count('1')
        regs = [i for i in range(16) if rl >> i & 1]
        o = ['{u32 b_=%s;' % s.reg(rn, a)]
        if U: start = '(b_+%d)' % (4 if P else 0)
        else: start = '(b_-%d)' % (4 * n - (0 if P == 0 else 0)) if not P else '(b_-%d)' % (4 * n)
        # compute lowest address
        if U: low = 4 if P else 0; newb = '(b_+%d)' % (4 * n)
        else: low = -4 * n if P else -4 * n + 4; newb = '(b_-%d)' % (4 * n)
        pcw = False
        for k, r in enumerate(regs):
            ad = '(b_%+d)' % (low + 4 * k)
            if Ld:
                if r == 15: o.append('u32 v_=rd32(%s);' % ad)
                else: o.append('c->r[%d]=rd32(%s);' % (r, ad))
            else:
                v = s.reg(r, a) if r != 15 else '0x%xu' % (a + 12 + LOAD)
                o.append('wr32(%s,%s);' % (ad, v))
        if Wb and rn != 15 and not (Ld and (rl >> rn) & 1):
            o.append('c->r[%d]=%s;' % (rn, newb))
        if Ld and (rl & 0x8000):
            kind = s.pc_write_kind(a, w)
            o.extend(s.finish_pc(a, w, kind, 'v_', True, o))
        o.append('}')
        return [' '.join(o)]

    def gen_func(s, entry):
        seen = s.funcs[entry]
        s.cur_entry = entry; s.cur_set = set(k for k, v in seen.items() if v == 1)
        # labels needed: all branch targets (just emit label for every insn that is a target)
        lab = set()
        for a in s.cur_set:
            w = s.w(a)
            if (w >> 25) & 7 == 5 and not (w >> 24) & 1:
                tg = (a + 8 + (sx(w & 0xffffff, 24) << 2)) & 0xffffffff
                if tg in s.cur_set: lab.add(tg)
            if a in s.tables:
                st, n = s.tablebr[a]
                for k in range(n): lab.add(st + 4 * k)
        out = ['void f_%x(Cpu*c){RT_ENTER(c,0x%x);' % (entry, entry)]
        addrs = sorted(s.cur_set)
        # we must emit linear order; non-fallthrough gaps are fine since each insn that can fall through into a
        # non-emitted address gets a goto/return.
        prev = None
        for a in addrs:
            if prev is not None and prev + 4 != a:
                pass
            if a in lab or True:
                out.append('L%x:;' % a if a in lab else '')
            cond, stm = s.emit_insn(a)
            body = ' '.join(stm)
            c_ = CONDS[cond]
            if cond == 14: out.append(body)
            elif c_ == '0': out.append('/*nv*/')
            else: out.append('if(%s){%s}' % (c_, body))
            # fallthrough to next address not present?
            w = s.w(a)
            nxt = a + 4
            if nxt not in s.cur_set:
                # does the insn fall through?
                fall = True
                t = (w >> 25) & 7
                if cond == 14:
                    if t == 5 and not (w >> 24) & 1: fall = False
                    elif s.writes_pc(w) and s.pc_write_kind(a, w) != 'call': fall = False
                if fall:
                    out.append('rt_unknown(c,0x%xu); return;' % (nxt + LOAD) if True else '')
                elif False: pass
            prev = a
        out.append('}')
        return '\n'.join(x for x in out if x)


def main():
    img = Img(sys.argv[1]); outdir = sys.argv[2]
    global LOAD
    if '--load' in sys.argv: LOAD = int(sys.argv[sys.argv.index('--load') + 1], 0)
    os.makedirs(outdir, exist_ok=True)
    r = Recomp(img)
    r.discover()
    print('entries', len(r.entries), 'reloc cands', len(r.reloc_cands), 'code insns', sum(len([1 for v in f.values() if v == 1]) for f in r.funcs.values()))
    # coverage of RO region
    cov = set()
    for f in r.funcs.values():
        for a, v in f.items():
            if v == 1: cov.add(a)
    print('unique insns covered', len(cov), 'of', (img.ro - 0x80) // 4)
    bad = [(e, a) for e, f in r.funcs.items() for a, v in f.items() if v == 'bad']
    print('bad decodes', len(bad), bad[:5])
    # emit
    ents = sorted(r.entries)
    NL = chr(10)
    open(os.path.join(outdir, 'protos.h'), 'w').write('#include "rt.h"' + NL + ''.join('void f_%x(Cpu*c);' % e + NL for e in ents))
    files = []
    cur = []; n = 0; fi = 0
    hdr = '#include "rt.h"\n#include "protos.h"\n'
    for e in ents:
        cur.append(r.gen_func(e)); n += 1
        if n % 150 == 0:
            open(os.path.join(outdir, 'code_%d.c' % fi), 'w').write(hdr + '\n'.join(cur)); files.append('code_%d.c' % fi); fi += 1; cur = []
    if cur:
        open(os.path.join(outdir, 'code_%d.c' % fi), 'w').write(hdr + '\n'.join(cur)); files.append('code_%d.c' % fi)
    with open(os.path.join(outdir, 'functab.c'), 'w') as f:
        f.write(hdr)
        for e in ents: f.write('void f_%x(Cpu*c);\n' % e)
        f.write('const FuncEnt g_functab[]={\n')
        for e in ents: f.write('{0x%xu,f_%x},\n' % (e + LOAD, e))
        f.write('};\nconst int g_nfunc=%d;\n' % len(ents))
    with open(os.path.join(outdir, 'info.h'), 'w') as f:
        f.write('#define IMG_LOAD 0x%xu\n#define IMG_SIZE 0x%xu\n#define IMG_ZI 0x%xu\n#define IMG_ENTRY 0x%xu\n#define IMG_RO 0x%xu\n' % (LOAD, img.size, img.zi, img.entry + LOAD, img.ro))
    # relocated image
    m = bytearray(img.mem)
    for rr in img.relset:
        v = struct.unpack('>I', m[rr:rr + 4])[0] + LOAD
        m[rr:rr + 4] = struct.pack('>I', v & 0xffffffff)
    open(os.path.join(outdir, 'game.img'), 'wb').write(m)
    open(os.path.join(outdir, 'files.txt'), 'w').write('\n'.join(files + ['functab.c']))
    print('files', files)


if __name__ == '__main__':
    main()
