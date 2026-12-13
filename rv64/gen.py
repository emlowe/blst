#!/usr/bin/env python3
"""
Generator for experimental RV64 assembly for blst (BLS12-381).

blst's own assembly is produced by perlasm scripts; this plays the same role
for RISC-V, with one extra twist that matters on an in-order core such as the
SiFive U74: every routine is written as straight-line code over *virtual*
registers (reads like the C reference), and then

  1. scheduled for a dual-issue in-order pipeline (one multiplier port,
     3-cycle multiply), under a register-pressure limit;
  2. register-allocated onto the 28 usable integer registers;
  3. checked by a built-in interpreter against Python big-integer arithmetic.

Because the scheduler only reorders along the true dependency graph, any
schedule it emits computes the same thing as the naive order, so scheduling
heuristics can be tuned on real hardware without risking correctness.

Everything emitted is branch-free with no secret-dependent addresses.

Usage:  gen.py [--selftest] [--window N] [--maxlive N] ... > rv64-asm.S
"""
import argparse
import random
import sys

M64 = (1 << 64) - 1
MULS = ('mul', 'mulhu')

# allocation preference: caller-saved first so small routines need no frame
POOL = (['t%d' % i for i in range(7)] + ['a%d' % i for i in range(8)] +
        ['ra'] + ['s%d' % i for i in range(12)])
CALLEE_SAVED = set(['ra'] + ['s%d' % i for i in range(12)])


class Ins(object):
    __slots__ = ('op', 'dst', 'srcs', 'imm', 'mem')

    def __init__(self, op, dst, srcs, imm=None, mem=None):
        self.op, self.dst, self.srcs, self.imm, self.mem = op, dst, tuple(srcs), imm, mem


class Prog(object):
    """Straight-line SSA program. Arguments arrive in a0.. as virtuals."""

    def __init__(self, name, nargs):
        self.name = name
        self.ins = []
        self.nv = 0
        self.pre = {}
        self.args = []
        for i in range(nargs):
            v = self.new()
            self.pre[v] = 'a%d' % i
            self.args.append(v)
        self.slots = []
        self.ret = None

    def new(self):
        self.nv += 1
        return self.nv - 1

    def e(self, op, srcs, imm=None, mem=None, dst=True):
        d = self.new() if dst else None
        self.ins.append(Ins(op, d, srcs, imm, mem))
        return d

    def mul(self, a, b):   return self.e('mul', [a, b])
    def mulhu(self, a, b): return self.e('mulhu', [a, b])
    def add(self, a, b):   return self.e('add', [a, b])
    def sub(self, a, b):   return self.e('sub', [a, b])
    def sltu(self, a, b):  return self.e('sltu', [a, b])
    def or_(self, a, b):   return self.e('or', [a, b])
    def and_(self, a, b):  return self.e('and', [a, b])
    def xor(self, a, b):   return self.e('xor', [a, b])
    def snez(self, a):     return self.e('sltu', ['zero', a])
    def neg(self, a):      return self.e('sub', ['zero', a])
    def addi(self, a, i):  return self.e('addi', [a], i)
    def andi(self, a, i):  return self.e('andi', [a], i)
    def slli(self, a, i):  return self.e('slli', [a], i)
    def srli(self, a, i):  return self.e('srli', [a], i)
    def sll(self, a, b):   return self.e('sll', [a, b])
    def srl(self, a, b):   return self.e('srl', [a, b])

    def ld(self, base, off, mem='in'):
        return self.e('ld', [base], off, mem)

    def sd(self, val, base, off, mem='out'):
        self.e('sd', [val, base], off, mem, dst=False)

    def spill(self, v, slot):
        if slot not in self.slots:
            self.slots.append(slot)
        self.e('sd', [v, 'sp'], slot, ('stk', slot), dst=False)

    def reload(self, slot):
        return self.e('ld', ['sp'], slot, ('stk', slot))


# --------------------------------------------------------------------------
# scheduling
# --------------------------------------------------------------------------
class Tune(object):
    window = 16      # how far ahead of the oldest unscheduled op we may look
    maxlive = 28     # registers available to the body
    lat_mul = 3
    lat_ld = 3
    reserve = 2      # registers only the oldest pending op may claim
    reorder = True


def virt(srcs):
    return set(s for s in srcs if isinstance(s, int))


def schedule(prog, tune):
    ins = prog.ins
    n = len(ins)
    defidx = {}
    preds = [set() for _ in range(n)]
    in_loads, out_stores = [], []
    slot_store, slot_loads = {}, {}
    for i, x in enumerate(ins):
        for s in virt(x.srcs):
            if s in defidx:
                preds[i].add(defidx[s])
        if x.mem == 'in':
            preds[i].update(out_stores)
            in_loads.append(i)
        elif x.mem == 'out':
            # the destination may alias any input: keep it behind every earlier
            # input load (and later input loads behind it, above)
            preds[i].update(in_loads)
            preds[i].update(out_stores)
            out_stores.append(i)
        elif x.mem is not None:
            slot = x.mem[1]
            if x.op == 'ld':
                if slot in slot_store:
                    preds[i].add(slot_store[slot])
                slot_loads.setdefault(slot, []).append(i)
            else:
                preds[i].update(slot_loads.get(slot, []))
                if slot in slot_store:
                    preds[i].add(slot_store[slot])
                slot_store[slot] = i
                slot_loads[slot] = []
        if x.dst is not None:
            defidx[x.dst] = i

    if not tune.reorder:
        return list(range(n))

    def lat(i):
        op = ins[i].op
        return tune.lat_mul if op in MULS else tune.lat_ld if op == 'ld' else 1

    succs = [[] for _ in range(n)]
    for i in range(n):
        for p in preds[i]:
            succs[p].append(i)
    prio = [0] * n
    for i in range(n - 1, -1, -1):
        prio[i] = lat(i) + max([prio[s] for s in succs[i]] or [0])

    users = {}
    for x in ins:
        for s in virt(x.srcs):
            users[s] = users.get(s, 0) + 1
    rem = dict(users)
    live = set(v for v in prog.pre if users.get(v, 0))

    done = {}
    remaining = list(range(n))
    order = []
    cycle = 0
    idle = 0
    while remaining:
        cand = [i for i in remaining[:tune.window]
                if all(p in done and done[p] <= cycle for p in preds[i])]
        cand.sort(key=lambda i: (-prio[i], i))
        picked = []
        nmul = 0
        for i in cand:
            if len(picked) == 2:
                break
            x = ins[i]
            if x.op in MULS:
                if nmul:
                    continue
            vs = virt(x.srcs)
            frees = [v for v in vs if rem[v] == 1]
            alloc = 1 if x.dst is not None else 0
            # Younger ops must leave a few registers free so the oldest pending
            # op can always make progress (otherwise speculatively issued
            # multiplies can fill every register and wedge the schedule).
            limit = tune.maxlive if i == remaining[0] else tune.maxlive - tune.reserve
            if alloc and len(live) - len(frees) + alloc > limit:
                continue
            for v in vs:
                rem[v] -= 1
                if rem[v] == 0:
                    live.discard(v)
            if alloc and users.get(x.dst, 0):
                live.add(x.dst)
            if x.op in MULS:
                nmul += 1
            done[i] = cycle + lat(i)
            picked.append(i)
        if picked:
            idle = 0
            for i in picked:
                remaining.remove(i)
                order.append(i)
        else:
            idle += 1
            if idle > 8:
                raise RuntimeError('%s: scheduler wedged (register pressure) at %d/%d'
                                   % (prog.name, len(order), n))
        cycle += 1
    prog.cycles = cycle
    return order


# --------------------------------------------------------------------------
# register allocation
# --------------------------------------------------------------------------
def allocate(prog, order):
    ins = prog.ins
    users = {}
    for x in ins:
        for s in virt(x.srcs):
            users[s] = users.get(s, 0) + 1
    rem = dict(users)
    loc = dict(prog.pre)
    free = [r for r in POOL if r not in prog.pre.values()]
    for v, r in prog.pre.items():
        if not users.get(v, 0) and v != prog.ret:
            free.append(r)
    used = set()

    def take():
        if not free:
            raise RuntimeError('%s: out of registers' % prog.name)
        r = min(free, key=POOL.index)
        free.remove(r)
        used.add(r)
        return r

    out = []
    for i in order:
        x = ins[i]
        srcs = [loc[s] if isinstance(s, int) else s for s in x.srcs]
        for v in virt(x.srcs):
            rem[v] -= 1
            if rem[v] == 0 and v != prog.ret:
                free.append(loc[v])
        rd = None
        if x.dst is not None:
            rd = take()
            loc[x.dst] = rd
            if not users.get(x.dst, 0) and x.dst != prog.ret:
                free.append(rd)
        out.append((x.op, rd, srcs, x.imm, x.mem))
    retreg = loc[prog.ret] if prog.ret is not None else None
    return out, sorted(used & CALLEE_SAVED, key=POOL.index), retreg


# --------------------------------------------------------------------------
# emission
# --------------------------------------------------------------------------
def frame(prog, saved):
    nslots = len(saved) + len(prog.slots)
    size = (8 * nslots + 15) & ~15
    off = {}
    for k, r in enumerate(saved):
        off[r] = 8 * k
    for k, s in enumerate(prog.slots):
        off[('slot', s)] = 8 * (len(saved) + k)
    return size, off


def fmt(op, rd, srcs, imm, mem, off):
    if op == 'ld':
        o = off[('slot', imm)] if mem not in ('in', 'out') else imm
        return 'ld\t%s, %d(%s)' % (rd, o, srcs[0])
    if op == 'sd':
        o = off[('slot', imm)] if mem not in ('in', 'out') else imm
        return 'sd\t%s, %d(%s)' % (srcs[0], o, srcs[1])
    if op in ('addi', 'andi', 'slli', 'srli'):
        return '%s\t%s, %s, %d' % (op, rd, srcs[0], imm)
    return '%s\t%s, %s, %s' % (op, rd, srcs[0], srcs[1])


def dce(prog):
    """Drop instructions whose result is never used (e.g. the carry out of
    the top limb when the building blocks are composed)."""
    while True:
        used = set()
        for x in prog.ins:
            used.update(virt(x.srcs))
        keep = [x for x in prog.ins
                if x.dst is None or x.dst in used or x.dst == prog.ret]
        if len(keep) == len(prog.ins):
            return
        prog.ins = keep


def plan(prog, tune):
    """Schedule under several register budgets and keep the cheapest: 15 live
    values means caller-saved registers only, i.e. no stack frame at all."""
    best = None
    tries = [(ml, tune.window) for ml in (15, 17, 19, 22, 25, tune.maxlive) if ml <= tune.maxlive]
    tries += [(tune.maxlive, w) for w in (8, 4, 2) if w < tune.window]
    for ml, w in tries if tune.reorder else [(tune.maxlive, tune.window)]:
        t = Tune()
        t.__dict__.update(tune.__dict__)
        t.maxlive, t.window = ml, w
        try:
            order = schedule(prog, t)
            phys, saved, retreg = allocate(prog, order)
        except RuntimeError:
            continue
        cost = getattr(prog, 'cycles', 0) + len(saved) + (1 if saved or prog.slots else 0)
        if best is None or cost < best[0]:
            best = (cost, phys, saved, retreg, prog.cycles if tune.reorder else 0)
        if w < tune.window:
            break
    if best is None:
        t = Tune()
        t.__dict__.update(tune.__dict__)
        t.reorder = False
        phys, saved, retreg = allocate(prog, schedule(prog, t))
        best = (0, phys, saved, retreg, 0)
    prog.cycles = best[4]
    return best[1], best[2], best[3]


def emit(prog, tune, aliases=()):
    dce(prog)
    phys, saved, retreg = plan(prog, tune)
    size, off = frame(prog, saved)
    L = []
    for nm in (prog.name,) + tuple(aliases):
        L.append('.globl\t%s' % nm)
        L.append('.hidden\t%s' % nm)
        L.append('.type\t%s, @function' % nm)
    L.append('.balign\t16')
    for nm in (prog.name,) + tuple(aliases):
        L.append('%s:' % nm)
    if size:
        L.append('\taddi\tsp, sp, -%d' % size)
        for r in saved:
            L.append('\tsd\t%s, %d(sp)' % (r, off[r]))
    for p in phys:
        L.append('\t' + fmt(*p, off=off))
    if retreg is not None and retreg != 'a0':
        L.append('\tmv\ta0, %s' % retreg)
    if size:
        for r in saved:
            L.append('\tld\t%s, %d(sp)' % (r, off[r]))
        L.append('\taddi\tsp, sp, %d' % size)
    L.append('\tret')
    L.append('.size\t%s, .-%s' % (prog.name, prog.name))
    L.append('')
    prog.phys, prog.off, prog.retreg = phys, off, retreg
    prog.ninsn = len(phys) + 2 * len(saved) + (2 if size else 0) + 1
    return '\n'.join(L)


# --------------------------------------------------------------------------
# interpreter (runs the register-allocated body)
# --------------------------------------------------------------------------
SP = 0x7000000


def run(prog, argvals, mem):
    regs = {'zero': 0, 'sp': SP}
    for i, v in enumerate(argvals):
        regs['a%d' % i] = v & M64
    for op, rd, srcs, imm, m in prog.phys:
        g = [regs[s] for s in srcs]
        if op == 'ld':
            o = prog.off[('slot', imm)] if m not in ('in', 'out') else imm
            r = mem[g[0] + o]
        elif op == 'sd':
            o = prog.off[('slot', imm)] if m not in ('in', 'out') else imm
            mem[g[1] + o] = g[0]
            continue
        elif op == 'mul':   r = (g[0] * g[1]) & M64
        elif op == 'mulhu': r = (g[0] * g[1]) >> 64
        elif op == 'add':   r = (g[0] + g[1]) & M64
        elif op == 'sub':   r = (g[0] - g[1]) & M64
        elif op == 'sltu':  r = int(g[0] < g[1])
        elif op == 'or':    r = g[0] | g[1]
        elif op == 'and':   r = g[0] & g[1]
        elif op == 'xor':   r = g[0] ^ g[1]
        elif op == 'addi':  r = (g[0] + imm) & M64
        elif op == 'andi':  r = g[0] & (imm & M64)
        elif op == 'slli':  r = (g[0] << imm) & M64
        elif op == 'srli':  r = g[0] >> imm
        elif op == 'sll':   r = (g[0] << (g[1] & 63)) & M64
        elif op == 'srl':   r = g[0] >> (g[1] & 63)
        else:
            raise ValueError(op)
        regs[rd] = r
    return regs[prog.retreg] if prog.retreg else None


def put(mem, addr, val, n):
    for i in range(n):
        mem[addr + 8 * i] = (val >> (64 * i)) & M64


def get(mem, addr, n):
    return sum(mem[addr + 8 * i] << (64 * i) for i in range(n))


# --------------------------------------------------------------------------
# building blocks
# --------------------------------------------------------------------------
def load(p, ptr, n, off=0):
    return [p.ld(ptr, off + 8 * i) for i in range(n)]


class Lazy(object):
    """An n-limb operand that is (re)loaded at each use.  Small routines are
    short of registers, not of load slots, so this keeps them frame-free."""

    def __init__(self, p, ptr, n, off=0):
        self.p, self.ptr, self.n, self.off = p, ptr, n, off

    def __len__(self):
        return self.n

    def __getitem__(self, i):
        return self.p.ld(self.ptr, self.off + 8 * i)

    def __iter__(self):
        for i in range(self.n):
            yield self[i]


def store(p, ptr, vals, off=0):
    for i, v in enumerate(vals):
        p.sd(v, ptr, off + 8 * i)


def add_c(p, a, b, c):
    """a + b + c -> (sum, carry); c is a 0/1 virtual or None."""
    s = p.add(a, b)
    f = p.sltu(s, b)
    if c is None:
        return s, f
    s2 = p.add(s, c)
    f2 = p.sltu(s2, c)
    return s2, p.or_(f, f2)


def sub_b(p, a, b, c):
    """a - b - c -> (diff, borrow)."""
    d = p.sub(a, b)
    f = p.sltu(a, b)
    if c is None:
        return d, f
    f2 = p.sltu(d, c)
    d2 = p.sub(d, c)
    return d2, p.or_(f, f2)


def add_n(p, A, B, c=None):
    R = []
    for a, b in zip(A, B):
        s, c = add_c(p, a, b, c)
        R.append(s)
    return R, c


def sub_n(p, A, B, c=None):
    R = []
    for a, b in zip(A, B):
        d, c = sub_b(p, a, b, c)
        R.append(d)
    return R, c


def select(p, mask, X, Y):
    """mask all-ones -> X, mask zero -> Y."""
    return [p.xor(y, p.and_(p.xor(x, y), mask)) for x, y in zip(X, Y)]


def reduce_once(p, T, top, Pm):
    """Conditional subtraction: T (+ top*2^(64n)) in [0, 2p) -> [0, p)."""
    D, borrow = sub_n(p, T, Pm)
    mask = p.sub(top, borrow) if top is not None else p.neg(borrow)
    return select(p, mask, T, D)


def mac(p, a, b, t, c):
    """(hi, lo) = a*b + t + c.  `c` is the late-arriving carry word: the only
    loop-carried path is add -> sltu -> add."""
    lo = p.mul(a, b)
    hi = p.mulhu(a, b)
    if t is not None:
        lo = p.add(lo, t)
        hi = p.add(hi, p.sltu(lo, t))
    if c is not None:
        lo = p.add(lo, c)
        hi = p.add(hi, p.sltu(lo, c))
    return hi, lo


def mont_row_reduce(p, T, ca, top, Pm, n0):
    """T + ca*2^(64n) + top*2^(64(n+1)), add m*p and shift one limb down."""
    n = len(T)
    m = p.mul(T[0], n0)
    # low word of m*p[0] + T[0] is zero by construction; its carry is T[0]!=0
    cp = p.add(p.mulhu(Pm[0], m), p.snez(T[0]))
    R = []
    for i in range(1, n):
        cp, x = mac(p, Pm[i], m, T[i], cp)
        R.append(x)
    x = p.add(ca, cp)
    f = p.sltu(x, cp)
    if top is not None:
        x2 = p.add(x, top)
        f = p.add(f, p.sltu(x2, top))
        x = x2
    R.append(x)
    return R, f


# --------------------------------------------------------------------------
# routines
# --------------------------------------------------------------------------
def dbl_n(p, A):
    """2*A -> (limbs, carry-out bit)."""
    T = [p.slli(A[0], 1)]
    for i in range(1, len(A)):
        T.append(p.or_(p.slli(A[i], 1), p.srli(A[i - 1], 63)))
    return T, p.srli(A[-1], 63)


def mul_n(p, A, B):
    """Schoolbook product, 2n limbs."""
    n = len(A)
    out, T = [], None
    for j in range(n):
        ca, X = None, []
        for i in range(n):
            ca, x = mac(p, A[i], B[j], T[i] if T else None, ca)
            X.append(x)
        out.append(X[0])
        T = X[1:] + [ca]
    return out + T


def sqr_n(p, A):
    """Square: off-diagonal products once, doubled by shifting, plus the
    diagonal.  21 multiply pairs instead of 36 for n = 6."""
    n = len(A)
    W = [None] * (2 * n)
    for i in range(n - 1):
        ca = None
        for j in range(i + 1, n):
            ca, W[i + j] = mac(p, A[i], A[j], W[i + j], ca)
        W[i + n] = ca
    D = [None] * (2 * n)
    D[1] = p.slli(W[1], 1)
    for k in range(2, 2 * n - 1):
        D[k] = p.or_(p.slli(W[k], 1), p.srli(W[k - 1], 63))
    D[2 * n - 1] = p.srli(W[2 * n - 2], 63)
    out, c = [], None
    for i in range(n):
        lo = p.mul(A[i], A[i])
        hi = p.mulhu(A[i], A[i])
        if i == 0:
            out.append(lo)
        else:
            s, c = add_c(p, lo, D[2 * i], c)
            out.append(s)
        s, c = add_c(p, hi, D[2 * i + 1], c)
        out.append(s)
    return out


def redc_rows(p, T, Pm, n0):
    """n rounds of T = (T + m*p) / 2^64."""
    n = len(T)
    for _ in range(n):
        m = p.mul(T[0], n0)
        cp = p.add(p.mulhu(Pm[0], m), p.snez(T[0]))
        R = []
        for i in range(1, n):
            cp, x = mac(p, Pm[i], m, T[i], cp)
            R.append(x)
        R.append(cp)
        T = R
    return T


def gen_add_mod(name, n):
    p = Prog(name, 4)
    rp, ap, bp, pp = p.args
    T, c = add_n(p, Lazy(p, ap, n), Lazy(p, bp, n))
    store(p, rp, reduce_once(p, T, c, Lazy(p, pp, n)))
    return p


def gen_sub_mod(name, n):
    p = Prog(name, 4)
    rp, ap, bp, pp = p.args
    D, bw = sub_n(p, Lazy(p, ap, n), Lazy(p, bp, n))
    mask = p.neg(bw)
    R, _ = add_n(p, D, [p.and_(x, mask) for x in Lazy(p, pp, n)])
    store(p, rp, R)
    return p


def gen_mul_by_3(name, n):
    p = Prog(name, 3)
    rp, ap, pp = p.args
    Pm = Lazy(p, pp, n)
    T, c = dbl_n(p, load(p, ap, n))
    two = reduce_once(p, T, c, Pm)
    S, c = add_n(p, Lazy(p, ap, n), two)
    store(p, rp, reduce_once(p, S, c, Pm))
    return p


def gen_mul_by_8(name, n):
    p = Prog(name, 3)
    rp, ap, pp = p.args
    A, Pm = load(p, ap, n), Lazy(p, pp, n)
    for _ in range(3):
        T, c = dbl_n(p, A)
        A = reduce_once(p, T, c, Pm)
    store(p, rp, A)
    return p


def gen_cneg(name, n):
    p = Prog(name, 4)
    rp, ap, flag, pp = p.args
    A, Pm = load(p, ap, n), Lazy(p, pp, n)
    D, _ = sub_n(p, Pm, A)
    nz = A[0]
    for x in A[1:]:
        nz = p.or_(nz, x)
    mask = p.neg(p.and_(flag, p.snez(nz)))
    store(p, rp, select(p, mask, D, A))
    return p


def gen_mul(name, n):
    p = Prog(name, 3)
    rp, ap, bp = p.args
    store(p, rp, mul_n(p, load(p, ap, n), load(p, bp, n)))
    return p


def gen_sqr(name, n):
    p = Prog(name, 2)
    rp, ap = p.args
    store(p, rp, sqr_n(p, load(p, ap, n)))
    return p


def gen_redc(name, n):
    p = Prog(name, 4)
    rp, ap, pp, n0 = p.args
    Pm = load(p, pp, n)
    T = redc_rows(p, load(p, ap, n), Pm, n0)
    S, c = add_n(p, load(p, ap, n, 8 * n), T)
    store(p, rp, reduce_once(p, S, c, Pm))
    return p


def gen_from_mont(name, n):
    p = Prog(name, 4)
    rp, ap, pp, n0 = p.args
    Pm = load(p, pp, n)
    T = redc_rows(p, load(p, ap, n), Pm, n0)
    store(p, rp, reduce_once(p, T, None, Pm))
    return p


def gen_sqr_mont(name, n):
    """void name(ret, a, p, n0): dedicated squaring + Montgomery reduction."""
    p = Prog(name, 4)
    rp, ap, pp, n0 = p.args
    p.spill(rp, 'rp')
    W = sqr_n(p, load(p, ap, n))
    Pm = load(p, pp, n)
    T = redc_rows(p, W[:n], Pm, n0)
    S, c = add_n(p, W[n:], T)
    store(p, p.reload('rp'), reduce_once(p, S, c, Pm))
    return p


def gen_add_x2(name, n):
    """Double-width add, upper half reduced mod p (lazy-reduction helper)."""
    p = Prog(name, 4)
    rp, ap, bp, pp = p.args
    L, c = add_n(p, Lazy(p, ap, n), Lazy(p, bp, n))
    store(p, rp, L)
    H, c = add_n(p, Lazy(p, ap, n, 8 * n), Lazy(p, bp, n, 8 * n), c)
    store(p, rp, reduce_once(p, H, c, Lazy(p, pp, n)), 8 * n)
    return p


def gen_sub_x2(name, n):
    p = Prog(name, 4)
    rp, ap, bp, pp = p.args
    L, bw = sub_n(p, Lazy(p, ap, n), Lazy(p, bp, n))
    store(p, rp, L)
    H, bw = sub_n(p, Lazy(p, ap, n, 8 * n), Lazy(p, bp, n, 8 * n), bw)
    mask = p.neg(bw)
    R, _ = add_n(p, H, [p.and_(x, mask) for x in Lazy(p, pp, n)])
    store(p, rp, R, 8 * n)
    return p


# --------------------------------------------------------------------------
# self-tests against Python integers
# --------------------------------------------------------------------------
MODS = {6: 0x1a0111ea397fe69a4b1ba7b6434bacd764774b84f38512bf6730d2a0f6b0f6241eabfffeb153ffffb9feffffffffaaab,
        4: 0x73eda753299d7d483339d80809a1d80553bda402fffe5bfeffffffff00000001}


def rnd_mod(rnd, n, it):
    if it % 3 == 0:
        return MODS[n]
    return rnd.getrandbits(64 * n) | 1 | (1 << (64 * n - 1 - rnd.randrange(3)))


def rnd_val(rnd, m, it, k):
    """Values below m with a bias towards carry-chain corner cases."""
    c = (it // k) % 6
    if c == 0: return 0
    if c == 1: return m - 1
    if c == 2: return rnd.randrange(m) | (M64 << (64 * rnd.randrange(4))) if m >> 255 else 1
    if c == 3: return rnd.randrange(m) & ~(M64 << (64 * rnd.randrange(4)))
    return rnd.randrange(m)


def check(prog, it, got, want):
    assert got == want, '%s mismatch it=%d\n got=%x\n want=%x' % (prog.name, it, got, want)


def test_binop(prog, n, rnd, fn, iters=400):
    for it in range(iters):
        m = rnd_mod(rnd, n, it)
        a = rnd_val(rnd, m, it, 1) % m
        b = rnd_val(rnd, m, it, 6) % m
        mem = {}
        put(mem, 0x1000, a, n); put(mem, 0x2000, b, n); put(mem, 0x3000, m, n)
        rp = (0x1000, 0x2000, 0x4000)[it % 3]
        if it % 5 == 4:
            b = a; put(mem, 0x2000, b, n)
        run(prog, [rp, 0x1000, 0x2000, 0x3000], mem)
        check(prog, it, get(mem, rp, n), fn(a, b, m))


def test_unop(prog, n, rnd, fn, iters=400):
    for it in range(iters):
        m = rnd_mod(rnd, n, it)
        a = rnd_val(rnd, m, it, 1) % m
        mem = {}
        put(mem, 0x1000, a, n); put(mem, 0x3000, m, n)
        rp = (0x1000, 0x4000)[it % 2]
        run(prog, [rp, 0x1000, 0x3000], mem)
        check(prog, it, get(mem, rp, n), fn(a, m))


def test_cneg(prog, n, rnd, iters=400):
    for it in range(iters):
        m = rnd_mod(rnd, n, it)
        a = rnd_val(rnd, m, it, 1) % m
        flag = (it // 6) & 1
        mem = {}
        put(mem, 0x1000, a, n); put(mem, 0x3000, m, n)
        rp = (0x1000, 0x4000)[it % 2]
        run(prog, [rp, 0x1000, flag, 0x3000], mem)
        check(prog, it, get(mem, rp, n), (m - a) % m if flag else a)


def test_mul(prog, n, rnd, sqr=False, iters=300):
    top = 1 << (64 * n)
    for it in range(iters):
        a = rnd_val(rnd, top, it, 1)
        b = a if sqr else rnd_val(rnd, top, it, 6)
        mem = {}
        put(mem, 0x1000, a, n); put(mem, 0x2000, b, n)
        run(prog, [0x4000, 0x1000] + ([] if sqr else [0x2000]), mem)
        check(prog, it, get(mem, 0x4000, 2 * n), a * b)


def test_redc(prog, n, rnd, wide=True, iters=300):
    R = 1 << (64 * n)
    for it in range(iters):
        m = rnd_mod(rnd, n, it)
        n0 = (-pow(m, -1, 1 << 64)) & M64
        a = rnd_val(rnd, m * R if wide else R, it, 1)
        if not wide and it % 4 == 1:
            a = rnd.randrange(m)
        mem = {}
        put(mem, 0x1000, a, 2 * n if wide else n); put(mem, 0x3000, m, n)
        rp = (0x1000, 0x4000)[it % 2]
        run(prog, [rp, 0x1000, 0x3000, n0], mem)
        check(prog, it, get(mem, rp, n), a * pow(R, -1, m) % m)


def test_sqr_mont(prog, n, rnd, iters=300):
    R = 1 << (64 * n)
    for it in range(iters):
        m = rnd_mod(rnd, n, it)
        n0 = (-pow(m, -1, 1 << 64)) & M64
        a = rnd_val(rnd, m, it, 1) % m
        mem = {}
        put(mem, 0x1000, a, n); put(mem, 0x3000, m, n)
        rp = (0x1000, 0x4000)[it % 2]
        run(prog, [rp, 0x1000, 0x3000, n0], mem)
        check(prog, it, get(mem, rp, n), a * a * pow(R, -1, m) % m)


def test_x2(prog, n, rnd, sub, iters=400):
    R = 1 << (64 * n)
    for it in range(iters):
        m = rnd_mod(rnd, n, it)
        a = rnd_val(rnd, m * R, it, 1) % (m * R)
        b = rnd_val(rnd, m * R, it, 6) % (m * R)
        mem = {}
        put(mem, 0x1000, a, 2 * n); put(mem, 0x2000, b, 2 * n); put(mem, 0x3000, m, n)
        rp = (0x1000, 0x2000, 0x4000)[it % 3]
        if it % 5 == 4:
            b = a; put(mem, 0x2000, b, 2 * n)
        run(prog, [rp, 0x1000, 0x2000, 0x3000], mem)
        check(prog, it, get(mem, rp, 2 * n), ((a - b) if sub else (a + b)) % (m * R))



def gen_mul_mont(name, n, opts):
    """void name(ret, a, b, p, n0) -- interleaved (CIOS) Montgomery multiply."""
    p = Prog(name, 5)
    rp, ap, bp, pp, n0 = p.args
    p.spill(rp, 'rp')
    if opts.get('spill_n0', True):
        p.spill(n0, 'n0')
    if opts.get('spill_bp', False):
        p.spill(bp, 'bp')
    a_mem = opts.get('a_from_mem', False)
    A = None if a_mem else load(p, ap, n)
    Pm = load(p, pp, n)
    T, top = None, None
    for j in range(n):
        bptr = p.reload('bp') if opts.get('spill_bp', False) else bp
        bj = p.ld(bptr, 8 * j)
        ca = None
        R = []
        for i in range(n):
            ai = p.ld(ap, 8 * i) if a_mem else A[i]
            ca, x = mac(p, ai, bj, T[i] if T else None, ca)
            R.append(x)
        nn = p.reload('n0') if opts.get('spill_n0', True) else n0
        T, top = mont_row_reduce(p, R, ca, top, Pm, nn)
    R = reduce_once(p, T, top, Pm)
    store(p, p.reload('rp'), R)
    return p


def test_mul_mont(prog, n, rnd, iters=300):
    R = 1 << (64 * n)
    mods = {6: 0x1a0111ea397fe69a4b1ba7b6434bacd764774b84f38512bf6730d2a0f6b0f6241eabfffeb153ffffb9feffffffffaaab,
            4: 0x73eda753299d7d483339d80809a1d80553bda402fffe5bfeffffffff00000001}
    for it in range(iters):
        if it % 3 == 0:
            m = mods[n]
        else:
            m = rnd.getrandbits(64 * n) | 1 | (1 << (64 * n - 1 - rnd.randrange(3)))
        n0 = (-pow(m, -1, 1 << 64)) & M64
        k = it % 7
        b = rnd.randrange(m)
        a = rnd.randrange(m)
        if k == 1: a = R - 1                        # unreduced, as blst_fp_from_bendian feeds
        if k == 2: a = rnd.getrandbits(64 * n)
        if k == 3: a, b = m - 1, m - 1
        if k == 4: a, b = 0, m - 1
        if k == 5: a = R - 1; b = m - 1
        if k == 6: a = (R - 1) ^ (M64 << (64 * rnd.randrange(n))); b = b | M64
        if b >= m: b = m - 1
        mem = {}
        put(mem, 0x1000, a, n); put(mem, 0x2000, b, n); put(mem, 0x3000, m, n)
        rp = (0x1000, 0x2000, 0x4000)[it % 3]       # exercise ret aliasing a / b
        run(prog, [rp, 0x1000, 0x2000, 0x3000, n0], mem)
        want = a * b * pow(R, -1, m) % m
        got = get(mem, rp, n)
        assert got == want, '%s mismatch it=%d\n a=%x\n b=%x\n got=%x\n want=%x' % (prog.name, it, a, b, got, want)


ROUTINES = []


def build(opts):
    R = []

    def add(prog, test, aliases=()):
        R.append((prog, test, aliases))

    add(gen_mul_mont('mul_mont_384', 6, opts), lambda pr, r: test_mul_mont(pr, 6, r))
    add(gen_sqr_mont('sqr_mont_384', 6), lambda pr, r: test_sqr_mont(pr, 6, r))
    add(gen_mul_mont('mul_mont_sparse_256', 4, opts), lambda pr, r: test_mul_mont(pr, 4, r))
    add(gen_sqr_mont('sqr_mont_sparse_256', 4), lambda pr, r: test_sqr_mont(pr, 4, r))
    add(gen_mul('mul_384', 6), lambda pr, r: test_mul(pr, 6, r))
    add(gen_sqr('sqr_384', 6), lambda pr, r: test_mul(pr, 6, r, sqr=True))
    add(gen_redc('redc_mont_384', 6), lambda pr, r: test_redc(pr, 6, r))
    add(gen_from_mont('from_mont_384', 6), lambda pr, r: test_redc(pr, 6, r, wide=False))
    add(gen_redc('redc_mont_256', 4), lambda pr, r: test_redc(pr, 4, r))
    add(gen_from_mont('from_mont_256', 4), lambda pr, r: test_redc(pr, 4, r, wide=False))
    add(gen_add_x2('add_mod_384x384', 6), lambda pr, r: test_x2(pr, 6, r, False))
    add(gen_sub_x2('sub_mod_384x384', 6), lambda pr, r: test_x2(pr, 6, r, True))
    for n, bits in ((6, 384), (4, 256)):
        add(gen_add_mod('add_mod_%d' % bits, n),
            lambda pr, r, n=n: test_binop(pr, n, r, lambda a, b, m: (a + b) % m))
        add(gen_sub_mod('sub_mod_%d' % bits, n),
            lambda pr, r, n=n: test_binop(pr, n, r, lambda a, b, m: (a - b) % m))
        add(gen_mul_by_3('mul_by_3_mod_%d' % bits, n),
            lambda pr, r, n=n: test_unop(pr, n, r, lambda a, m: 3 * a % m))
        add(gen_cneg('cneg_mod_%d' % bits, n), lambda pr, r, n=n: test_cneg(pr, n, r))
    add(gen_mul_by_8('mul_by_8_mod_384', 6),
        lambda pr, r: test_unop(pr, 6, r, lambda a, m: 8 * a % m))
    ROUTINES[:] = R


HEADER = """\
/*
 * Experimental RV64GC assembly for blst -- generated by rv64/gen.py, do not edit.
 * Tuned for SiFive U74 (dual-issue, in-order). Branch-free, constant-time
 * provided the core's multiplier is (the U74's is a fixed 3-cycle pipeline).
 */
#if defined(__riscv) && __riscv_xlen == 64
\t.text
\t.option\tnorvc
"""

TAIL = """\
\t.section\t.note.GNU-stack,"",@progbits
#endif
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--selftest', action='store_true')
    ap.add_argument('--window', type=int, default=Tune.window)
    ap.add_argument('--maxlive', type=int, default=Tune.maxlive)
    ap.add_argument('--lat-mul', type=int, default=Tune.lat_mul)
    ap.add_argument('--lat-ld', type=int, default=Tune.lat_ld)
    ap.add_argument('--no-reorder', action='store_true')
    ap.add_argument('--reserve', type=int, default=Tune.reserve)
    ap.add_argument('--keep-n0', action='store_true')
    ap.add_argument('--spill-bp', action='store_true')
    ap.add_argument('--a-from-mem', action='store_true')
    ap.add_argument('--stats', action='store_true')
    a = ap.parse_args()
    tune = Tune()
    tune.window, tune.maxlive = a.window, a.maxlive
    tune.lat_mul, tune.lat_ld = a.lat_mul, a.lat_ld
    tune.reorder, tune.reserve = not a.no_reorder, a.reserve
    opts = {'spill_n0': not a.keep_n0, 'spill_bp': a.spill_bp, 'a_from_mem': a.a_from_mem}
    build(opts)
    out = [HEADER]
    rnd = random.Random(1)
    for prog, test, aliases in ROUTINES:
        out.append(emit(prog, tune, aliases))
        if a.stats:
            sys.stderr.write('%-24s %4d insns, model %4d cycles\n'
                             % (prog.name, prog.ninsn, getattr(prog, 'cycles', 0)))
        if a.selftest and test:
            test(prog, rnd)
    out.append(TAIL)
    if a.selftest:
        sys.stderr.write('selftest ok\n')
    sys.stdout.write('\n'.join(out))


if __name__ == '__main__':
    main()
