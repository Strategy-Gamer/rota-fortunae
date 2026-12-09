"""Proves that Fixed64's mul_div_round fast path is exact. Wherever its guard admits |a|, |b| and |d|,
|a| * |b| + |d| / 2 fits in 64 bits, so the fast path divides the same number as the 128-bit path and
returns the same quotient. The guard is read from the header, so the proof covers it as written.

  py tools/prove_fixed64.py [header]    exit 1 with a counterexample if the guard admits an overflow
"""
import re
import sys
from pathlib import Path

import z3

HEADER = Path(__file__).resolve().parents[1] / 'src' / 'utility' / 'FixedDecimal.h'
# The proof models these lines exactly; if they change, so must it
SHAPE = ['const uint64_t small = ua < ub ? ua : ub, large = ua < ub ? ub : ua;',
         'const uint64_t q = (ua * ub + ud / 2) / ud;']
BITS = 130  # room for a 128-bit product plus the rounding term without wrapping


def guard_text(source):
    body = source.split('inline int64_t mul_div_round(', 1)[1].split('\n}\n', 1)[0]
    for line in SHAPE:
        if line not in body:
            sys.exit(f'mul_div_round no longer contains `{line}`; update {Path(__file__).name} to match')
    m = re.search(r'\bif \((.*)\) \{\n\s*' + re.escape(SHAPE[1]), body)
    if not m:
        sys.exit(f'cannot find the guard in front of the fast path; update {Path(__file__).name} to match')
    return m.group(1)


def parse(text, names):
    """The guard's grammar: comparisons of a name with a constant, joined by && and || in parentheses."""
    tokens = re.findall(r'\(1ULL << \d+\)|\w+|&&|\|\||[()<]', text)
    if re.sub(r'\s+', '', ''.join(tokens)) != re.sub(r'\s+', '', text):
        sys.exit(f'the guard has syntax this proof does not model: {text}')
    pos = 0

    def take(expected=None):
        nonlocal pos
        tok = tokens[pos]
        if expected and tok != expected:
            sys.exit(f'expected {expected} at {tok!r} in the guard: {text}')
        pos += 1
        return tok

    def constant(tok):
        m = re.fullmatch(r'\(1ULL << (\d+)\)|(\d+)(?:ULL)?', tok)
        if not m:
            sys.exit(f'unmodelled constant {tok!r} in the guard')
        return z3.BitVecVal(1 << int(m.group(1)) if m.group(1) else int(m.group(2)), BITS)

    def atom():
        if tokens[pos] == '(':
            take('(')
            e = disjunction()
            take(')')
            return e
        name = take()
        if name not in names:
            sys.exit(f'unmodelled name {name!r} in the guard')
        take('<')
        return z3.ULT(names[name], constant(take()))

    def conjunction():
        terms = [atom()]
        while pos < len(tokens) and tokens[pos] == '&&':
            take()
            terms.append(atom())
        return z3.And(*terms)

    def disjunction():
        terms = [conjunction()]
        while pos < len(tokens) and tokens[pos] == '||':
            take()
            terms.append(conjunction())
        return z3.Or(*terms)

    e = disjunction()
    if pos != len(tokens):
        sys.exit(f'trailing tokens in the guard: {text}')
    return e


def main():
    header = Path(sys.argv[1]) if len(sys.argv) > 1 else HEADER
    guard = guard_text(header.read_text().replace('\r\n', '\n'))
    ua, ub, ud = (z3.BitVec(n, BITS) for n in ('ua', 'ub', 'ud'))
    u64 = z3.BitVecVal(1 << 64, BITS)
    names = {'ua': ua, 'ub': ub, 'ud': ud,
             'small': z3.If(z3.ULT(ua, ub), ua, ub), 'large': z3.If(z3.ULT(ua, ub), ub, ua)}
    s = z3.Solver()
    s.add(z3.ULT(ua, u64), z3.ULT(ub, u64), z3.ULT(ud, u64), ud != 0)  # magnitudes of int64s; d != 0 is the contract
    s.add(parse(guard, names))
    s.add(z3.Not(z3.ULT(ua * ub + z3.UDiv(ud, 2), u64)))
    result = s.check()
    if result == z3.unsat:
        print(f'prove_fixed64: PASS (no input the guard admits overflows: {guard})')
        return 0
    if result == z3.sat:
        m = s.model()
        print(f'prove_fixed64: FAIL, the guard admits an overflow at |a| = {m[ua]}, |b| = {m[ub]}, |d| = {m[ud]}')
    else:
        print(f'prove_fixed64: FAIL, z3 returned {result}')
    return 1


if __name__ == '__main__':
    sys.exit(main())
