# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright 2026 Vladislav Tislenko (keklick1337)
"""The running map editor for tools/scripts/check_editor.py: a game of its own directory, muted and off the screen,
with a mod made for the run; its automation tools (--mapeditor-mcp) and its console (--command-inbox)."""
import http.client
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'replay'))
import sh_replay  # noqa: E402  (the run directory, the pinned settings and what counts as an error in a log)

MOD = 'editor_check'
MOD_JSON = {'format': 1, 'id': MOD, 'name': 'Editor check', 'version': '1.0.0', 'api': '^1.0', 'gameplay': True,
            'description': 'Made by tools/scripts/check_editor.py for one run.', 'authors': ['nobody']}
START_SECONDS = 60


class CheckError(Exception):
    """A check that did not hold."""


class ToolError(CheckError):
    """A tool that answered with an error."""


def check(condition, text):
    if not condition:
        raise CheckError(text)


class Route:
    """What sh_replay.prepare_run_dir reads of a route."""
    console = ()

    def __init__(self, fps):
        self.config = [('mods_dir', ''), ('fps_cap', str(fps)), ('map', 'map0_s01'), ('skip_intros', '2')]


def free_port():
    with socket.socket() as s:
        s.bind(('127.0.0.1', 0))
        return s.getsockname()[1]


class Editor:
    """One game with the editor open: a context manager."""

    def __init__(self, build, work, game_map, mod=None, fps=30, resolution='1280x720', options=()):
        self.build, self.work = Path(build).resolve(), Path(work).resolve()
        self.map, self.fps, self.resolution, self.options = game_map, fps, resolution, list(options)
        self.mod = Path(mod).resolve() if mod else self.work / 'mod' / MOD
        self.log = self.work / 'game.log'
        self.inbox = self.work / 'inbox'
        self.proc = self.http = None
        self.requests = 0
        self.allowed = []  # patterns of log lines a check provokes on purpose

    # --- the process ---

    def __enter__(self):
        shutil.rmtree(self.work, ignore_errors=True)
        self.work.mkdir(parents=True)
        if not self.mod.exists():
            self.mod.mkdir(parents=True)
            (self.mod / 'mod.json').write_text(json.dumps(MOD_JSON, indent=2) + '\n', encoding='utf-8')
        sh_replay.prepare_run_dir(str(self.work / 'run'), str(self.build), Route(self.fps), self.resolution)
        try:
            self.start()
        except BaseException:
            self.stop()
            raise
        return self

    def __exit__(self, *_):
        self.stop()

    def start(self):
        env = dict(os.environ, SDL_VIDEODRIVER='offscreen', ALSOFT_DRIVERS='null', SDL_AUDIODRIVER='dummy',
                   SH_DIALOGS_TO_CONSOLE='1')
        # What the system's libraries and the game's own start keep to the end is not the editor's.
        env.setdefault('ASAN_OPTIONS', 'detect_leaks=0')
        self.port = free_port()
        self.inbox.mkdir(exist_ok=True)
        args = [str(self.work / 'run' / sh_replay.EXE_NAME), '--mapeditor', '--map', self.map, '--mod', str(self.mod),
                '--mapeditor-mcp=%d' % self.port, '--command-inbox', str(self.inbox), '--dialogs-to-console',
                *self.options]
        with open(self.log, 'ab') as log:
            self.proc = subprocess.Popen(args, cwd=self.work / 'run', env=env, stdout=log, stderr=subprocess.STDOUT)
        end = time.monotonic() + START_SECONDS
        while time.monotonic() < end:
            self.alive()
            try:
                self.http = http.client.HTTPConnection('127.0.0.1', self.port, timeout=60)
                self.http.connect()
                if self.tool('get_scene').get('editor_open'):
                    return
            except (OSError, http.client.HTTPException, ToolError):
                pass
            time.sleep(0.2)
        raise CheckError('the editor did not open in %d seconds (%s)' % (START_SECONDS, self.log))

    def stop(self):
        if self.http:
            self.http.close()
        if self.proc and self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()

    def alive(self):
        if self.proc.poll() is not None:
            tail = self.log.read_bytes()[-1500:].decode('utf-8', 'replace')
            raise CheckError('the game ended with code %s:\n%s' % (self.proc.returncode, tail))

    # --- the tools ---

    def ask(self, name, /, **arguments):
        """(answer, error text) of a tool."""
        self.requests += 1
        body = json.dumps({'jsonrpc': '2.0', 'id': self.requests, 'method': 'tools/call',
                           'params': {'name': name, 'arguments': arguments}})
        try:
            self.http.request('POST', '/mcp', body, {'Content-Type': 'application/json'})
            answer = json.loads(self.http.getresponse().read())
        except (OSError, http.client.HTTPException, ValueError) as e:
            self.http.close()
            time.sleep(0.3)
            self.alive()
            raise CheckError('%s %s: no answer (%r)' % (name, arguments, e)) from e
        if 'error' in answer:
            return None, answer['error']['message']
        result = answer['result']
        if result.get('isError'):
            return None, result['content'][0]['text']
        return result.get('structuredContent', {}), None

    def tool(self, name, /, **arguments):
        answer, error = self.ask(name, **arguments)
        if error is not None:
            raise ToolError('%s %s: %s' % (name, json.dumps(arguments), error))
        return answer

    def refused(self, name, /, **arguments):
        """The error a tool must answer with."""
        answer, error = self.ask(name, **arguments)
        check(error, '%s %s was taken: %s' % (name, json.dumps(arguments), json.dumps(answer)[:200]))
        return error

    def op(self, op, /, **arguments):
        return self.tool('mesh_op', op=op, **arguments)

    # --- the console ---

    def console(self, *commands, frames=0):
        """Runs console commands and returns what they print; then waits `frames` pictures."""
        self.requests += 1
        reply = self.inbox / 'reply.txt'
        part = self.inbox / 'command.tmp'
        part.write_text('#%d\n%s\n' % (self.requests, '\n'.join(commands)), encoding='utf-8')
        part.rename(self.inbox / 'command.txt')
        end = time.monotonic() + 20
        while time.monotonic() < end:
            self.alive()
            try:
                lines = reply.read_text(encoding='utf-8').split('\n')
            except OSError:
                lines = ['']
            if lines[0] == '#%d' % self.requests:
                self.frames(frames)
                return lines[1:lines.index('#end')]
            time.sleep(0.01)
        raise CheckError('the console did not answer: %s' % '; '.join(commands))

    def frames(self, count):
        """Each question is answered by one frame of the editor."""
        for _ in range(count):
            self.ask('list_maps')

    def key(self, *names):
        for name in names:
            self.console('editorkey ' + name, frames=4)

    # --- what the editor holds and what it wrote ---

    def scene(self):
        return self.tool('get_scene')

    def things(self):
        return {item['key']: item for item in self.scene()['items']}

    def files(self):
        """The mod's own files with their bytes, without backups and work files."""
        out = {}
        for path in sorted(self.mod.rglob('*')):
            name = path.relative_to(self.mod).as_posix()
            if path.is_file() and not name.startswith('.'):
                out[name] = path.read_bytes()
        return out

    def mesh(self, **arguments):
        """The open mesh without what the answer adds to it (the limits of the list)."""
        return self.tool('mesh_get', limit=100000, **arguments)

    def log_errors(self):
        lines = sh_replay.log_errors(str(self.log))
        lines += [line for line in self.log.read_text(encoding='utf-8', errors='replace').split('\n')
                  if re.search(r'AddressSanitizer|runtime error:', line)]
        return [line for line in lines if not any(re.search(p, line) for p in self.allowed)]
