"""Land a finished branch on develop, one at a time, through the full check.

  py tools/land.py BRANCH

BRANCH must be checked out in a worktree of its own with nothing uncommitted, and its agent done.
In that worktree this merges develop into BRANCH, settles the two conflicts parallel branches
always have (the tracked DLL, rebuilt from the merged sources; the baseline, re-recorded if BRANCH
changed behaviour), runs `check.py full`, commits, and fast-forwards develop. It never rewrites
history. On any other conflict, or a failing check, develop is untouched and the merge is left in
progress in the worktree for its agent to finish (`git merge --abort` there undoes it).
"""
import subprocess
import sys
from pathlib import Path

DLL_DIR = 'bin/windows'
BASELINE = 'tools/check_baseline.json'


def git(*args, cwd, check=True):
    r = subprocess.run(['git', *args], cwd=cwd, capture_output=True, text=True)
    if check and r.returncode != 0:
        sys.exit(f'git {" ".join(args)} failed in {cwd}:\n{r.stdout}{r.stderr}')
    return r


def worktrees(cwd):
    """{branch: path} for every worktree with a branch checked out."""
    found, path = {}, None
    for line in git('worktree', 'list', '--porcelain', cwd=cwd).stdout.splitlines():
        if line.startswith('worktree '):
            path = Path(line[len('worktree '):])
        elif line.startswith('branch refs/heads/'):
            found[line[len('branch refs/heads/'):]] = path
    return found


def check(wt, tier):
    r = subprocess.run([sys.executable, 'tools/check.py', tier], cwd=wt, capture_output=True, text=True)
    print(r.stdout + r.stderr, end='', flush=True)
    return r


def left_in_progress(wt, why):
    sys.exit(f'\nland: {why}\ndevelop is untouched. The merge is left in progress in {wt} for its agent to finish '
             f'and commit; `git merge --abort` there undoes it.')


def main():
    if len(sys.argv) != 2 or sys.argv[1] == 'develop':
        sys.exit(__doc__)
    branch = sys.argv[1]
    trees = worktrees(Path(__file__).resolve().parents[1])
    if 'develop' not in trees:
        sys.exit('land: develop is not checked out anywhere; check it out in the main checkout')
    if branch not in trees:
        sys.exit(f'land: {branch} is not checked out in any worktree')
    wt, dev = trees[branch], trees['develop']
    if git('status', '--porcelain', '--untracked-files=no', cwd=wt).stdout.strip():
        sys.exit(f'land: {wt} has uncommitted changes; have its agent commit or drop them first')

    base = git('merge-base', 'develop', branch, cwd=wt).stdout.strip()
    behind = git('rev-list', '--count', f'{branch}..develop', cwd=wt).stdout.strip() != '0'
    rerecord = behind and git('diff', '--quiet', base, branch, '--', BASELINE, cwd=wt, check=False).returncode != 0
    if behind:
        print(f'land: merging develop into {branch} in {wt}', flush=True)
        merge = git('merge', '--no-ff', '--no-commit', 'develop', cwd=wt, check=False)
        conflicts = git('diff', '--name-only', '--diff-filter=U', cwd=wt).stdout.split()
        if merge.returncode != 0 and not conflicts:
            sys.exit(f'land: git merge failed in {wt}:\n{merge.stdout}{merge.stderr}')
        for path in conflicts:
            if path.startswith(DLL_DIR + '/') or path == BASELINE:  # rebuilt or re-recorded below
                git('checkout', '--theirs', '--', path, cwd=wt)
                git('add', '--', path, cwd=wt)
        rest = [p for p in conflicts if not (p.startswith(DLL_DIR + '/') or p == BASELINE)]
        if rest:
            left_in_progress(wt, 'conflicts to resolve by hand:\n  ' + '\n  '.join(rest)
                             + ('\nThe branch changed behaviour, so also run `py tools/check.py baseline` there.' if rerecord else ''))

    notes = []
    if rerecord:
        r = check(wt, 'baseline')
        if r.returncode != 0:
            left_in_progress(wt, 'check.py baseline failed on the merged sources')
        notes.append('Re-recorded the baseline on the merged sources:\n' + r.stdout.strip())
    r = check(wt, 'full')
    if r.returncode != 0:
        if behind:
            left_in_progress(wt, 'check.py full failed on the merged sources')
        sys.exit(f'\nland: check.py full failed on {branch}; develop is untouched')
    notes.append(r.stdout.strip().splitlines()[-1])

    if git('diff', '--quiet', 'develop', '--', 'src', cwd=wt, check=False).returncode != 0:
        git('add', '-u', '--', DLL_DIR, cwd=wt)  # the DLL tracks the sources it ships with
    else:
        git('checkout', '--', DLL_DIR, cwd=wt)
    git('add', '-u', '--', BASELINE, cwd=wt)
    if behind:
        git('commit', '-m', f'Merge develop into {branch}', '-m', '\n\n'.join(notes), cwd=wt)
    elif git('diff', '--cached', '--quiet', cwd=wt, check=False).returncode != 0:
        git('commit', '-m', f'Rebuild the DLL from {branch}\'s sources', cwd=wt)

    ff = git('merge', '--ff-only', branch, cwd=dev, check=False)
    if ff.returncode != 0:
        sys.exit(f'land: could not fast-forward develop in {dev} (it moved meanwhile, or local edits there '
                 f'clash); {branch} is checked and committed, so run land again:\n{ff.stdout}{ff.stderr}')
    head = git('log', '-1', '--format=%h %s', cwd=dev).stdout.strip()
    print(f'\nland: develop is now {head}. To play it, close the editor and run SCons in {dev}.')


if __name__ == '__main__':
    main()
