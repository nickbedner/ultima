"""Idle retirement, session caps, management and native lease recovery."""
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time

TOOLS = Path(__file__).resolve().parents[1] / 'tools'
sys.path.insert(0, str(TOOLS))
from ultima_build import Lock, MAX_SESSIONS, held, reserve_slot

kind, driver, compiler = sys.argv[1:4]
driver, compiler = (str(Path(p).resolve()) for p in (driver, compiler))
assert kind in ('worker', 'ultima')


def until(predicate, timeout=20):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(.05)
    assert predicate(), 'condition did not become true before deadline'


with tempfile.TemporaryDirectory(prefix='ultima lifecycle ') as folder:
    root = Path(folder)
    state = root / 'state'; state.mkdir(mode=0o700)
    work = root / 'work'; work.mkdir()
    log = root / 'events.log'
    env = dict(os.environ, ULTIMA_DAEMON_HOME=str(state), ULTIMA_DAEMON_IDLE_SECONDS='2',
               ULTIMA_TEST_EVENT_LOG=str(log))
    long_env = dict(env, ULTIMA_DAEMON_IDLE_SECONDS='120')
    script = [sys.executable, str(TOOLS / 'ultima_build.py')]
    command = script + [driver]
    args = ['--compiler', compiler, '-j', '1', '-Odev', '-o', 'result.exe', 'main.ult']

    def source(name, value):
        (work / name).write_text(f'int main(void) {{ return {value}; }}\n' if kind == 'worker'
                                 else f'i64 main() {{ return {value}; }}\n')

    def invoke(argv, environment=env, ok=True, management=False):
        result = subprocess.run((script if management else command) + argv, cwd=work,
                                env=environment, capture_output=True, timeout=90)
        text = result.stdout.decode(errors='replace') + result.stderr.decode(errors='replace')
        assert (result.returncode == 0) == ok, text
        return text

    def records():
        return list(state.glob('*.json'))

    def record():
        [path] = records()
        return path, json.loads(path.read_text())

    def run_async(argv, environment=env):
        return subprocess.Popen(command + argv, cwd=work, env=environment,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)

    def output(proc, ok):
        out, err = proc.communicate(timeout=90)
        text = out.decode(errors='replace') + err.decode(errors='replace')
        assert (proc.returncode == 0) == ok, text
        return text

    slots = []
    active = None
    try:
        source('main.ult', 0)
        assert '0 warm workers, 1 new processes' in invoke(args)
        path, first = record()
        assert held(state / (path.stem + '.native'))
        listing = invoke(['--list-daemons'], management=True)
        assert path.stem in listing and 'running' in listing and first['key'] not in listing
        # A client in discovery owns the request lock even before sending the
        # frame. Retirement must not race that connection.
        request_lock = Lock(state / (path.stem + '.request'))
        try:
            assert request_lock.acquire(False)
            time.sleep(2.2)
            assert path.exists() and held(state / (path.stem + '.native'))
        finally:
            request_lock.close()
        # Idle expiration removes discovery and gracefully drains the pool.
        until(lambda: not records())
        until(lambda: not held(state / (path.stem + '.owner')))
        assert not held(state / (path.stem + '.native'))
        assert not list(work.glob('.ultima-daemon.ultima-build-*'))
        source('main.ult', 1)
        assert '0 warm workers, 1 new processes' in invoke(args)
        path, second = record()
        assert first['key'] != second['key']
        # Management by ID works across environments (no current driver required).
        assert 'stopped' in invoke(['--stop-session', path.stem], long_env, management=True)
        assert not records()
        assert 'not running' in invoke(['--stop-session', path.stem], management=True)
        assert 'invalid daemon session identifier' in invoke(['--stop-session', '../oops'], ok=False, management=True)
        assert 'must be between' in invoke(args, dict(env, ULTIMA_DAEMON_IDLE_SECONDS='0'), ok=False)

        # Reserve the same kernel slots brokers use. A real startup must fail
        # without creating a native daemon when all slots are occupied.
        for _ in range(MAX_SESSIONS):
            slot = reserve_slot(state)
            assert slot is not None
            slots.append(slot)
        assert reserve_slot(state) is None
        assert 'session limit' in invoke(args, long_env, ok=False)
        assert not records()
        slots.pop().close()
        assert '0 warm workers, 1 new processes' in invoke(args, long_env)
        path, info = record()
        assert 'stopped' in invoke(['--stop-session', path.stem], management=True)
        assert not records()
        for slot in slots:
            slot.close()
        slots.clear()

        # An independent native session cannot acquire an already-held lease.
        lease = state / 'probe.native'
        lock = Lock(lease)
        try:
            assert lock.acquire(False)
            result = subprocess.run([driver, '--daemon-session', 'a' * 64, str(lease)],
                                    cwd=work, input=b'', capture_output=True, timeout=10)
            assert result.returncode == 3, result
        finally:
            lock.close()

        if kind == 'worker' and os.name != 'nt':
            # The native fixture waits on gate.ready for slow.ult. Idle time is
            # measured after completion, never during an active build.
            source('slow.ult', 4)
            slow_args = args[:-1] + ['slow.ult']
            active = run_async(slow_args)
            until(lambda: log.exists() and 'start slow.ult' in log.read_text())
            time.sleep(2.2)
            path, info = record()
            assert held(state / (path.stem + '.native')) and active.poll() is None
            (work / 'gate.ready').touch()
            output(active, True); active = None
            until(lambda: not records())
            until(lambda: not held(state / (path.stem + '.owner')))
            assert not list(work.glob('.ultima-daemon.ultima-build-*'))
            (work / 'gate.ready').unlink()
            log.unlink()

            # Kill only the broker during compilation. Its owner and slot locks
            # disappear, but the driver's independent lease must still block a
            # replacement until publication and worker cleanup have finished.
            active = run_async(slow_args, long_env)
            until(lambda: log.exists() and 'start slow.ult' in log.read_text())
            path, info = record()
            os.kill(info['pid'], signal.SIGKILL)
            output(active, False); active = None
            until(lambda: not held(state / (path.stem + '.owner')))
            assert held(state / (path.stem + '.native'))
            assert 'draining' in invoke(['--list-daemons'], management=True)
            assert 'still draining' in invoke(args, long_env, ok=False)
            assert json.loads(path.read_text()) == info
            (work / 'gate.ready').touch()
            until(lambda: not held(state / (path.stem + '.native')))
            assert not list(work.glob('.ultima-daemon.ultima-build-*'))
            assert 'stale' in invoke(['--list-daemons'], management=True)
            assert '0 warm workers, 1 new processes' in invoke(args, long_env)
            path, restarted = record()
            assert restarted['key'] != info['key']
            assert 'stopped' in invoke(['--stop-session', path.stem], management=True)
            assert not records()
    finally:
        (work / 'gate.ready').touch()
        if active is not None and active.poll() is None:
            active.kill(); active.wait()
        for slot in slots:
            slot.close()
        for path in records():
            until(lambda: held(state / (path.stem + '.owner')) or not held(state / (path.stem + '.native')))
            invoke(['--stop-session', path.stem], management=True)
print('Daemon lifecycle', kind, 'passed')
