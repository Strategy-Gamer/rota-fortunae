"""One command to verify a change. Ends with a one-line summary to quote in a report.

  py tools/check.py fast      lint, contracts, the Fixed64 fast-path proof, every test in a checked
                              build, and the checked harness in all three modes against the baseline
  py tools/check.py full      fast, then clang-tidy over the sim, the game's build, the playtest
                              runner (determinism and the same hash as the harness), every GDScript
                              compiled with the strict warnings as errors, the game booted headless
                              with every command submitted, and MSVC's fixed-point digests against g++'s
  py tools/check.py baseline  re-record the baseline after a change meant to alter behaviour, and
                              print how the metrics moved, for the commit message

A refactor must leave the baseline's hashes alone. A change meant to alter behaviour re-records it
and says how the metrics moved; the baseline is a record, not a target to tune toward.
"""
import concurrent.futures
import hashlib
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
HARNESS = REPO / 'tools' / 'cycle_harness'
sys.path.insert(0, str(HARNESS))
import analysis  # noqa: E402
import cycle  # noqa: E402
import jobs  # noqa: E402

OUT = REPO / 'build' / 'check'
OBJ = OUT / 'obj'
BASELINE = REPO / 'tools' / 'check_baseline.json'
CONTRACTS = REPO / 'tools' / 'contracts' / 'contracts.txt'
STAMP = OUT / 'stamp'
GODOT = Path('C:/Users/white/Documents/Godot/Godot_v4.5.1-stable_win64_console.exe')
VCVARS = Path('C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools/VC/Auxiliary/Build/vcvars64.bat')
VS_INSTALLER = Path('C:/Program Files (x86)/Microsoft Visual Studio/Installer')

SEEDS, YEARS, COUNTRIES = 3, 500, 12
MODES = {  # docs/SECULAR_CYCLES.md §5: every tuning change is read in all three
    'default': [],
    'no-crises': ['--no-crises'],
    'peaceful': ['--peaceful'],
}
DIGEST_TESTS = {  # compiled alone, and by MSVC too in `full`
    'fixed_decimal_test': ['tests/fixed_decimal_test.cpp'],
    'fixed_math_test': ['tests/fixed_math_test.cpp', 'src/utility/FixedMath.cpp'],
}
FLAGS = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Wno-unused-parameter', *cycle.CHECKED_FLAGS,
         f'-I{REPO}', f'-I{REPO / "src"}', f'-I{REPO / "tests"}']


class Failed(Exception):
    pass


def run(cmd, **kw):
    return subprocess.run(cmd, cwd=REPO, capture_output=True, text=True, **kw)


def gcc_env():
    env = dict(os.environ)
    env['PATH'] = str(Path(cycle.compiler()).parent) + os.pathsep + env['PATH']
    return env


# --- build -------------------------------------------------------------------------------------

def stale(obj, dep):
    if not obj.exists() or not dep.exists():
        return True
    text = dep.read_text().replace('\\\n', ' ')
    inputs = [p for p in re.split(r'(?<!\\)\s+', text.split(':', 1)[1]) if p]
    newest = max((Path(p.replace('\\ ', ' ')).stat().st_mtime for p in inputs if Path(p.replace('\\ ', ' ')).exists()), default=0)
    return newest > obj.stat().st_mtime


def compile_one(src):
    rel = src.relative_to(REPO).as_posix()
    obj = OBJ / (rel.replace('/', '__') + '.o')
    dep = obj.with_suffix('.d')
    if not stale(obj, dep):
        return obj, ''
    r = run([cycle.compiler(), *FLAGS, '-MMD', '-MF', str(dep), '-c', str(src), '-o', str(obj)], env=gcc_env())
    if r.returncode != 0:
        return None, r.stderr
    return obj, r.stderr


def build_tests():
    """Builds every test against the sim in the checked configuration; returns {name: exe}."""
    OBJ.mkdir(parents=True, exist_ok=True)
    sim = cycle.sources()
    tests = sorted((REPO / 'tests').glob('*.cpp'))
    tools = [REPO / 'tools' / 'contracts' / 'dump.cpp']
    with concurrent.futures.ThreadPoolExecutor(jobs.JOBS) as pool:
        results = dict(zip(sim + tests + tools, pool.map(compile_one, sim + tests + tools)))
    errors = [f'{src.relative_to(REPO)}:\n{err}' for src, (obj, err) in results.items() if obj is None or 'warning' in err]
    if errors:
        raise Failed('compile\n' + '\n'.join(errors))

    exes = {}
    sim_objs = [str(results[s][0]) for s in sim]
    for src in tests + tools:
        exe = OUT / (src.stem + '.exe')
        own = [results[src][0]]
        if src.stem in DIGEST_TESTS:
            objs = [str(results[REPO / p][0]) for p in DIGEST_TESTS[src.stem] if p.startswith('src/')]
        else:
            objs = sim_objs
        newest = max(Path(o).stat().st_mtime for o in [*own, *objs])
        if not exe.exists() or exe.stat().st_mtime < newest:
            r = run([cycle.compiler(), *FLAGS, '-static', *map(str, own), *objs, '-o', str(exe)], env=gcc_env())  # no stray libstdc++ from PATH
            if r.returncode != 0:
                raise Failed(f'link {src.stem}\n{r.stderr}')
        exes[src.stem] = exe
    return exes


# --- checks ------------------------------------------------------------------------------------

def lint():
    upstream = run(['git', 'rev-parse', '--verify', '--quiet', 'origin/develop']).returncode == 0
    r = run([sys.executable, 'tools/lint.py', *(['--commits', 'origin/develop..HEAD'] if upstream else [])])
    if r.returncode != 0:
        raise Failed('lint\n' + r.stdout)


def prove():
    r = run([sys.executable, 'tools/prove_fixed64.py'])
    if r.returncode != 0:
        raise Failed('Fixed64 fast-path proof\n' + r.stdout + r.stderr)


def contracts(exe):
    out = run([str(exe)]).stdout.split('\n')
    now = {tuple(line.split()[:2]): int(line.split()[2]) for line in out if line.strip()}
    recorded, retired, problems = {}, set(), []
    for line in CONTRACTS.read_text().splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        group, name, value, *rest = line.split()
        recorded[(group, name)] = int(value)
        if rest == ['retired']:
            retired.add((group, name))
    for key, value in recorded.items():
        if key in retired:
            if key in now:
                problems.append(f'{key[1]} is marked retired but still in the code')
        elif key not in now:
            problems.append(f'{key[1]} disappeared; never remove a contract value, mark it retired')
        elif now[key] != value:
            problems.append(f'{key[1]} changed from {value} to {now[key]}; never renumber (AGENTS #4)')
    for key, value in now.items():
        if key not in recorded:
            problems.append(f'{key[1]} = {value} is not recorded; append "{key[0]} {key[1]} {value}" to {CONTRACTS.relative_to(REPO).as_posix()}')
    by_group = {}
    for (group, name), value in recorded.items():
        by_group.setdefault((group, value), []).append(name)
    problems += [f'{group} value {value} is used by {", ".join(names)}' for (group, value), names in by_group.items() if len(names) > 1]
    if problems:
        raise Failed('contracts\n' + '\n'.join(problems))


def run_tests(exes):
    digests = {}
    failures = []
    for name, exe in exes.items():
        if name == 'dump':
            continue
        r = run([str(exe)])
        if r.returncode != 0:
            failures.append(f'{name} (exit {r.returncode})\n' + '\n'.join((r.stdout + r.stderr).splitlines()[-20:]))
        for line in r.stdout.splitlines():
            if 'digest:' in line:
                digests[name] = line.strip()
    if failures:
        raise Failed('tests\n' + '\n'.join(failures))
    return digests


def harness():
    """Runs every mode at once in the checked harness; returns {mode: {hashes, metrics}}."""
    cycle.build(checked=True)
    cycle.map_rgb()  # written once here: the modes would race to write it in a fresh checkout
    env = dict(os.environ, ROTA_JOBS=str(max(1, jobs.JOBS // len(MODES))))  # the modes share the cap
    procs = {mode: subprocess.Popen([sys.executable, str(HARNESS / 'cycle.py'), 'run', f'check-{mode}',
                                     *[a for a in args if '=' in a],  # knobs before flags: older argparse rejects them after
                                     '--checked', '--seeds', str(SEEDS), '--years', str(YEARS), '--countries', str(COUNTRIES),
                                     *[a for a in args if '=' not in a]],
                                    cwd=REPO, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
             for mode, args in MODES.items()}
    results = {}
    for mode, p in procs.items():
        out, _ = p.communicate()
        if p.returncode != 0:
            raise Failed(f'harness {mode}: an invariant broke or the run failed\n{out[-2000:]}')
        run_dir = cycle.RUNS / f'check-{mode}'
        hashes = (run_dir / 'hashes.txt').read_text().split('\n')
        results[mode] = {'hashes': [h for h in hashes if h], 'metrics': analysis.compact(analysis.load(run_dir), mode)}
    return results


def compare_baseline(results, digests):
    if not BASELINE.exists():
        raise Failed('no baseline recorded; run `py tools/check.py baseline`')
    base = json.loads(BASELINE.read_text())
    moved = [m for m in MODES if base['modes'].get(m, {}).get('hashes') != results[m]['hashes']]
    digest_moved = [n for n in digests if base['digests'].get(n) != digests[n]]
    if moved or digest_moved:
        lines = [f'{m}\n  was {base["modes"].get(m, {}).get("metrics")}\n  now {results[m]["metrics"]}' for m in moved]
        lines += [f'{n}: {base["digests"].get(n)} -> {digests[n]}' for n in digest_moved]
        raise Failed('baseline: behaviour changed. A refactor must not move it; if this change is meant to, run '
                     '`py tools/check.py baseline` and put the metric change in the commit message.\n' + '\n'.join(lines))


# --- full --------------------------------------------------------------------------------------

def scons():
    r = run([sys.executable, '-m', 'SCons', 'platform=windows', 'target=template_debug'])  # SConstruct takes its job count from tools/jobs.py
    if r.returncode != 0:
        out = r.stdout + r.stderr
        if re.search(r'Permission denied|being used by another process|cannot open file.*\.dll', out, re.I):
            raise Failed('scons: could not replace the DLL; the Godot editor probably holds it. Ask the dev to close it; never kill it.')
        raise Failed('scons\n' + out[-3000:])


def clang_tidy():
    try:
        import clang_tidy as wheel
        exe = Path(wheel.__file__).parent / 'data' / 'bin' / ('clang-tidy.exe' if os.name == 'nt' else 'clang-tidy')
    except ImportError:
        raise Failed('clang-tidy: not installed; run `py -m pip install clang-tidy`')
    target = ['--target=x86_64-w64-mingw32', f'--sysroot={Path(cycle.compiler()).parents[1]}'] if os.name == 'nt' else []  # mingw's headers, not MSVC's
    flags = ['-std=c++17', f'-I{REPO / "src"}', *target]
    with concurrent.futures.ThreadPoolExecutor(jobs.JOBS) as pool:
        results = list(pool.map(lambda src: run([str(exe), '--quiet', str(src), '--', *flags]), cycle.sources()))
    warnings = sorted({l for r in results for l in (r.stdout + r.stderr).splitlines() if 'warning:' in l or 'error:' in l})
    if warnings or any(r.returncode != 0 for r in results):
        raise Failed('clang-tidy\n' + '\n'.join(warnings)[-3000:])


def runner(harness_hash):
    if not GODOT.exists():
        raise Failed(f'runner: no Godot at {GODOT}')
    if not (REPO / 'project' / '.godot').exists():  # a fresh checkout: register the extension and script classes first
        run([str(GODOT), '--headless', '--path', 'project', '--import'], timeout=600)
    r = run([str(GODOT), '--headless', '--path', 'project', '-s', 'res://Tools/playtest.gd', '--',
             'seed=0', f'countries={COUNTRIES}', f'years={YEARS}', 'runs=2'], timeout=600)
    out = r.stdout + r.stderr
    if r.returncode != 0 or 'deterministic across 2 runs' not in out:
        raise Failed('runner: failed, nondeterministic or refused a stale DLL\n' + out[-2000:])
    runner_hash = re.search(r'run 0: \d+ ms, final hash (-?\d+)', out).group(1)
    if runner_hash != harness_hash:
        raise Failed(f'parity: the runner (MSVC) ends on {runner_hash}, the harness (g++) on {harness_hash}')


def parse_scripts():
    r = run([str(GODOT), '--headless', '--path', 'project', '-s', 'res://Tools/parse_check.gd'], timeout=300)
    out = r.stdout + r.stderr
    if r.returncode != 0 or 'parse check: PASS' not in out:
        raise Failed('GDScript parse check\n' + '\n'.join(l for l in out.splitlines() if 'Parse Error' in l or 'parse check' in l)[-3000:])


def boot():
    r = run([str(GODOT), '--headless', '--path', 'project', '-s', 'res://Tools/boot_test.gd'], timeout=300)
    out = r.stdout + r.stderr
    if r.returncode != 0 or 'SCRIPT ERROR' in out or 'boot test: PASS' not in out:  # Godot exits 0 on script errors
        raise Failed('boot test\n' + '\n'.join(l for l in out.splitlines() if 'ERROR' in l or 'boot test' in l)[-3000:])


def msvc_digests(gcc_digests):
    if not VCVARS.exists():
        raise Failed(f'msvc: no vcvars at {VCVARS}')
    out_dir = OUT / 'msvc'
    out_dir.mkdir(parents=True, exist_ok=True)
    lines = ['@echo off', f'set "PATH={VS_INSTALLER};%PATH%"', f'call "{VCVARS}" >nul || exit /b 1']
    for name, srcs in DIGEST_TESTS.items():
        lines.append(f'cl /nologo /std:c++17 /O2 /EHs-c- /D_HAS_EXCEPTIONS=0 /I"{REPO}" /I"{REPO / "src"}" '
                     + ' '.join(f'"{REPO / s}"' for s in srcs) + f' /Fo"{out_dir}\\\\" /Fe"{out_dir / name}.exe" >nul || exit /b 1')
    bat = out_dir / 'build.bat'
    bat.write_text('\r\n'.join(lines) + '\r\n')
    r = subprocess.run(['cmd', '/c', str(bat)], capture_output=True, text=True)
    if r.returncode != 0:
        raise Failed('msvc build\n' + (r.stdout + r.stderr)[-2000:])
    for name in DIGEST_TESTS:
        r = run([str(out_dir / f'{name}.exe')])
        digest = next((l.strip() for l in r.stdout.splitlines() if 'digest:' in l), None)
        if r.returncode != 0 or digest != gcc_digests[name]:
            raise Failed(f'msvc: {name} gives {digest} (exit {r.returncode}); g++ gives {gcc_digests[name]}')


# --- stamp -------------------------------------------------------------------------------------

def fingerprint():
    """A digest of every source a check covers, so the Stop hook can tell whether one ran since."""
    files = run(['git', 'ls-files', '--cached', '--others', '--exclude-standard', '--',
                 'src', 'tests', 'tools', 'project/Tools', 'SConstruct']).stdout.split('\n')
    h = hashlib.sha256()
    for rel in sorted(f for f in files if f.endswith(('.cpp', '.h', '.py', '.gd', '.txt', '.json')) or f == 'SConstruct'):
        p = REPO / rel
        if p.exists():
            h.update(rel.encode() + b'\n' + p.read_bytes())
    return h.hexdigest()


def main():
    tier = sys.argv[1] if len(sys.argv) > 1 else 'fast'
    if tier not in ('fast', 'full', 'baseline', 'stamp-ok'):
        sys.exit(__doc__)
    if tier == 'stamp-ok':
        return 0 if STAMP.exists() and STAMP.read_text().split()[-1] == fingerprint() else 1

    jobs.lower_priority()
    start = time.time()
    done = []
    try:
        lint()
        done.append('lint')
        exes = build_tests()
        contracts(exes['dump'])
        done.append('contracts')
        prove()
        done.append('Fixed64 fast path proved')
        digests = run_tests(exes)
        done.append(f'{len(exes) - 1} tests')
        results = harness()
        if tier == 'baseline':
            old = json.loads(BASELINE.read_text()) if BASELINE.exists() else {'modes': {}}
            config = {'seeds': SEEDS, 'years': YEARS, 'countries': COUNTRIES, 'harness': 'checked'}
            BASELINE.write_text(json.dumps({'config': config, 'digests': digests, 'modes': results}, indent=2) + '\n')
            for mode in MODES:
                print(f'{mode}\n  was {old["modes"].get(mode, {}).get("metrics")}\n  now {results[mode]["metrics"]}')
            print(f'check baseline: recorded {BASELINE.relative_to(REPO).as_posix()} ({time.time() - start:.0f} s)')
            return 0
        compare_baseline(results, digests)
        done.append('harness = baseline in 3 modes')
        if tier == 'full':
            clang_tidy()
            done.append('clang-tidy')
            scons()
            done.append('scons')
            runner(results['default']['hashes'][0].split()[2])
            done.append('runner deterministic, = harness')
            parse_scripts()
            done.append('GDScript parsed')
            boot()
            done.append('boot test')
            msvc_digests(digests)
            done.append('MSVC digests = g++')
    except Failed as e:
        print(f'\nFAILED at {e}')
        print(f'check {tier}: FAIL ({", ".join(done) or "nothing"} passed; {time.time() - start:.0f} s)')
        return 1
    STAMP.write_text(f'{tier} {fingerprint()}')
    print(f'check {tier}: PASS ({", ".join(done)}; {time.time() - start:.0f} s)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
