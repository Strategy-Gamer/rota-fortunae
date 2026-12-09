"""The build ID: a SHA-256 of the sources the game's DLL is built from.

SCons embeds it in the DLL (SimWorld.get_build_id), and the playtest runner recomputes it from the
working tree, so results from a DLL that doesn't match the sources are refused. project/Tools/
playtest.gd computes the same digest in GDScript; change both or neither.

  py tools/build_id.py    prints the working tree's build ID
"""
import hashlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
EXCLUDED = ('src/gen/', 'src/physical/')  # generated, and the renderer's own library


def sources(repo=REPO):
    files = []
    for path in (repo / 'src').rglob('*'):
        rel = path.relative_to(repo).as_posix()
        if path.suffix in ('.cpp', '.h') and not rel.startswith(EXCLUDED):
            files.append(rel)
    return sorted(files)


def digest(repo=REPO):
    h = hashlib.sha256()
    for rel in sources(repo):
        h.update(rel.encode() + b'\n')
        h.update((repo / rel).read_bytes())
    return h.hexdigest()


if __name__ == '__main__':
    print(digest())
