#!/usr/bin/env python3
"""Local Linux fixtures, not Chromium/X11/Pi acceptance. Standard library only.

Run with TMPDIR pointing at a private scratch directory outside the project.
No actual browser/Link application or signal is used. Real flock tests use only
fixture processes. All generated files live under the supplied scratch root.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
CLOCK = ROOT / "clock-kiosk.sh"
STUDIO = ROOT / "studio-display.sh"
BASH = shutil.which("bash")


# Windows-drive scratch has no POSIX mode metadata. Keep real flock, and model
# the mode/owner of this test's fallback directory only (no real /run writes).
FIXTURE_ACCOUNT = r'''
id() { printf '987654321\n'; }
stat() {
    if [[ "$*" == "-c %a -- $CLOCK_LOG_DIR" ]]; then printf '700\n';
    else command stat "$@"; fi
}
'''


class ClockTests(unittest.TestCase):
    def setUp(self):
        self.home = tempfile.TemporaryDirectory(prefix="clock-fixture-")
        self.addCleanup(self.home.cleanup)
        self.work = Path(self.home.name)
        self.source = CLOCK.read_text().rsplit('main "$@"', 1)[0]
        self.env = dict(os.environ, CLOCK_LOG_DIR=str(self.work / "logs"),
                        CLOCK_PROFILE=str(self.work / "profile"))

    def run_body(self, body, prelude="", timeout=10):
        script = (FIXTURE_ACCOUNT + self.source +
                  '\nrequire_pi() { :; }\n' + prelude + '\n' + body)
        return subprocess.run([BASH], input=script, text=True, capture_output=True,
                              cwd=self.work, env=self.env, timeout=timeout)

    def test_quiet_status_active(self):
        r = self.run_body('kiosk_pids() { printf "123\\n"; }; main status --is-active')
        self.assertEqual((r.returncode, r.stdout, r.stderr), (0, "", ""))

    def test_quiet_status_stopped(self):
        r = self.run_body('kiosk_pids() { :; }; main status --is-active')
        self.assertEqual((r.returncode, r.stdout, r.stderr), (3, "", ""))

    def test_quiet_status_error(self):
        r = self.run_body('kiosk_pids() { return 1; }; main status --is-active')
        self.assertEqual((r.returncode, r.stdout, r.stderr), (1, "", ""))

    def test_plain_status_contract(self):
        r = self.run_body('''
chromium_pids() { :; }; kiosk_pids() { :; }
unclutter_pids() { :; }; unclutter_target_pids() { :; }
openbox_pid() { return 1; }; main status
''')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Kiosk: no matching", r.stdout)
        self.assertIn("All unclutter process count", r.stdout)

    def test_invalid_url_before_lock_or_stop(self):
        for cmd in ("start", "restart"):
            with self.subTest(cmd=cmd):
                r = self.run_body('main ' + cmd + ' --disable-extensions', prelude='''
lock_lifecycle() { printf 'UNEXPECTED_LOCK'; }
stop_kiosk() { printf 'UNEXPECTED_STOP'; }
''')
                self.assertEqual(r.returncode, 1)
                self.assertEqual(r.stdout, "")

    def test_default_url_and_restart_order(self):
        r = self.run_body('main restart', prelude='''
lock_lifecycle() { printf 'lock\\n'; }
stop_kiosk() { printf 'stop\\n'; }
start_kiosk() { printf 'start:%s\\n' "$1"; }
''')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(r.stdout.splitlines(), ["lock", "stop", "start:file:///home/pi/Documents/index.html"])

    def test_restart_failed_stop_prevents_start(self):
        r = self.run_body('main restart', prelude='''
lock_lifecycle() { :; }; stop_kiosk() { return 1; }
start_kiosk() { printf UNEXPECTED; }
''')
        self.assertEqual((r.returncode, r.stdout), (1, ""))

    def test_lock_fallback_and_bound(self):
        r = self.run_body('lock_lifecycle', prelude='''
flock() { printf '%s\\n' "$*"; return 1; }
''')
        self.assertEqual(r.returncode, 1)
        self.assertIn("-x -w 15 9", r.stdout)
        self.assertTrue((self.work / "logs/clock-kiosk.lock").exists())

    def startup(self, timing="immediate", matches=True):
        # Produce synthetic PID 123 after the modeled launcher has been invoked.
        prelude = '''
check_local_url() { :; }; check_x11() { export DISPLAY=:0; }
resolve_chromium_launcher() { CHROMIUM=/fixture/chromium; }
start_unclutter() { :; }; chromium_pids() { :; }
kiosk_pids() { :; }; publish_state() { :; }
nohup() { printf '%s\\n' "$@" > launch-args; touch launched; }
proc_identity() { printf '1 456\\n'; }
sleep() { printf '%s\\n' "$1" >> sleeps; touch ready; }
kill() { printf 'UNEXPECTED_KILL'; return 1; }
'''
        if timing == "timeout":
            prelude += 'launch_root() { return 1; }\n'
        elif timing == "delayed":
            prelude += 'launch_root() { [[ -e ready ]] && printf "123 456 1 2\\n"; }\n'
        else:
            prelude += 'launch_root() { printf "123 456 1 2\\n"; }\n'
        observed = 'file:///fixture.html' if matches else 'file:///other.html'
        prelude += 'verify_state() { record_pid=123; record_url='+observed+'; }\n'
        r = self.run_body("trap 'wait || :' EXIT; lock_lifecycle; start_kiosk file:///fixture.html", prelude=prelude)
        return r

    def test_startup_immediate_flags_and_fd_closure(self):
        r = self.startup()
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse((self.work / "sleeps").exists())
        args = (self.work / "launch-args").read_text().splitlines()
        for flag in ("--password-store=basic", "--disable-sync", "--disable-background-networking",
                     "--disable-component-update", "--disable-extensions", "--noerrdialogs"):
            self.assertIn(flag, args)
        self.assertNotIn("--disable-infobars", args)
        self.assertIn('8>&- 9>&- </dev/null >"$CHROMIUM_LOG" 2>&1 &', self.source)
        self.assertIn('8>&- 9>&- </dev/null >"$UNCLUTTER_LOG" 2>&1 &', self.source)

    def test_startup_delayed(self):
        r = self.startup("delayed")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual((self.work / "sleeps").read_text().splitlines(), ["1"])

    def test_startup_timeout(self):
        r = self.startup("timeout")
        self.assertEqual(r.returncode, 1)
        self.assertEqual(len((self.work / "sleeps").read_text().splitlines()), 15)
        self.assertIn("within 15 seconds", r.stderr)
        self.assertIn(str(self.work / "logs/chromium.log"), r.stderr)

    def test_start_refuses_when_launcher_identity_cannot_be_captured(self):
        r = self.run_body('main start https://example.invalid/', prelude='''
check_local_url() { :; }; check_x11() { export DISPLAY=:0; }
resolve_chromium_launcher() { CHROMIUM=/fixture/chromium; }
start_unclutter() { :; }; chromium_pids() { :; }; kiosk_pids() { :; }
nohup() { return 0; }
proc_identity() { return 1; }
launch_root() { printf UNEXPECTED_POLL >&2; return 1; }
kill() { printf UNEXPECTED_SIGNAL >&2; }
''')
        self.assertEqual(r.returncode,1,r.stderr)
        self.assertIn('Cannot capture Chromium launcher PID',r.stderr)
        self.assertNotIn('UNEXPECTED',r.stderr)
        self.assertFalse((self.work/'logs/clock-kiosk.state').exists())

    def test_startup_url_mismatch_no_signal(self):
        r = self.startup(matches=False)
        self.assertEqual(r.returncode, 1)
        self.assertIn("Cannot publish and verify kiosk launch identity", r.stderr)
        self.assertNotIn("UNEXPECTED_KILL", r.stdout)

    def test_existing_mismatch_or_other_browser_no_launch(self):
        for kiosk in (True, False):
            with self.subTest(kiosk=kiosk):
                r = self.run_body('start_kiosk https://example.invalid/', prelude='''
check_local_url() { :; }
kiosk_pids() { ''' + ('printf "123\\n";' if kiosk else ':;') + ''' }
chromium_pids() { printf '456\\n'; }
kiosk_was_started_with_url() { return 1; }
nohup() { printf UNEXPECTED; }; kill() { printf UNEXPECTED; }
''')
                self.assertEqual(r.returncode, 1)
                self.assertEqual(r.stdout, "")

    def test_stop_unclutter_even_without_chromium(self):
        r = self.run_body('main stop', prelude='''
chromium_pids() { :; }
unclutter_target_pids() { [[ -e signaled ]] || printf '321\\n'; }
signal_unclutter() { printf '%s\\n' "$*"; touch signaled; }
sleep() { :; }
''')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("TERM 321", r.stdout)

    def test_unclutter_escalation_and_failure(self):
        r = self.run_body('stop_unclutter', prelude='''
unclutter_target_pids() { printf '321\\n'; }
signal_unclutter() { printf '%s\\n' "$*"; }
sleep() { :; }
''')
        self.assertEqual(r.returncode, 1)
        self.assertEqual(r.stdout.splitlines(), ["TERM 321", "KILL 321", "KILL 321", "KILL 321"])

    def test_unclutter_signals_only_revalidated_targets(self):
        r = self.run_body('signal_unclutter TERM 321 654', prelude='''
is_unclutter_on_target() { [[ "$1" == 321 ]]; }
kill() { printf '%s\\n' "$*"; }
''')
        self.assertEqual((r.returncode, r.stdout), (0, "-TERM 321\n"))

    def test_discovery_error_is_not_empty(self):
        r = self.run_body('kiosk_is_active', prelude='chromium_pids() { return 1; }')
        self.assertEqual(r.returncode, 1)

    def test_detached_fixture_does_not_retain_lock(self):
        # Actual nohup and lock FD behavior, but the child is only fixture sleep.
        child = self.work / "fixture-browser"
        child.write_text('#!/bin/bash\necho $$ > fixture-pid\nexec sleep 10\n')
        child.chmod(0o700)
        r = self.run_body('lock_lifecycle; start_kiosk https://example.invalid/', prelude='''
check_local_url() { :; }; check_x11() { export DISPLAY=:0; }
resolve_chromium_launcher() { CHROMIUM="$PWD/fixture-browser"; }
start_unclutter() { :; }; chromium_pids() { :; }
kiosk_pids() { :; }
launch_root() { [[ -e fixture-pid ]] && printf '123 456 1 2\\n'; }
publish_state() { :; }
verify_state() { record_pid=123; record_url=https://example.invalid/; }
''')
        self.assertEqual(r.returncode, 0, r.stderr)
        pid = int((self.work / "fixture-pid").read_text())
        try:
            os.kill(pid, 0)
            lock = self.work / "logs/clock-kiosk.lock"
            probe = subprocess.run(["flock", "-n", str(lock), "true"], capture_output=True)
            self.assertEqual(probe.returncode, 0, probe.stderr)
        finally:
            try:
                os.kill(pid, 15)
            except ProcessLookupError:
                pass

    def test_real_flock_serializes(self):
        # Real Linux lock, only fixture functions inside its critical section.
        program = (FIXTURE_ACCOUNT + self.source + '''
lock_lifecycle
printf 'enter\\n' >> events
sleep 0.2
printf 'exit\\n' >> events
''')
        procs = [subprocess.Popen([BASH], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                 stderr=subprocess.PIPE, text=True, cwd=self.work, env=self.env)
                 for _ in range(2)]
        for p in procs:
            p.stdin.write(program)
            p.stdin.close()
            p.stdin = None
        for p in procs:
            out, err = p.communicate(timeout=5)
            self.assertEqual(p.returncode, 0, (out, err))
        self.assertEqual((self.work / "events").read_text().splitlines(), ["enter", "exit", "enter", "exit"])


if __name__ == "__main__":
    if os.name != "posix" or not shutil.which("flock"):
        raise SystemExit("Run on local Linux with bash/flock; no Pi execution required.")
    if "TMPDIR" not in os.environ or Path(tempfile.gettempdir()).resolve() != Path(os.environ["TMPDIR"]).resolve():
        raise SystemExit("Set TMPDIR to an approved private scratch directory first.")
    unittest.main(verbosity=2)
