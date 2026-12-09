"""Replay proc bytes through the real controller. No actual Chromium or Pi access."""
import fcntl
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
URL = 'https://example.invalid/clock?q=a b'
DENY_SESSION_EXE = r'''
readlink() {
    case "${!#}" in
        "$PROC_FIXTURE/201/exe"|"$PROC_FIXTURE/202/exe") return 1 ;;
    esac
    command readlink "$@"
}
'''


class KioskIdentityTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='clock-identity-')
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)
        self.proc = self.work / 'proc'
        self.proc.mkdir()
        self.exe = self.work/'chromium'/'chromium'
        self.exe.parent.mkdir()
        self.exe.write_bytes(b'fixture executable identity')
        st = self.exe.stat()
        self.dev, self.ino = st.st_dev, st.st_ino
        (self.proc / 'self').mkdir()
        (self.proc / 'self/status').touch()
        self.logs = self.work / 'logs'
        self.profile = str(self.work / 'profile')
        self.state = self.logs / 'clock-kiosk.state'
        self.env = dict(os.environ, PROC_FIXTURE=str(self.proc), WORK=str(self.work),
                        CLOCK_LOG_DIR=str(self.logs), CLOCK_PROFILE=self.profile)
        # No injectable proc root in production. Bind only literal OS fixture paths.
        self.source = (ROOT / 'clock-kiosk.sh').read_text().rsplit('main "$@"', 1)[0]
        self.source = self.source.replace('/run/user/', '${WORK}/runtime/')

    def process(self, pid=101, ppid=1, ticks=456, exe=None, args=None,
                comm='odd ) name\nmore)'):
        proc = self.proc / str(pid)
        proc.mkdir(exist_ok=True)
        (proc / 'exe').symlink_to(self.exe if exe is None else exe)
        # Stat field 22 is suffix index 19. Include misleading ')' and newline in comm.
        fields = ['S', str(ppid)] + ['0'] * 17 + [str(ticks), '0']
        (proc / 'stat').write_text(f'{pid} ({comm}) ' + ' '.join(fields) + '\n')
        (proc / 'environ').write_bytes(b'')
        legacy = ['/usr/lib/chromium/chromium', '--kiosk', '--user-data-dir='+self.profile, URL]
        (proc / 'cmdline').write_bytes(' '.join(legacy).encode() if args is None else b'\0'.join(x.encode() for x in args)+b'\0')
        return proc

    def record(self, pid=101, ticks=456, dev=None, ino=None, profile=None, url=URL):
        self.logs.mkdir(exist_ok=True)
        fields = (pid, ticks, self.dev if dev is None else dev, self.ino if ino is None else ino,
                  profile or self.profile, url)
        self.state.write_bytes(b'\0'.join(str(x).encode() for x in fields)+b'\0')

    def run_body(self, body, extra='', *args, real_proc=False, fixture_stat_wait=False):
        # DrvFS scratch reports 0777 even after chmod; model only POSIX metadata
        # for the known fixture state directory and file, not any process predicate.
        setup = r'''
require_pi() { :; }
check_local_url() { :; }
check_x11() { printf 'UNEXPECTED_X11\n' >&2; return 1; }
resolve_chromium_launcher() { printf 'UNEXPECTED_LAUNCH\n' >&2; return 1; }
fixture_stat() {
    local path="${!#}"
    if [[ "$*" == *'%a'* && ( "$path" == "$CLOCK_LOG_DIR" || "$path" == "$WORK"/runtime/* ) && -d "$path" ]]; then
        printf '700\n'
    elif [[ "$*" == *'%u:%a:%h'* && ( "$path" == "$CLOCK_LOG_DIR"/clock-kiosk.state* || "$path" == "$WORK"/runtime/*/clock-kiosk.state* ) && -f "$path" ]]; then
        printf '%s:600:1\n' "${FIXTURE_STATE_UID:-$(id -u)}"
    else
        command stat "$@"
    fi
}
stat() { fixture_stat "$@"; }
'''
        # Account under test is the local WSL UID; only require_pi is bypassed.
        source = self.source.replace('$(id -u "$TARGET_USER" 2>/dev/null || true)', '$(id -u)')
        if not real_proc:
            source = source.replace('/proc/', '${PROC_FIXTURE}/')
        if fixture_stat_wait:
            source = source.replace('proc_identity() {', 'fixture_proc_identity() {', 1)
        return subprocess.run([shutil.which('bash'), '-s', '--', *args],
                              input=source+'\n'+setup+'\n'+extra+'\n'+body,
                              text=True, capture_output=True, cwd=self.work, env=self.env, timeout=25)

    def quiet(self, expected):
        r = self.run_body('main status --is-active')
        self.assertEqual((r.returncode, r.stdout, r.stderr), (expected, '', ''))

    def test_collapsed_argv_uses_verified_record_read_only(self):
        self.process()
        self.record()
        before = self.state.stat()
        self.quiet(0)
        r = self.run_body('main status', 'unclutter_pids() { :; }; openbox_pid() { return 1; }')
        self.assertIn('matching Chromium browser process(es) 101', r.stdout)
        after = self.state.stat()
        self.assertEqual((before.st_ino, before.st_mtime_ns), (after.st_ino, after.st_mtime_ns))
        self.assertEqual(list(self.logs.iterdir()), [self.state])

    def test_collapsed_argv_existing_start_uses_recorded_url(self):
        self.process()
        self.record()
        same = self.run_body('main start "$1"', '', URL)
        self.assertEqual(same.returncode, 0, same.stderr)
        self.assertIn('no new launch', same.stdout)
        other = self.run_body('main start "$1"', '', URL+'-other')
        self.assertEqual(other.returncode, 1)
        self.assertIn('Requested URL was NOT applied', other.stderr)
        self.assertNotIn('UNEXPECTED', same.stderr+other.stderr)

    def test_fresh_start_publishes_identity_for_independent_status(self):
        # Real nohup PID; model Chromium's rewritten argv and empty environ.
        runtime = self.work/'runtime'/str(os.getuid())
        runtime.mkdir(parents=True)
        self.add_ssh_processes()
        launcher = self.work/'launcher'
        launcher.write_text(r'''#!/bin/bash
set -eu
[[ ! -L /proc/$$/fd/9 ]]
[[ ! -L /proc/$$/fd/8 ]]

d="$PROC_FIXTURE/$$"
mkdir "$d"
ln -s "$WORK/chromium/chromium" "$d/exe"
{ printf '%s (chromium) S 1' "$$"; printf ' 0%.0s' {1..17}; printf ' 456 0\n'; } > "$d/stat"
printf '%s' "$*" > "$d/cmdline"
: > "$d/environ"
''')
        launcher.chmod(0o700)
        r = self.run_body('main start "$1"', DENY_SESSION_EXE+r'''
check_x11() { export DISPLAY=:0; }
resolve_chromium_launcher() { [[ -L /proc/$$/fd/8 && -L /proc/$$/fd/9 ]] || exit 1; CHROMIUM="$WORK/launcher"; }
start_unclutter() { :; }
# The real kernel exposes stat immediately after fork. Wait only for the
# synthetic file producer in this replay, then use the production parser.
fixture_wait_for_stat() {
    local pid="$1" attempt
    for ((attempt=0; attempt<100; attempt++)); do
        [[ -s "$PROC_FIXTURE/$pid/stat" ]] && return 0
        sleep 0.01
    done
    return 1
}
proc_identity() { fixture_wait_for_stat "$1" && fixture_proc_identity "$1"; }
''', URL, fixture_stat_wait=True)
        self.assertEqual(r.returncode, 0, r.stdout+r.stderr)
        pid, ticks, dev, ino, profile, url, end = (runtime/self.state.name).read_bytes().split(b'\0')
        self.assertRegex(pid, rb'^[1-9][0-9]*$')
        self.assertEqual((ticks,profile,url,end),(b'456',self.profile.encode(),URL.encode(),b''))
        self.assertEqual((int(dev),int(ino)),(self.dev,self.ino))
        self.assertEqual((self.proc/pid.decode()/'environ').read_bytes(),b'')
        self.assertNotIn(b'\0',(self.proc/pid.decode()/'cmdline').read_bytes())
        self.assertFalse(self.state.exists())
        self.assertFalse(list(runtime.glob('clock-kiosk.state.tmp.*')))
        self.quiet(0)

    def add_ssh_processes(self):
        self.process(201, exe='/usr/sbin/sshd', comm='sshd', args=['sshd: pi@notty'])
        self.process(202, exe='/usr/bin/ssh-agent', comm='ssh-agent', args=['/usr/bin/ssh-agent', '-s'])

    def test_native_nondumpable_fixture_exe_is_denied_but_excluded(self):
        # Actual Linux EACCES from a harmless child that changes only its own
        # dumpability/comm. The classifier is run on that PID alone; no signals.
        code = ('import ctypes,sys; libc=ctypes.CDLL(None); '
                'assert libc.prctl(15,sys.argv[1].encode(),0,0,0)==0; '
                'assert libc.prctl(4,0,0,0,0)==0; '
                'print("ready",flush=True); sys.stdin.readline()')
        for comm in ('sshd','ssh-agent'):
            with self.subTest(comm=comm):
                with subprocess.Popen([sys.executable,'-B','-c',code,comm],stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE,text=True) as child:
                    try:
                        self.assertEqual(child.stdout.readline().strip(),'ready')
                        proc = Path('/proc')/str(child.pid)
                        self.assertEqual(proc.stat().st_uid,os.geteuid())
                        self.assertEqual((proc/'comm').read_text().strip(),comm)
                        with self.assertRaises(PermissionError):
                            os.readlink(proc/'exe')
                        self.assertTrue((proc/'cmdline').read_bytes())
                        r = self.run_body(f'is_chromium_pid {child.pid}',real_proc=True)
                        self.assertEqual((r.returncode,r.stdout,r.stderr),(1,'',''))
                    finally:
                        child.stdin.close()

    def test_identity_change_during_exclusion_is_unresolved(self):
        self.add_ssh_processes()
        seam = DENY_SESSION_EXE+r'''
state_allows_excluding_pid() {
    local row
    row="$(< "$PROC_FIXTURE/201/stat")"
    printf '%s457 0\n' "${row%456 0}" > "$PROC_FIXTURE/201/stat"
}
'''
        r = self.run_body('is_chromium_pid 201',seam)
        self.assertEqual(r.returncode,2,r.stderr)
        self.assertTrue((self.proc/'201/stat').read_bytes().endswith(b'457 0\n'))

    def test_unreadable_ssh_exes_do_not_block_status_or_stop(self):
        self.add_ssh_processes()
        for pid in (201, 202):
            probe = self.run_body(f'is_chromium_pid {pid}', DENY_SESSION_EXE)
            self.assertEqual(probe.returncode, 1, probe.stderr)
        quiet = self.run_body('main status --is-active', DENY_SESSION_EXE)
        self.assertEqual((quiet.returncode,quiet.stdout,quiet.stderr),(3,'',''))
        self.record(pid=999)
        stopped = self.run_body('main stop', DENY_SESSION_EXE+'\nstop_unclutter() { :; }; kill() { printf UNEXPECTED_SIGNAL; }')
        self.assertEqual(stopped.returncode, 0, stopped.stderr)
        self.assertNotIn('UNEXPECTED_SIGNAL', stopped.stdout)
        self.assertFalse(self.state.exists())

    def test_unreadable_potential_chromium_exe_never_means_absent(self):
        cases = (
            ('truncated browser comm', 'chromium-browse', ['boring'], None),
            ('truncated crashpad comm', 'chrome_crashpad', ['boring'], None),
            ('prefix comm', 'chrom-renamed', ['boring'], None),
            ('argv zero', 'sshd', ['/usr/bin/chromium'], None),
            ('argv one', 'sh', ['/bin/sh', '/opt/chrome_crashpad_handler'], None),
            ('collapsed argv', 'worker', ['launcher /opt/chrome --kiosk'], None),
            ('standalone crashpad argv zero', 'worker', ['/opt/crashpad_handler'], None),
            ('standalone crashpad argv one', 'worker', ['/bin/sh','/opt/crashpad_handler'], None),
            ('standalone crashpad collapsed argv', 'worker', ['launcher /opt/crashpad_handler --flag'], None),
            ('empty comm', '', ['seemingly-unrelated'], None),
            ('empty cmdline', 'sshd', [], b''),
            ('unreadable cmdline', 'ssh-agent', [], 'missing'),
            ('recorded pid', 'sshd', ['sshd: pi@notty'], None),
        )
        for label, comm, args, cmdline in cases:
            with self.subTest(label=label):
                old_proc = self.proc/'201'
                if old_proc.exists():
                    shutil.rmtree(old_proc)
                proc = self.process(201, exe='/usr/sbin/sshd', comm=comm, args=args)
                if cmdline == 'missing':
                    (proc/'cmdline').unlink()
                elif cmdline is not None:
                    (proc/'cmdline').write_bytes(cmdline)
                self.record(pid=201 if label == 'recorded pid' else 999, ticks=999)
                before = self.state.read_bytes()
                seams = DENY_SESSION_EXE+"\nstop_unclutter() { printf UNEXPECTED_UNCLUTTER; }; kill() { printf UNEXPECTED_SIGNAL; }\n"
                probe = self.run_body('is_chromium_pid 201', seams)
                self.assertEqual(probe.returncode, 2, probe.stderr)
                quiet = self.run_body('main status --is-active', seams)
                self.assertEqual((quiet.returncode,quiet.stdout,quiet.stderr),(1,'',''))
                verbose = self.run_body('main status', seams)
                self.assertEqual(verbose.returncode, 1)
                self.assertIn('Cannot inspect Chromium processes', verbose.stderr)
                self.assertNotIn('All Chromium process count (pi): 0', verbose.stdout)
                stopped = self.run_body('main stop', seams)
                self.assertEqual(stopped.returncode, 1)
                self.assertNotIn('UNEXPECTED', stopped.stdout)
                self.assertEqual(self.state.read_bytes(), before)
                shutil.rmtree(proc)

    def test_verified_kiosk_does_not_hide_an_incomplete_scan(self):
        self.process()
        self.record()
        self.quiet(0)
        self.process(201, comm='chrome_crashpad', args=['unresolved'])
        quiet = self.run_body('main status --is-active', DENY_SESSION_EXE)
        self.assertEqual((quiet.returncode,quiet.stdout,quiet.stderr),(1,'',''))

    def test_live_record_executable_stat_error_is_not_inactivity(self):
        self.process()
        self.record()
        self.quiet(0)
        before = self.state.read_bytes()
        for fail_at in ('1', '2'):
            with self.subTest(fail_at=fail_at):
                self.env['FAIL_EXE_STAT_AT'] = fail_at
                seam = r'''
stat() {
    local n=0
    if [[ "${!#}" == "$PROC_FIXTURE/101/exe" ]]; then
        [[ ! -e "$WORK/stat-count" ]] || read -r n < "$WORK/stat-count"
        printf '%s\n' "$((++n))" > "$WORK/stat-count"
        [[ "$n" != "$FAIL_EXE_STAT_AT" ]] || return 1
    fi
    fixture_stat "$@"
}
'''
                for command in ('status --is-active','status','start "$1"'):
                    (self.work/'stat-count').unlink(missing_ok=True)
                    r = self.run_body('main '+command,seam,URL)
                    self.assertEqual(r.returncode,1,r.stdout+r.stderr)
                    self.assertEqual(r.stdout,'')
                    if command == 'status --is-active':
                        self.assertEqual(r.stderr,'')
                    else:
                        self.assertIn('Cannot inspect kiosk processes',r.stderr)
                    self.assertEqual(self.state.read_bytes(),before)

    def test_malformed_record_is_not_evidence(self):
        self.process()
        self.record()
        before = self.state.read_bytes()
        for suffix in (b'extra', b'\0'):
            with self.subTest(suffix=suffix):
                self.state.write_bytes(before+suffix)
                self.quiet(3)

    def test_child_and_crashpad_are_not_root_browser(self):
        self.process()
        self.process(102, ppid=101)
        crashpad = self.exe.with_name('chrome_crashpad_handler')
        crashpad.write_bytes(b'crashpad fixture executable')
        self.process(103, exe=crashpad,
                     args=['chrome_crashpad_handler', '--kiosk', '--user-data-dir='+self.profile, URL])
        self.record(pid=102)
        self.quiet(3)
        crashpad_stat = crashpad.stat()
        self.record(pid=103, dev=crashpad_stat.st_dev, ino=crashpad_stat.st_ino)
        self.quiet(3)
        r = self.run_body('launch_root 101 456')
        self.assertEqual((r.returncode, r.stdout), (0, f'101 456 {self.dev} {self.ino}\n'), r.stderr)
        r = self.run_body('chromium_pids')
        self.assertIn('103', r.stdout.splitlines())

    def test_invalid_profile_start_ticks_and_executable_pin(self):
        proc = self.process()
        for kwargs in ({'ticks':457}, {'dev':self.dev+1}, {'ino':self.ino+1},
                       {'profile':self.profile+'-other'}):
            with self.subTest(kwargs=kwargs):
                self.record(**kwargs)
                self.quiet(3)
        self.record()
        self.quiet(0)
        other = self.work/'other'/'chromium'
        other.parent.mkdir()
        other.write_bytes(b'replacement executable')
        (proc/'exe').unlink()
        (proc/'exe').symlink_to(other)
        self.quiet(3)

    def test_launcher_exec_preserves_kernel_anchor(self):
        native = self.work/'native'/'chromium'
        native.parent.mkdir()
        shutil.copy2(shutil.which('sleep'),native)
        st = native.stat()
        # Only enumerate our harmless child; inspect actual kernel proc stat,
        # exe symlink, image inode and argv without a textual snapshot seam.
        r = self.run_body(r'''
( sleep 0.2; exec "$WORK/native/chromium" 2 ) &
launcher=$!
identity="$(proc_identity "$launcher")"
ticks="${identity#* }"
chromium_pids() { printf '%s\n' "$launcher"; }
for ((i=0; i<40; i++)); do
    if root="$(launch_root "$launcher" "$ticks")"; then break; fi
    sleep 0.025
done
wait "$launcher"
[[ -n "$root" ]]
printf '%s\n' "$root"
''', real_proc=True)
        self.assertEqual(r.returncode,0,r.stderr)
        pid,ticks,dev,ino = map(int,r.stdout.split())
        self.assertGreater(pid,0)
        self.assertGreater(ticks,0)
        self.assertEqual((dev,ino),(st.st_dev,st.st_ino))

    def test_live_launcher_ancestry_and_ticks(self):
        self.process(100, ticks=111, exe='/usr/bin/bash', args=['bash'])
        self.process(101, ppid=100)
        for launcher, ticks, code in ((100,111,0),(100,112,1),(101,456,0),(101,457,1)):
            with self.subTest(launcher=launcher,ticks=ticks):
                r = self.run_body(f'launch_root {launcher} {ticks}')
                self.assertEqual(r.returncode,code,r.stderr)
        shutil.rmtree(self.proc/'100')
        self.assertEqual(self.run_body('launch_root 100 111').returncode,1)

    def test_symlink_and_unowned_record_not_trusted_or_removed(self):
        self.process()
        self.record()
        real = self.work / 'real-record'
        self.state.rename(real)
        self.state.symlink_to(real)
        self.quiet(3)
        r = self.run_body('main stop', 'stop_chromium() { :; }; stop_unclutter() { :; }')
        self.assertEqual(r.returncode, 1)
        self.assertTrue(self.state.is_symlink())
        self.assertTrue(real.is_file())
        self.state.unlink()
        real.rename(self.state)
        self.env['FIXTURE_STATE_UID'] = str(os.getuid()+1)
        self.quiet(3)
        r = self.run_body('main stop', 'stop_chromium() { :; }; stop_unclutter() { :; }')
        self.assertEqual(r.returncode, 1)
        self.assertTrue(self.state.is_file())

    def test_unrelated_collapsed_argv_without_record_is_not_kiosk(self):
        self.process()
        self.quiet(3)
        self.assertFalse(self.logs.exists())
        r = self.run_body('main start "$1"', '', URL)
        self.assertEqual(r.returncode, 1)
        self.assertIn('No second browser launched', r.stderr)

    def test_strict_legacy_fallback_and_type_exclusion(self):
        args = ['chromium', '--kiosk', '--user-data-dir='+self.profile, URL]
        self.process(args=args)
        self.record(ticks=999)
        self.quiet(0)
        (self.proc/'101/cmdline').write_bytes(b'\0'.join(x.encode() for x in args+['--type=renderer'])+b'\0')
        self.quiet(3)

    def test_stop_only_removes_record_after_confirmed_teardown(self):
        self.process()
        self.record()
        r = self.run_body('main stop', 'stop_chromium() { return 1; }; stop_unclutter() { :; }')
        self.assertEqual(r.returncode, 1)
        self.assertTrue(self.state.is_file())
        r = self.run_body('main stop', 'stop_chromium() { :; }; stop_unclutter() { :; }')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(self.state.exists())

    def test_symlink_directory_alias_spellings_refused(self):
        self.logs.mkdir()
        alias = self.work/'alias'
        alias.symlink_to(self.logs, target_is_directory=True)
        for suffix in ('', '/', '/.'):
            with self.subTest(suffix=suffix):
                self.env['CLOCK_LOG_DIR'] = str(alias)+suffix
                r = self.run_body('lock_lifecycle')
                self.assertEqual(r.returncode, 1, r.stderr)
                self.assertFalse(list(self.logs.iterdir()))

    def test_fallback_record_survives_runtime_directory_appearing(self):
        self.process()
        self.record()
        self.quiet(0)
        (self.work/'runtime'/str(os.getuid())).mkdir(parents=True)
        self.quiet(0)
        r = self.run_body('main start "$1"', '', URL)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('no new launch', r.stdout)
        r = self.run_body('main stop', 'stop_chromium() { :; }; stop_unclutter() { :; }')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(self.state.exists())

    def test_runtime_appearance_cannot_bypass_held_fallback_lock(self):
        self.process()
        self.record()
        lock = self.logs/'clock-kiosk.lock'
        with lock.open('w') as fd:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            (self.work/'runtime'/str(os.getuid())).mkdir(parents=True)
            # Real contention, fail immediately instead of spending 15 seconds.
            r = self.run_body('main stop', r'''
flock() { command flock -xn "${!#}"; }
stop_chromium() { printf 'UNEXPECTED_STOP'; }; stop_unclutter() { :; }
''')
            self.assertEqual(r.returncode, 1, r.stderr)
            self.assertIn('Cannot acquire controller lock', r.stderr)
            self.assertNotIn('UNEXPECTED_STOP', r.stdout)
            self.assertTrue(self.state.is_file())
        r = self.run_body('main stop', 'stop_chromium() { :; }; stop_unclutter() { :; }')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertFalse(self.state.exists())

    def test_executable_acquisition_failure_preserves_record(self):
        self.process()
        self.record()
        before = self.state.read_bytes()
        r = self.run_body('main stop', 'readlink() { return 1; }; kill() { printf "UNEXPECTED_SIGNAL"; }')
        self.assertEqual(r.returncode, 1)
        self.assertIn('Cannot inspect Chromium processes', r.stderr)
        self.assertNotIn('UNEXPECTED_SIGNAL', r.stdout)
        self.assertEqual(self.state.read_bytes(), before)

    def test_reparented_child_cannot_be_selected_or_reported_active(self):
        self.process(102, ppid=1)
        r = self.run_body('launch_root 101 456')
        self.assertEqual((r.returncode,r.stdout),(1,''),r.stderr)
        # Even an otherwise matching saved record is rejected when explicit
        # child-role tokens are still present on an orphaned renderer.
        self.record(pid=102)
        (self.proc/'102/cmdline').write_bytes(b'chromium\0--type=renderer\0')
        self.quiet(3)
