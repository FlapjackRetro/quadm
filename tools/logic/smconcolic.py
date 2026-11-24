"""
Concolic exploration of rule functions written as ordinary Python (used for VARIA's Super Metroid
logic, see extract_sm.py).

A rule runs against real game-logic code, but every question it asks about the inventory goes to
an Oracle: "have X?", "is a linear sum of item counts >= t?", or "does helper H pass at
difficulty <= d?". Each new question is a branch point. explore() re-runs the rule for every
consistent sequence of answers (depth first) and returns, per path, the questions answered "yes"
and the rule's result. Answers that follow from earlier ones (a count already known to be >= 5
is >= 3) are forced rather than branched, and nonlinear arithmetic pins one factor to exact
values.
"""
from __future__ import annotations
import math

COUNT_MAX = {}  # filled by the caller: count item -> max held


def _bounds(terms):
    lo = hi = 0
    for name, c in terms.items():
        top = COUNT_MAX.get(name, 0)
        lo += min(0, c * top)
        hi += max(0, c * top)
    return lo, hi


class SymInt:
    __slots__ = ("terms", "const", "oracle")

    def __init__(self, oracle, terms, const=0):
        self.oracle, self.terms, self.const = oracle, dict(terms), const

    def _lin(self, o):
        if isinstance(o, SymInt):
            return o.terms, o.const
        if isinstance(o, (int, float)):
            return {}, o
        return NotImplemented

    def __add__(self, o):
        lin = self._lin(o)
        if lin is NotImplemented:
            return NotImplemented
        t = dict(self.terms)
        for k, v in lin[0].items():
            t[k] = t.get(k, 0) + v
        return SymInt(self.oracle, {k: v for k, v in t.items() if v}, self.const + lin[1])

    __radd__ = __add__

    def __neg__(self):
        return SymInt(self.oracle, {k: -v for k, v in self.terms.items()}, -self.const)

    def __sub__(self, o):
        lin = self._lin(o)
        if lin is NotImplemented:
            return NotImplemented
        return self + (-SymInt(self.oracle, lin[0], lin[1]))

    def __rsub__(self, o):
        return (-self) + o

    def _scaled(self):
        """(k, integer terms) with self = k * sum(terms) + const, or None if not proportional to
        an integer combination."""
        if not self.terms:
            return None
        k = abs(next(iter(self.terms.values())))
        norm = {n: c / k for n, c in self.terms.items()}
        if all(abs(c - round(c)) < 1e-9 for c in norm.values()):
            return k, {n: int(round(c)) for n, c in norm.items()}
        return None

    def _range_size(self):
        sc = self._scaled()
        if sc:
            lo, hi = _bounds(sc[1])
            return hi - lo + 1
        n = 1
        for name in self.terms:
            n *= COUNT_MAX.get(name, 0) + 1
        return n

    def concrete(self):
        """Pin this expression to an exact value with a chain of >= decisions, and return it.
        An integer combination is scanned as a whole (E+R takes 19 steps, not 15*5)."""
        sc = self._scaled()
        if sc:
            k, terms = sc
            lo, hi = _bounds(terms)
            val = lo
            while val < hi and self.oracle.ge(terms, val + 1, False):
                val += 1
            return self.const + k * val
        total = self.const
        for name, coeff in self.terms.items():
            v = 0
            top = COUNT_MAX.get(name, 0)
            while v < top and self.oracle.ge({name: 1}, v + 1, False):
                v += 1
            total += coeff * v
        return total

    def __mul__(self, k):
        if isinstance(k, SymInt):
            if not k.terms:
                k = k.const
            elif not self.terms:
                return k * self.const
            else:  # nonlinear: pin the factor with fewer possible values
                if self._range_size() <= k._range_size():
                    return k * self.concrete()
                return self * k.concrete()
        if not isinstance(k, (int, float)):
            return NotImplemented
        return SymInt(self.oracle, {n: v * k for n, v in self.terms.items() if v * k}, self.const * k)

    __rmul__ = __mul__

    def __truediv__(self, k):
        if isinstance(k, SymInt):
            k = k.concrete()
        if isinstance(k, (int, float)):
            return self * (1 / k)
        return NotImplemented

    def __rtruediv__(self, k):
        return k / self.concrete()

    # comparisons: self OP o  ->  (self - o) OP 0
    def _cmp(self, o, op):
        d = self - o
        if d is NotImplemented:
            return NotImplemented
        terms, c = d.terms, d.const
        if not terms:
            return {"ge": c >= 0, "gt": c > 0}[op]
        return self.oracle.ge(terms, -c, op == "gt")

    def __ge__(self, o): return self._cmp(o, "ge")
    def __gt__(self, o): return self._cmp(o, "gt")
    def __le__(self, o): r = self._cmp(o, "gt"); return r if r is NotImplemented else not r
    def __lt__(self, o): r = self._cmp(o, "ge"); return r if r is NotImplemented else not r

    def __eq__(self, o):
        r1 = self._cmp(o, "ge")
        if r1 is NotImplemented:
            return NotImplemented
        return r1 and not self._cmp(o, "gt")

    def __ne__(self, o):
        r = self.__eq__(o)
        return r if r is NotImplemented else not r

    def __bool__(self):
        return self._cmp(0, "gt")

    def __hash__(self):
        return id(self)

    def __round__(self, n=None):
        return self  # VARIA rounds boss difficulty to 2 decimals for display; thresholds keep exact values

    def __int__(self):
        raise TypeError("int(SymInt)")

    def __index__(self):
        raise TypeError("index(SymInt)")

    def __float__(self):
        raise TypeError("float(SymInt)")

    def __repr__(self):
        return f"SymInt({self.terms}+{self.const})"


class Oracle:
    def __init__(self, prefix):
        self.prefix = prefix      # list of bools for the first decisions
        self.trail = []           # (literal, value, free)
        self.known = {}           # literal -> value
        self.ge_known = {}        # terms key -> list of (threshold value, strict, value)
        self.nfree = 0

    def _decide(self, lit):
        i = self.nfree
        self.nfree += 1
        if i < len(self.prefix):
            v = self.prefix[i]
        else:
            v = False
        self.trail.append((lit, v, True))
        self.known[lit] = v
        return v

    def has(self, name):
        return self.ask(("has", name))

    def ask(self, lit):
        """Any opaque yes/no literal (items, helper outcomes)."""
        if lit in self.known:
            return self.known[lit]
        return self._decide(lit)

    def ge(self, terms, t, strict):
        """Is sum(c * count) >= t (> t if strict)? Normalized so the same question asked with
        different scaling (5*Super >= 15, Super >= 3) is one literal."""
        items = sorted(terms.items())
        c0 = items[0][1]
        k = abs(c0)
        norm = {n: c / k for n, c in items}
        t = t / k
        if c0 < 0:  # -e >= t  <=>  not (e > -t)
            return not self.ge({n: -c for n, c in norm.items()}, -t, not strict)
        ints = all(abs(c - round(c)) < 1e-9 for c in norm.values())
        if ints:
            norm = {n: int(round(c)) for n, c in norm.items()}
            t = math.floor(t + 1e-9) + 1 if strict else math.ceil(t - 1e-9)
            strict = False
        else:
            norm = {n: round(c, 9) for n, c in norm.items()}
            t = round(t, 9)
        key = tuple(sorted(norm.items()))
        lit = ("ge", key, t, strict)
        if lit in self.known:
            return self.known[lit]
        # domain bounds
        lo = sum(v * (COUNT_MAX.get(n, 0) if v < 0 else 0) for n, v in norm.items())
        hi = sum(v * (COUNT_MAX.get(n, 0) if v > 0 else 0) for n, v in norm.items())
        if (t < lo) or (t == lo and not strict):
            return self._forced(lit, True)
        if t > hi or (t == hi and strict):
            return self._forced(lit, False)
        # implications from earlier answers on the same expression
        tv = (t, strict)
        for (t2, s2, v2) in self.ge_known.get(key, []):
            if v2 and (t2, s2) >= tv:
                return self._forced(lit, True)
            if not v2 and (t2, s2) <= tv:
                return self._forced(lit, False)
        v = self._decide(lit)
        self.ge_known.setdefault(key, []).append((t, strict, v))
        return v

    def _forced(self, lit, v):
        self.known[lit] = v
        self.trail.append((lit, v, False))
        return v


def explore(run, limit=200000):
    """run(oracle) -> result. Returns [(set of literals answered yes, result)] for every path."""
    paths = []
    prefix = []
    while True:
        o = Oracle(prefix)
        res = run(o)
        free = [(lit, v) for (lit, v, f) in o.trail if f]
        paths.append(({lit for (lit, v, f) in o.trail if v}, res))
        if len(paths) > limit:
            raise RuntimeError("path limit")
        # next prefix: flip the last False free decision
        decisions = [v for (_, v) in free]
        while decisions and decisions[-1]:
            decisions.pop()
        if not decisions:
            return paths
        decisions[-1] = True
        prefix = decisions
