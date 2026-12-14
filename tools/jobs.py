"""How hard the build and check tools may push the machine, so several agents can run them at once.

ROTA_JOBS caps how many compiles or sim runs one tool starts at a time (default: every core).
lower_priority() drops the calling process below normal, which its child processes inherit, so
compiles and sim runs yield to the editor and the desktop.
"""
import os

JOBS = max(1, int(os.environ.get('ROTA_JOBS') or os.cpu_count() or 1))


def lower_priority():
    if os.name == 'nt':
        import ctypes
        ctypes.windll.kernel32.SetPriorityClass(ctypes.c_void_p(-1), 0x4000)  # this process, BELOW_NORMAL_PRIORITY_CLASS
    elif os.nice(0) < 5:
        os.nice(5 - os.nice(0))
