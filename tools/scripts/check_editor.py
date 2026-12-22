#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tries the running map editor (docs/modding/map-editor.md) through its automation tools and its console.

Each group of checks (tests/editor/editor_checks.py) starts a game of its own, off the screen and muted, on a mod it
makes in the work directory, and compares what the tools answer and what the save writes. The groups run at the same
time, two games at once. Exit code 0: all hold; 1: something does not, or a log holds an error; 77: no imported data.

    python3 tools/scripts/check_editor.py --build build                 every group, about a minute
    python3 tools/scripts/check_editor.py --build build --only window   one of them
"""
import argparse
import sys
import tempfile
import time
import traceback
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tests' / 'editor'))
import editor_checks  # noqa: E402
from editor_driver import CheckError, Editor  # noqa: E402

SKIP = 77


def run(args, work, name, check):
    """(the group's name, seconds, what is wrong with it)"""
    began = time.monotonic()
    wrong = []
    editor = Editor(args.build, work / name, args.map, fps=args.fps)
    try:
        with editor:
            try:
                check(editor)
                editor.frames(2)
            except CheckError as error:
                line = traceback.extract_tb(error.__traceback__)
                at = next((f.lineno for f in reversed(line) if f.filename.endswith('editor_checks.py')), 0)
                wrong.append('editor_checks.py:%d: %s' % (at, error))
            wrong += ['in the log: ' + line for line in editor.log_errors()[:5]]
    except CheckError as error:
        wrong.append(str(error))
    except Exception:  # a mistake of the checks is told with its place, and the other groups go on
        wrong.append(traceback.format_exc())
    return name, time.monotonic() - began, wrong


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--build', default='build', type=Path, help='the build directory with an imported gamedata/')
    parser.add_argument('--map', default='map0_s01', help='the map the mod is made on')
    parser.add_argument('--only', action='append', help='a group: %s' % ', '.join(editor_checks.GROUPS))
    parser.add_argument('--games', type=int, default=2, help='games at the same time')
    parser.add_argument('--fps', type=int, default=60)
    parser.add_argument('--work-dir', type=Path, help='kept afterwards (logs, mods); left out: a temporary one')
    args = parser.parse_args()
    if not (args.build / 'gamedata' / 'version.cfg').is_file():
        print('SKIP: no imported game data in %s: import a disc image first (docs/DEVELOPMENT.md, section 4, step 4)'
              % (args.build / 'gamedata'))
        return SKIP
    every = editor_checks.GROUPS
    chosen = args.only or list(every)
    if unknown := [name for name in chosen if name not in every]:
        parser.error('no group %s' % ', '.join(unknown))
    with tempfile.TemporaryDirectory(prefix='sh_editor_') as temporary:
        work = args.work_dir or Path(temporary)
        with ThreadPoolExecutor(max_workers=max(args.games, 1)) as pool:
            done = list(pool.map(lambda name: run(args, work, name, every[name]), chosen))
    failed = 0
    for name, seconds, wrong in done:
        failed += bool(wrong)
        print('%-6s %-10s %5.1f s' % ('FAIL' if wrong else 'ok', name, seconds))
        for line in wrong:
            print('       ' + line.strip().replace('\n', '\n       '))
    print('%d of %d groups failed' % (failed, len(chosen)))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
