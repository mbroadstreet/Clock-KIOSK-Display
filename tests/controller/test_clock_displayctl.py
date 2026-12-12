"""Run in a private /dev/shm TMPDIR with CLOCK_TEST_FIXTURE pointing to the built ELF."""
import contextlib
import ctypes
import fcntl
import io
import json
import os
from pathlib import Path
import runpy
import select
import shutil
import signal
import socket
import stat
import subprocess
import tempfile
import time
import unittest
from unittest import mock


ADAPTER = Path(__file__).resolve().parents[2] / 'tools' / 'clock-displayctl'


class ControllerTests(unittest.TestCase):
    def setUp(self):
        scratch = Path(tempfile.gettempdir()).resolve()
        self.assertIn(Path('/dev/shm'), scratch.parents, 'bind TMPDIR to a disposable /dev/shm directory')
        temp = tempfile.TemporaryDirectory(prefix='ctl-', dir=scratch)
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.runtime = self.root / 'runtime'
        self.runtime.mkdir(mode=0o700)
        self.binary = self.root / 'fixture'
        shutil.copyfile(os.environ['CLOCK_TEST_FIXTURE'], self.binary)
        self.binary.chmod(0o700)
        self.state = self.runtime / 'clock-kiosk-display' / 'state.json'
        self.env = {
            'PATH': os.defpath, 'HOME': str(self.root), 'XDG_RUNTIME_DIR': str(self.runtime),
            'PYTHONDONTWRITEBYTECODE': '1', 'LANG': 'C.UTF-8', 'CLOCK_DISPLAY_BACKEND': 'dummy',
            'CLOCK_DISPLAY_TEST_ROOT': str(self.root), 'CLOCK_DISPLAY_BIN': str(self.binary),
        }
        self.commands = self.root / 'commands'
        self.commands.mkdir()
        self.env['PATH'] = str(self.commands) + os.pathsep + os.defpath
        self.stub_session()
        libc = ctypes.CDLL(None, use_errno=True)
        previous = ctypes.c_int()
        self.assertEqual(libc.prctl(37, ctypes.byref(previous), 0, 0, 0), 0, ctypes.get_errno())
        self.assertEqual(libc.prctl(36, 1, 0, 0, 0), 0, ctypes.get_errno())
        self.addCleanup(libc.prctl, 36, previous.value, 0, 0, 0)
        self.before = self.children()
        self.addCleanup(self.cleanup_children)

    def children(self):
        path = Path('/proc/self/task') / str(os.getpid()) / 'children'
        try:
            return {int(pid) for pid in path.read_text().split()}
        except FileNotFoundError:
            # Some Bullseye kernels do not expose task/children. The stat
            # comm field can contain spaces and parentheses; split after it.
            parent = os.getpid()
            children = set()
            for entry in Path('/proc').iterdir():
                if not entry.name.isascii() or not entry.name.isdecimal():
                    continue
                try:
                    row = (entry / 'stat').read_bytes()
                except (FileNotFoundError, ProcessLookupError):
                    continue  # Process disappeared during the census.
                if int(row.rsplit(b') ', 1)[1].split()[1]) == parent:
                    children.add(int(entry.name))
            return children

    def cleanup_children(self):
        # The temporary subreaper owns these fixture children only. SIGKILL is
        # an emergency test teardown, never a controller code path.
        deadline = time.monotonic() + 2
        while self.children() - self.before:
            for pid in self.children() - self.before:
                try:
                    fd = os.pidfd_open(pid)
                except ProcessLookupError:
                    continue
                try:
                    if pid in self.children():
                        try:
                            signal.pidfd_send_signal(fd, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                    os.waitpid(pid, os.WNOHANG)
                finally:
                    os.close(fd)
            self.assertLess(time.monotonic(), deadline, 'fixture child leaked')
            time.sleep(0.01)

    def reap(self, pid, sig):
        deadline = time.monotonic() + 2
        while True:
            child, status = os.waitpid(pid, os.WNOHANG)
            if child:
                self.assertTrue(os.WIFSIGNALED(status), status)
                self.assertEqual(os.WTERMSIG(status), sig)
                return
            self.assertLess(time.monotonic(), deadline, 'fixture was not reaped')
            time.sleep(0.01)

    def call(self, rc, *args, **extra):
        result = subprocess.run([str(ADAPTER), *args], cwd=self.root, env=dict(self.env, **extra),
                                stdin=subprocess.DEVNULL, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, rc, (args, result.stdout, result.stderr))
        if args == ('status', '--is-active'):
            self.assertEqual(result.stdout, b'')
        return result

    def status(self, rc, **extra):
        return self.call(rc, 'status', '--is-active', **extra)

    def start(self, **extra):
        self.call(0, 'start', **extra)
        info = self.state.lstat()
        self.assertEqual(stat.S_IMODE(info.st_mode), 0o600)
        self.assertEqual((info.st_uid, info.st_nlink), (os.geteuid(), 1))
        return json.loads(self.state.read_bytes())

    def child_env(self, pid):
        return (Path('/proc') / str(pid) / 'environ').read_bytes().split(b'\0')

    def signal_fixture(self, pid, sig):
        self.assertIn(pid, self.children() - self.before)
        fd = os.pidfd_open(pid)
        try:
            self.assertIn(pid, self.children() - self.before)
            signal.pidfd_send_signal(fd, sig)
        finally:
            os.close(fd)

    def stub_session(self, sessions=(), manager='', broken=False):
        for name in ('loginctl', 'systemctl'):
            stub = self.commands / name
            stub.write_text('#!/usr/bin/python3\n' + f'sessions = {dict(sessions)!r}\nmanager = {manager!r}\n' +
                            f'broken = {broken!r}\n' + r'''import sys
from pathlib import Path
with Path('session-queries').open('a') as log:
    print(Path(sys.argv[0]).name, *sys.argv[1:], file=log)
if broken:
    sys.exit(1)
if sys.argv[1] == 'list-sessions':
    print('\n'.join(sessions))
elif sys.argv[1] == 'show-session':
    print(sessions[sys.argv[2]])
elif sys.argv[1:] == ['--user', 'show-environment']:
    print(manager)
else:
    sys.exit(2)
''')
            stub.chmod(0o700)

    def desktop(self, kind='x11', remote='no', leader=''):
        return f'User={os.getuid()}\nState=active\nRemote={remote}\nType={kind}\nDisplay=:43123\nLeader={leader}'

    def test_bare_ssh_x11(self):
        auth = self.root / 'authority'
        auth.touch(mode=0o600)
        self.stub_session([('c1', self.desktop())], f'DISPLAY=:43123\nXAUTHORITY={auth}')
        row = self.start(CLOCK_DISPLAY_BACKEND='auto')
        pid = row['identity'][0]
        self.assertIn(b'DISPLAY=:43123', self.child_env(pid))
        self.assertIn(os.fsencode(f'XAUTHORITY={auth}'), self.child_env(pid))
        self.call(0, 'stop')
        self.reap(pid, signal.SIGTERM)

    def test_bare_ssh_wayland(self):
        path = self.runtime / 'wl-ssh'
        self.stub_session([('c1', self.desktop('wayland'))], f'WAYLAND_DISPLAY={path.name}')
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
            listener.bind(str(path))
            for extra in ({}, {'DISPLAY': ':99'}):
                row = self.start(CLOCK_DISPLAY_BACKEND='auto', **extra)
                pid = row['identity'][0]
                env = self.child_env(pid)
                self.assertIn(b'SDL_VIDEODRIVER=wayland', env)
                self.assertIn(b'WAYLAND_DISPLAY=wl-ssh', env)
                self.assertFalse(any(e.startswith((b'DISPLAY=', b'XAUTHORITY=')) for e in env))
                self.call(0, 'stop')
                self.reap(pid, signal.SIGTERM)

    def test_discovery_refuses_missing_ambiguous_remote_or_wrong_backend(self):
        local = self.desktop()
        for rows, backend, diagnostic, broken in (
            ([], 'auto', b'found 0', False),
            ([('c1', local), ('c2', local)], 'auto', b'found 2', False),
            ([('c1', self.desktop(remote='yes'))], 'auto', b'found 0', False),
            ([], 'auto', b'Cannot query graphical session via loginctl', True),
            ([('c1', local)], 'wayland', b'does not match', False),
            ([('c1', self.desktop('wayland'))], 'x11', b'does not match', False),
        ):
            with self.subTest(rows=rows, backend=backend):
                self.stub_session(rows, broken=broken)
                self.assertIn(diagnostic, self.call(1, 'start', CLOCK_DISPLAY_BACKEND=backend).stderr)
                self.assertEqual(list(self.runtime.iterdir()), [])

    def test_discovered_authority_must_be_unique_and_readable_regular(self):
        auth = self.root / 'authority'
        auth.touch(mode=0o600)
        proc_env = dict(self.env, DISPLAY=':43123', XAUTHORITY=str(auth))
        with subprocess.Popen(['/bin/sleep', '10'], env=proc_env) as leader:
            try:
                for manager, session, diagnostic in (
                    ('', self.desktop('x11').replace(':43123', ':43124'), b'absent or ambiguous'),
                    (f'DISPLAY=:43123\nXAUTHORITY={self.root}', self.desktop(leader=str(leader.pid)), b'absent or ambiguous'),
                    (f'DISPLAY=:43124\nXAUTHORITY={self.root}', self.desktop().replace(':43123', ':43124'), b'readable regular file'),
                    (f'DISPLAY=:43124\nXAUTHORITY={self.root / "missing"}', self.desktop().replace(':43123', ':43124'), b'No such file'),
                ):
                    with self.subTest(diagnostic=diagnostic, manager=manager):
                        self.stub_session([('c1', session)], manager)
                        self.assertIn(diagnostic, self.call(1, 'start', CLOCK_DISPLAY_BACKEND='auto').stderr)
                        self.assertEqual(list(self.runtime.iterdir()), [])
            finally:
                leader.terminate()

    def test_explicit_session_validation_never_discovers(self):
        self.stub_session(broken=True)
        for env in ({'XDG_SESSION_TYPE': 'x11'}, {'XDG_SESSION_TYPE': 'wayland'}, {'WAYLAND_DISPLAY': '../bad'},
                    {'DISPLAY': 'remote.invalid:0', 'XAUTHORITY': '/unused'}):
            self.call(1, 'start', CLOCK_DISPLAY_BACKEND='auto', **env)
        self.assertFalse((self.root / 'session-queries').exists())
        self.assertEqual(list(self.runtime.iterdir()), [])

    def test_x11_validation_and_child_binding(self):
        args = {'CLOCK_DISPLAY_BACKEND': 'x11'}
        self.call(1, 'start', **args)
        self.assertEqual(list(self.runtime.iterdir()), [])
        auth = self.root / 'fixture-authority'
        self.call(1, 'start', **args, DISPLAY=':4', XAUTHORITY=str(auth))
        auth.touch(mode=0o600)
        self.call(1, 'start', **args, DISPLAY='remote.invalid:0', XAUTHORITY=str(auth))
        row = self.start(**args, DISPLAY=':4.0', XAUTHORITY=str(auth))
        pid = row['identity'][0]
        env = self.child_env(pid)
        self.assertIn(b'SDL_VIDEODRIVER=x11', env)
        self.assertIn(b'DISPLAY=:4.0', env)
        self.assertIn(os.fsencode('XAUTHORITY=' + str(auth)), env)
        self.call(1, 'start', **args, DISPLAY=':5', XAUTHORITY=str(auth))
        self.assertEqual(self.children() - self.before, {pid})
        self.call(0, 'stop')
        self.reap(pid, signal.SIGTERM)
        self.status(3)

    def test_wayland_validation_and_auto_selection(self):
        args = {'CLOCK_DISPLAY_BACKEND': 'wayland'}
        self.call(1, 'start', **args, WAYLAND_DISPLAY='../other')
        path = self.runtime / 'wl-test'
        path.touch()
        self.call(1, 'start', **args, WAYLAND_DISPLAY=path.name)
        path.unlink()
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
            listener.bind(str(path))
            listener.listen(1)
            row = self.start(CLOCK_DISPLAY_BACKEND='auto', XDG_SESSION_TYPE='wayland', WAYLAND_DISPLAY=path.name,
                             DISPLAY=':9', XAUTHORITY='/unused')
            pid = row['identity'][0]
            env = self.child_env(pid)
            self.assertIn(b'SDL_VIDEODRIVER=wayland', env)
            self.assertIn(b'WAYLAND_DISPLAY=wl-test', env)
            self.assertFalse(any(item.startswith((b'DISPLAY=', b'XAUTHORITY=')) for item in env))
            self.call(0, 'stop')
            self.reap(pid, signal.SIGTERM)
        self.status(3)

    def test_cold_status_and_rejected_cli_do_not_write(self):
        self.status(3)
        for argv in ((), ('status',), ('status', '--is'), ('start', '--help'), ('stop', 'extra'), ('launch',)):
            self.call(2, *argv, XDG_RUNTIME_DIR='/does/not/exist')
        self.assertEqual(list(self.runtime.iterdir()), [])

    def test_failed_launch_does_not_claim_activity(self):
        self.call(1, 'start', CLOCK_TEST_FAST_EXIT='1')
        self.status(3)
        self.assertEqual(self.children() - self.before, set())

    def test_term_timeout_leaves_original_alive(self):
        row = self.start(CLOCK_TEST_IGNORE_TERM='1')
        pid = row['identity'][0]
        with contextlib.ExitStack() as stack:
            fd = os.pidfd_open(pid)
            stack.callback(os.close, fd)
            watcher = select.poll()
            watcher.register(fd, select.POLLIN)
            then = time.monotonic()
            outcome = self.call(1, 'stop')
            elapsed = time.monotonic() - then
            self.assertIn(b'SIGTERM grace period', outcome.stderr)
            self.assertGreaterEqual(elapsed, 4.8)
            self.assertLess(elapsed, 8.0)
            self.assertEqual(watcher.poll(0), [])
            self.assertEqual(json.loads(self.state.read_bytes()), row)
            self.status(0)
        self.signal_fixture(pid, signal.SIGUSR1)
        self.reap(pid, signal.SIGUSR1)
        self.status(3)

    def test_owned_residual_is_active_until_stop(self):
        row = self.start(CLOCK_TEST_RESIDUAL='1')
        pid = row['identity'][0]
        child = int((self.runtime / 'descendant.pid').read_text())
        self.signal_fixture(pid, signal.SIGTERM)
        self.reap(pid, signal.SIGTERM)
        self.assertIn(child, self.children() - self.before)
        self.status(0)
        self.call(1, 'start')
        self.call(0, 'stop')
        self.reap(child, signal.SIGTERM)
        self.status(3)

    def test_unsafe_corrupt_missing_and_linked_state_are_errors(self):
        row = self.start()
        raw = self.state.read_bytes()
        self.state.write_bytes(b'{corrupt')
        self.status(1)
        self.call(1, 'stop')
        self.state.unlink()
        self.status(1)
        target = self.root / 'foreign-state'
        target.write_bytes(raw)
        target.chmod(0o600)
        self.state.symlink_to(target)
        self.status(1)
        self.state.unlink()
        os.link(target, self.state)
        self.status(1)
        self.state.unlink()
        self.state.write_bytes(raw)
        self.state.chmod(0o644)
        self.status(1)
        self.state.chmod(0o600)
        self.status(0)
        self.call(0, 'stop')
        self.reap(row['identity'][0], signal.SIGTERM)
        self.status(3)

    def test_wrong_owner_record_is_silent_error(self):
        row = self.start()
        state_info = self.state.stat()
        real_fstat = os.fstat
        entry = runpy.run_path(str(ADAPTER))['main']

        def wrong_uid(fd):
            info = real_fstat(fd)
            if (info.st_dev, info.st_ino) == (state_info.st_dev, state_info.st_ino):
                # Model only the UID input (this suite must not chown or use sudo).
                fields = list(info)
                fields[4] = os.geteuid() + 1
                return os.stat_result(fields)
            return info

        output, errors = io.StringIO(), io.StringIO()
        previous_umask = os.umask(0o077)
        try:
            with mock.patch.dict(os.environ, self.env, clear=True), mock.patch.object(os, 'fstat', wrong_uid), \
                    contextlib.redirect_stdout(output), contextlib.redirect_stderr(errors):
                self.assertEqual(entry(['status', '--is-active']), 1)
        finally:
            os.umask(previous_umask)
        self.assertEqual(output.getvalue(), '')
        self.assertIn('ownership', errors.getvalue())
        self.call(0, 'stop')
        self.reap(row['identity'][0], signal.SIGTERM)

    def test_stale_birth_tick_and_foreign_custody_refuse_signal(self):
        row = self.start()
        pid = row['identity'][0]
        original = self.state.read_bytes()
        row['identity'][1] += 1
        self.state.write_text(json.dumps(row))
        self.status(1)
        self.call(1, 'stop')
        self.assertIn(pid, self.children() - self.before)
        row = json.loads(original)
        row['token'] = '0' * 32
        self.state.write_text(json.dumps(row))
        self.status(1)
        self.call(1, 'stop')
        self.assertIn(pid, self.children() - self.before)
        # Restoration and real SIGTERM prove the refusal did not kill the child.
        self.state.write_bytes(original)
        self.call(0, 'stop')
        self.reap(pid, signal.SIGTERM)

    def test_inspection_error_never_means_stopped(self):
        self.runtime.chmod(0o755)
        self.status(1)
        self.runtime.chmod(0o700)
        self.status(3)
        row = self.start()
        lock = self.state.with_name('control.lock')
        lock.chmod(0o000)
        self.status(1)
        self.call(1, 'stop')
        lock.chmod(0o600)
        self.call(0, 'stop')
        self.reap(row['identity'][0], signal.SIGTERM)

    def test_exact_decoy_identity_without_custody_never_authorizes_signal(self):
        original = self.start()['identity'][0]
        saved = self.state.read_bytes()
        row = json.loads(saved)
        with subprocess.Popen([str(self.binary)], env={'PATH': os.defpath}, cwd=self.root,
                              stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                              start_new_session=True) as decoy:
            try:
                target = Path('/proc') / str(decoy.pid)
                ticks = int((target / 'stat').read_bytes().rsplit(b') ', 1)[1].split()[19])
                img = (target / 'exe').stat()
                row['identity'] = [decoy.pid, ticks, img.st_dev, img.st_ino]
                self.state.write_text(json.dumps(row))
                self.status(1)
                self.call(1, 'stop')
                self.assertIsNone(decoy.poll())
                self.assertIn(original, self.children() - self.before)
            finally:
                if decoy.poll() is None:
                    self.signal_fixture(decoy.pid, signal.SIGTERM)
                self.assertEqual(decoy.wait(timeout=2), -signal.SIGTERM)
        self.state.write_bytes(saved)
        self.call(0, 'stop')
        self.reap(original, signal.SIGTERM)
        self.status(3)

    def test_lock_contention_and_no_detached_fd_leak(self):
        row = self.start()
        pid = row['identity'][0]
        fd_targets = {p.readlink() for p in (Path('/proc') / str(pid) / 'fd').iterdir()}
        lock = self.state.with_name('control.lock')
        self.assertNotIn(lock, fd_targets)
        self.assertNotIn(self.runtime, fd_targets)
        with lock.open('r+b') as file:
            fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
            with subprocess.Popen([str(ADAPTER), 'status', '--is-active'], env=self.env, cwd=self.root,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL) as child:
                with self.assertRaises(subprocess.TimeoutExpired):
                    child.communicate(timeout=0.25)
                fcntl.flock(file, fcntl.LOCK_UN)
                stdout, stderr = child.communicate(timeout=3)
                self.assertEqual((child.returncode, stdout, stderr), (0, b'', b''))
        self.call(0, 'stop')
        self.reap(pid, signal.SIGTERM)


if __name__ == '__main__':
    unittest.main()
