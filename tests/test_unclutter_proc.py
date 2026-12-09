"""Linux procfs tests with harmless Bash processes in place of X11 clients."""
import contextlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / 'clock-kiosk.sh'


@unittest.skipUnless(sys.platform.startswith('linux'), 'requires Linux procfs')
class UnclutterProcTests(unittest.TestCase):
    @contextlib.contextmanager
    def process(self, name, *, alias=False, deleted=False, other_link=False, argv=(), display=':0'):
        with tempfile.TemporaryDirectory() as temp:
            executable = Path(temp) / name
            shutil.copy2('/bin/bash', executable)
            if other_link:
                os.link(executable, Path(temp) / 'remaining-link')
            configured = Path(temp) / 'unclutter'
            if configured == executable:
                launch = executable
            elif alias:
                configured.symlink_to(executable.name)
                launch = configured
            else:
                launch = executable
            with subprocess.Popen(
                [str(launch), '-c', 'IFS= read -r ignored', 'fixture', *argv],
                stdin=subprocess.PIPE, env=dict(os.environ, DISPLAY=display),
            ) as child:
                try:
                    proc = Path('/proc') / str(child.pid)
                    deadline = time.monotonic() + 2
                    while os.readlink(proc / 'exe') != str(executable):
                        if time.monotonic() >= deadline:
                            self.fail('fixture executable did not become observable')
                        time.sleep(0.01)
                    if deleted:
                        executable.unlink()
                        self.assertEqual(os.readlink(proc / 'exe'), f'{executable} (deleted)')
                    yield child.pid, str(configured)
                finally:
                    child.stdin.close()
                    child.wait(timeout=3)

    def classify(self, pid, configured, *, inspect_signal=False):
        source, entry = SCRIPT.read_text().rsplit('\nmain "$@"', 1)
        self.assertFalse(entry.strip())
        # Bind only the configured path and target UID to the isolated fixture.
        for original, fixture in (
            ('readonly UNCLUTTER=/usr/bin/unclutter', 'readonly UNCLUTTER=$1'),
            ('readonly TARGET_UID="$(id -u "$TARGET_USER" 2>/dev/null || true)"', 'readonly TARGET_UID=$UID'),
        ):
            self.assertEqual(source.count(original), 1)
            source = source.replace(original, fixture)
        driver = r'''
all=$(unclutter_pids) || exit 97
on_target=$(unclutter_target_pids) || exit 98
if [[ $'\n'$all$'\n' == *$'\n'"$2"$'\n'* ]]; then printf 'all\n'; fi
if [[ $'\n'$on_target$'\n' == *$'\n'"$2"$'\n'* ]]; then printf 'target\n'; fi
'''
        if inspect_signal:
            driver += "\nkill() { printf 'signal %s\\n' \"$1\"; }\nsignal_unclutter TERM \"$2\"\nsignal_unclutter KILL \"$2\"\n"
        result = subprocess.run(['/bin/bash', '-s', '--', configured, str(pid)],
                                input=source + '\n' + driver, capture_output=True,
                                text=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout.splitlines()

    def test_symlink_to_classic_uses_explicit_display(self):
        with self.process('unclutter-classic', alias=True, argv=('-display', ':0'), display=':1') as args:
            self.assertEqual(self.classify(*args), ['all', 'target'])

    def test_direct_classic_with_truncated_comm(self):
        with self.process('unclutter-classic') as args:
            pid, _ = args
            self.assertEqual(Path(f'/proc/{pid}/comm').read_text().strip(), 'unclutter-class')
            self.assertEqual(self.classify(*args), ['all', 'target'])

    def test_xfixes_and_deleted_executable(self):
        for name, deleted in (('unclutter-xfixes', False), ('unclutter-classic', True)):
            with self.subTest(name=name), self.process(name, deleted=deleted) as args:
                self.assertEqual(self.classify(*args), ['all', 'target'])

    def test_configured_canonical_path(self):
        with self.process('custom-helper', alias=True) as args:
            self.assertEqual(self.classify(*args), ['all', 'target'])

    def test_non_target_display_excluded(self):
        for argv, display in ((('--display=:1',), ':0'), ((), ':1')):
            with self.subTest(argv=argv), self.process('unclutter-classic', argv=argv, display=display) as args:
                self.assertEqual(self.classify(*args), ['all'])

    def test_unrelated_executable_excluded(self):
        with self.process('unrelated', argv=('-display', ':0')) as args:
            self.assertEqual(self.classify(*args), [])

    def test_executable_with_literal_trailing_newline_is_not_a_named_helper(self):
        with self.process('unclutter-classic\n', argv=('-display', ':0')) as args:
            self.assertEqual(self.classify(*args), [])

    def test_unlinked_custom_path_requires_executable_configured_command(self):
        with self.process('custom-helper', alias=True, deleted=True) as args:
            self.assertFalse(os.access(args[1], os.X_OK))
            self.assertEqual(self.classify(*args), [])

    def test_literal_deleted_suffix_is_not_a_kernel_deletion_marker(self):
        with self.process('unclutter-classic (deleted)', argv=('-display', ':0')) as args:
            self.assertEqual(self.classify(*args, inspect_signal=True), [])

    def test_deleted_named_helper_remains_a_target(self):
        with self.process('unclutter-classic', deleted=True, argv=('-display', ':0')) as args:
            self.assertEqual(self.classify(*args, inspect_signal=True), ['all', 'target', 'signal -TERM', 'signal -KILL'])

    def test_configured_live_literal_deleted_suffix_matches_exactly(self):
        with self.process('custom-helper (deleted)', alias=True) as args:
            self.assertEqual(self.classify(*args), ['all', 'target'])

    def test_unlinked_name_with_remaining_hardlink_does_not_authorize_signal(self):
        with self.process('unclutter-classic', deleted=True, other_link=True) as args:
            self.assertEqual(self.classify(*args, inspect_signal=True), [])
