"""The AGENTS.md rules a program can check. Under a second; tools/check.py runs it.

  py tools/lint.py                 every file, plus the repo-wide rules
  py tools/lint.py FILE [FILE...]  only the per-file rules, on those files (the edit hook)
  py tools/lint.py --commits A..B  also the protected-path rule over those commits

Exit code 1 on any finding, printed as path:line: rule: message.
"""
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / 'tools' / 'cycle_harness'))
from cycle import KNOBBED, SIM_DIRS  # noqa: E402  the harness's own lists, so the two can't drift

SIM = tuple(f'src/{d}/' for d in SIM_DIRS)
CPP = ('.cpp', '.h')

# Each allowance says why the rule doesn't bite there
FLOAT_ALLOWED = {
    'src/map/map_modes.cpp': 'blends map-mode colours for the image, never sim state',
    'src/utility/FixedDecimal.h': 'to_double for display',
}
UNORDERED_ALLOWED = {
    'src/map/map_builder.cpp': 'colour lookup while building the map, never iterated',
}
TO_DOUBLE_ALLOWED = ('src/godot/', 'src/map/map_modes.cpp', 'src/utility/FixedDecimal.h', 'tests/', 'tools/')
OWNERSHIP_WRITERS = ('src/countries/country_systems.cpp',)
NOT_HASHED = {
    'render_dirty': 'presentation',
    'cycle_ledger': 'derived diagnostics',
    'geography': 'the map file, the same on every peer',
}

findings = []


def report(path, line, rule, message):
    findings.append(f'{path}:{line}: {rule}: {message}')


def code_lines(text):
    """Each line with string literals emptied and comments removed."""
    out, in_block = [], False
    for line in text.splitlines():
        line = re.sub(r'"(?:\\.|[^"\\])*"', '""', line)
        code = ''
        while line:
            if in_block:
                end = line.find('*/')
                if end < 0:
                    line = ''
                else:
                    line, in_block = line[end + 2:], False
            else:
                start, slash = line.find('/*'), line.find('//')
                if slash >= 0 and (start < 0 or slash < start):
                    code += line[:slash]
                    line = ''
                elif start >= 0:
                    code += line[:start]
                    line, in_block = line[start + 2:], True
                else:
                    code += line
                    line = ''
        out.append(code)
    return out


COMMENTED_CODE = re.compile(r'^\s*//\s*(?:(?:if|for|while|return)\s*\(|[\w:<>]+\s+\w+\s*=.*;\s*$|[\w.:>-]+\(.*\);\s*$)')


def lint_cpp(rel, text):
    raw = text.splitlines()
    code = code_lines(text)
    sim = rel.startswith(SIM)
    for n, (line, c) in enumerate(zip(raw, code), 1):
        if sim and rel not in FLOAT_ALLOWED and re.search(r'\b(float|double)\b|<cmath>|<random>|<chrono>|\brand\(|__int128', c):
            report(rel, n, 'float', 'floats, platform maths and platform randomness stay out of the sim (AGENTS #1)')
        if sim and rel not in UNORDERED_ALLOWED and 'unordered_' in c:
            report(rel, n, 'unordered', 'hash containers can leak their order into state (AGENTS #2); loop by ID')
        if 'to_double(' in c and not rel.startswith(TO_DOUBLE_ALLOWED):
            report(rel, n, 'to_double', 'only display code converts fixed-point to double')
        if rel.startswith(('src/', 'tests/', 'tools/')) and re.search(r'\b(throw|try|catch)\b', c):
            report(rel, n, 'exceptions', 'the game builds with -fno-exceptions')
        if rel not in OWNERSHIP_WRITERS and re.search(r'\b(owner_country_|occupier_)\s*\[[^\]]*\]\s*=(?!=)', c):
            report(rel, n, 'ownership', 'only set_location_owner and set_occupier write ownership')
        if sim and re.search(r'\bprintf\(|std::cout|std::cerr|\bputs\(', c):
            report(rel, n, 'print', 'no debug prints in the sim')
        if re.search(r'\bTODO\b[:\s]*$', line):
            report(rel, n, 'todo', 'say what is left to do')
        if rel.startswith(('src/', 'tests/')) and COMMENTED_CODE.match(line):
            report(rel, n, 'commented-out', 'delete code instead of commenting it out')
        if rel in KNOBBED:
            if re.match(r'^\s+(static\s+)?(constexpr\s+)?const\s+Fixed64\s+[A-Z][A-Z0-9_]*\s*=', line) or \
               re.match(r'^(static|constexpr|inline)\b.*\bFixed64\s+[A-Z][A-Z0-9_]*\s*=', line) or \
               re.match(r'^const Fixed64 \w+\s*=[^;]*$', line):
                report(rel, n, 'knob', 'a tuning constant is one line, `const Fixed64 NAME = value;` at column 0, so the harness makes it a knob')


def bound_names():
    text = (REPO / 'src/core/contracts.h').read_text(encoding='utf-8')
    commands = (REPO / 'src/core/command.h').read_text(encoding='utf-8')
    return set(re.findall(r'\{ "\w+", "(\w+)",', text)) | set(re.findall(r'^\s+X\((CMD_\w+),', commands, re.M))


def lint_gd(rel, text, names):
    for n, line in enumerate(text.splitlines(), 1):
        code = line.split('#', 1)[0]
        if re.search(r'"type_id"\s*:\s*-?\d', code):
            report(rel, n, 'command-id', 'name the command with SimWorld.CMD_* (AGENTS #4)')
        m = re.match(r'\s*const\s+(\w+)', code)
        if m and m.group(1) in names:
            report(rel, n, 'mirror', f'{m.group(1)} is bound by SimWorld; read it from there')
        if re.match(r'\s*enum\b', code) and any(re.search(rf'\b{name}\b', code) for name in names):
            report(rel, n, 'mirror', 'this enum copies constants SimWorld binds')
        if re.search(r'\bTODO\b[:\s]*$', line):
            report(rel, n, 'todo', 'say what is left to do')


def lint_file(path, names):
    rel = path.relative_to(REPO).as_posix()
    if rel.startswith(('godot-cpp/', 'src/gen/')):
        return
    text = path.read_text(encoding='utf-8', errors='replace')
    if path.suffix in CPP:
        lint_cpp(rel, text)
    elif path.suffix == '.gd':
        lint_gd(rel, text, names)


def struct_members(text, struct):
    body = re.search(rf'struct {struct}\s*\{{(.*?)\n    \}};', text, re.S).group(1)
    return re.findall(r'^\s+[\w:<>]+\s+(\w+)\s*(?:=[^;]*)?;', body, re.M)


def function_body(text, signature):
    start = text.index(signature)
    open_at = text.index('{', start)
    depth = 0
    for i in range(open_at, len(text)):
        depth += {'{': 1, '}': -1}.get(text[i], 0)
        if depth == 0:
            return text[open_at:i]
    return text[open_at:]


def lint_world():
    header = (REPO / 'src/core/world.h').read_text(encoding='utf-8')
    source = (REPO / 'src/core/world.cpp').read_text(encoding='utf-8')
    clear = function_body(source, 'void World::clear()')
    hashed = function_body(source, 'std::uint64_t state_hash(')
    for name in struct_members(header, 'World'):
        if not re.search(rf'\b{name}\b', clear):
            report('src/core/world.cpp', 1, 'store', f'World::{name} is not reset in World::clear (AGENTS #3)')
        if name not in NOT_HASHED and not re.search(rf'\b{name}\b', hashed):
            report('src/core/world.cpp', 1, 'store', f'World::{name} is not in state_hash (AGENTS #3)')


def lint_docs():
    agents = (REPO / 'AGENTS.md').read_text(encoding='utf-8')
    for doc in sorted((REPO / 'docs').glob('*.md')):
        if f'docs/{doc.name}' not in agents:
            report(f'docs/{doc.name}', 1, 'docs', 'say in AGENTS.md what this doc is authoritative for, or move it to docs/design-notes/')


def git(*args):
    return subprocess.run(['git', *args], cwd=REPO, capture_output=True, text=True).stdout


def lint_protected(commits):
    if git('status', '--porcelain', '--', 'godot-cpp').strip():
        report('godot-cpp', 1, 'protected', 'godot-cpp is vendored; never change it (AGENTS #6)')
    if not commits:
        return
    for sha in git('rev-list', commits).split():
        message = git('log', '-1', '--format=%B', sha)
        if 'Co-Authored-By: Claude' not in message or 'Dev-Approved:' in message:
            continue
        for rel in git('diff-tree', '--no-commit-id', '--name-only', '-r', sha).split():
            if rel == 'godot-cpp' or (rel.startswith('Planning/') and rel.endswith('.py')):
                report(rel, 1, 'protected', f'{sha[:9]} changes it without a Dev-Approved: trailer (AGENTS #6, #7)')


def tracked_sources():
    out = git('ls-files', '--cached', '--others', '--exclude-standard', '--', 'src', 'tests', 'tools', 'project')
    return [REPO / p for p in out.splitlines() if p.endswith(('.cpp', '.h', '.gd'))]


def main():
    args = sys.argv[1:]
    commits = None
    if '--commits' in args:
        i = args.index('--commits')
        commits = args[i + 1]
        del args[i:i + 2]
    names = bound_names()
    if args:
        for a in args:
            p = Path(a).resolve()
            if p.suffix in CPP + ('.gd',) and p.exists() and REPO in p.parents:
                lint_file(p, names)
    else:
        for p in tracked_sources():
            if p.exists():
                lint_file(p, names)
        lint_world()
        lint_docs()
        lint_protected(commits)
    for f in findings:
        print(f)
    return 1 if findings else 0


if __name__ == '__main__':
    sys.exit(main())
