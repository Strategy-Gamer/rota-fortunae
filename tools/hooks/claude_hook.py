"""Claude Code hooks for the AGENTS.md rules an agent could break in one tool call.

  pre   before Edit/Write/shell: deny protected paths and history-rewriting or editor-killing commands
  post  after Edit/Write: lint the edited file and hand the findings back to the agent
  stop  before the agent ends its turn: ask for `tools/check.py fast` if sources changed since it passed

Reads the hook's JSON on stdin and answers with JSON on stdout; .claude/settings.json wires it in.
"""
import json
import os
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

DENY_PATHS = [  # (pattern on the repo-relative path, lowercased, why)
    (r'^godot-cpp/', 'godot-cpp/ is a vendored submodule; never edit it (AGENTS.md).'),
    (r'^(project/)?bin/.*\.dll$', 'the DLL is a build output; build it with SCons instead.'),
]
ASK_PATHS = [
    (r'^planning/.*\.py$', 'Planning/ models are the dev\'s; edit them only when asked, and commit with a '
                           'Dev-Approved: trailer (AGENTS.md).'),
]
DENY_COMMANDS = [  # matched per line, case-insensitively, so a commit message on later lines can't trip one
    (r'\b(taskkill|stop-process|kill|pkill|killall)\b.*godot|godot.*\|\s*stop-process',
     'never kill the dev\'s Godot editor; if the DLL is locked, tell the dev (AGENTS.md).'),
    (r'\bgit\b.*\bpush\b.*(\s--force|\s-f\b|\s\+\S)', 'never force-push (AGENTS.md).'),
    (r'\bgit\b.*\bpush\b.*\bmain\b', 'never push to main; the dev promotes develop after playtesting (AGENTS.md).'),
    (r'\bgit\b.*\breset\b.*--hard', 'reset --hard discards work; ask the dev.'),
    (r'\bgit\b.*\bcommit\b.*--amend', 'never rewrite history; make a new commit (AGENTS.md).'),
    (r'\bgit\b.*\brebase\b', 'never rewrite history (AGENTS.md).'),
]
LINTED = ('.cpp', '.h', '.gd')
STAMPED = ('src/', 'tests/', 'tools/', 'project/tools/', 'sconstruct')


def repo_relative(file_path):
    rel = os.path.relpath(os.path.normcase(os.path.abspath(file_path)), os.path.normcase(str(REPO)))
    return None if rel.startswith('..') else rel.replace('\\', '/').lower()


def decide(decision, reason):
    return {'hookSpecificOutput': {'hookEventName': 'PreToolUse', 'permissionDecision': decision,
                                   'permissionDecisionReason': reason}}


def pre(event):
    tool_input = event.get('tool_input', {})
    if 'command' in tool_input:
        for line in tool_input['command'].lower().splitlines():
            for pattern, why in DENY_COMMANDS:
                if re.search(pattern, line):
                    return decide('deny', why)
        return None
    path = tool_input.get('file_path') or tool_input.get('notebook_path')
    rel = path and repo_relative(path)
    if not rel:
        return None
    for rules, decision in ((DENY_PATHS, 'deny'), (ASK_PATHS, 'ask')):
        for pattern, why in rules:
            if re.search(pattern, rel):
                return decide(decision, why)
    return None


def post(event):
    path = event.get('tool_input', {}).get('file_path', '')
    if not path.endswith(LINTED) or not repo_relative(path):
        return None
    r = subprocess.run([sys.executable, str(REPO / 'tools' / 'lint.py'), path],
                       cwd=REPO, capture_output=True, text=True)
    if r.returncode == 0:
        return None
    return {'decision': 'block', 'reason': 'tools/lint.py on the file you just edited:\n' + r.stdout + r.stderr}


def stop(event):
    if event.get('stop_hook_active'):
        return None
    status = subprocess.run(['git', 'status', '--porcelain'], cwd=REPO, capture_output=True, text=True).stdout
    changed = [l[3:].strip('"') for l in status.splitlines()]
    if not any(c.lower().startswith(STAMPED) for c in changed):
        return None
    ok = subprocess.run([sys.executable, str(REPO / 'tools' / 'check.py'), 'stamp-ok'], cwd=REPO).returncode == 0
    if ok:
        return None
    return {'decision': 'block',
            'reason': 'Sources changed since `py tools/check.py fast` last passed. Run it and quote its summary '
                      'line, or say plainly why you are not running it.'}


def main():
    event = json.loads(sys.stdin.read() or '{}')
    out = {'pre': pre, 'post': post, 'stop': stop}[sys.argv[1]](event)
    if out:
        print(json.dumps(out))
    return 0


if __name__ == '__main__':
    sys.exit(main())
