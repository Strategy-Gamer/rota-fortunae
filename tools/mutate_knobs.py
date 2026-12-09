"""Which knobs would `check.py fast` miss? Scales every harness knob by each mutation and runs the checked
harness where the baseline does, until the state hash moves or an invariant breaks. A mutation nothing
notices is a dead knob or a rule the baseline's runs never reach. Every knob takes the best part of an
hour on twelve cores; name a few to check just those.

  py tools/mutate_knobs.py [KNOB ...]    every knob, or only these
"""
import concurrent.futures
import json
import os
import subprocess
import sys
import tempfile
import time
from decimal import Decimal

import check
from check import COUNTRIES, MODES, SEEDS, YEARS, cycle

MUTATIONS = {'x0.8': Decimal('0.8'), 'x1.2': Decimal('1.2'), 'zero': Decimal(0)}
MICRO = Decimal('0.000001')


def main():
    base = json.loads(check.BASELINE.read_text())
    if base['config'] != {'seeds': SEEDS, 'years': YEARS, 'countries': COUNTRIES, 'harness': 'checked'}:
        sys.exit('the baseline was recorded with another config; run `py tools/check.py baseline` first')
    cycle.build(checked=True)
    exe = cycle.CHECKED_EXE
    knobs = {name: Decimal(source) for name, source in
             (line.split()[:2] for line in subprocess.run([str(exe), '--knobs'], capture_output=True, text=True, check=True).stdout.splitlines())}
    chosen = sys.argv[1:] or sorted(knobs)
    unknown = [k for k in chosen if k not in knobs]
    if unknown:
        sys.exit(f'unknown knobs: {" ".join(unknown)}')
    rgb, (width, height) = cycle.map_rgb()
    runs = [(mode, seed) for mode in MODES for seed in range(SEEDS)]
    expected = {(mode, seed): base['modes'][mode]['hashes'][seed].split(' ', 1)[1] for mode, seed in runs}
    scratch_dir = tempfile.TemporaryDirectory(prefix='mutate_knobs_')
    scratch = scratch_dir.name

    def harness(mode, seed, env):
        pinned = cycle.mode_overrides('--no-crises' in MODES[mode], '--peaceful' in MODES[mode])
        out = os.path.join(scratch, f'{os.getpid()}_{mode}_{seed}_{time.monotonic_ns()}.csv')
        r = subprocess.run([str(exe), str(rgb), width, height, str(cycle.LOCATIONS), str(cycle.STRAITS), str(seed),
                            str(COUNTRIES), str(YEARS), out], env={**os.environ, **env, **pinned}, capture_output=True, text=True)
        if os.path.exists(out):
            os.remove(out)
        return r

    stale = harness('default', 0, {})
    if stale.returncode != 0 or stale.stdout.strip() != expected[('default', 0)]:
        sys.exit('the unmutated harness does not match the baseline; run `py tools/check.py fast` first')

    def probe(knob, mutation):
        """('broke' or 'moved', where) for the first run that notices, or None."""
        value = format((knobs[knob] * MUTATIONS[mutation]).quantize(MICRO), 'f')
        for mode, seed in runs:
            r = harness(mode, seed, {knob: value})
            if r.returncode != 0:
                return 'broke', f'{mode} s{seed}'
            if r.stdout.strip() != expected[(mode, seed)]:
                return 'moved', f'{mode} s{seed}'
        return None

    jobs = [(k, m) for k in chosen if knobs[k] != 0 for m in MUTATIONS]
    start = time.time()
    results = {}
    with concurrent.futures.ThreadPoolExecutor(max(1, (os.cpu_count() or 2) - 1)) as pool:
        futures = {pool.submit(probe, k, m): (k, m) for k, m in jobs}
        for n, f in enumerate(concurrent.futures.as_completed(futures), 1):
            results[futures[f]] = f.result()
            print(f'\r{n}/{len(jobs)} mutations, {time.time() - start:.0f} s', end='', file=sys.stderr, flush=True)
    print(file=sys.stderr)

    unnoticed = {k: [m for m in MUTATIONS if results[(k, m)] is None] for k in chosen if knobs[k] != 0}
    broke = {k: [f'{m} in {results[(k, m)][1]}' for m in MUTATIONS if results[(k, m)] and results[(k, m)][0] == 'broke'] for k in chosen if knobs[k] != 0}
    print('Unnoticed (the hash never moved in any mode or seed):' + ('' if any(unnoticed.values()) else ' none'))
    for k, ms in unnoticed.items():
        if ms:
            print(f'  {k:<36} {" ".join(ms)}{"   (every mutation: dead?)" if len(ms) == len(MUTATIONS) else ""}')
    print('Broke an invariant or crashed:' + ('' if any(broke.values()) else ' none'))
    for k, ms in broke.items():
        if ms:
            print(f'  {k:<36} {", ".join(ms)}')
    zero = [k for k in chosen if knobs[k] == 0]
    if zero:
        print(f'Zero in source, so not scaled: {" ".join(zero)}')
    missed = sum(len(ms) for ms in unnoticed.values())
    print(f'mutate: {len(jobs)} mutations of {len(jobs) // len(MUTATIONS)} knobs; {missed} unnoticed, '
          f'{sum(len(ms) for ms in broke.values())} broke an invariant ({time.time() - start:.0f} s)')


if __name__ == '__main__':
    main()
