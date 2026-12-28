"""Publication before/after arming, blocking waits, fallback and owner death."""
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time

kind, driver, compiler = sys.argv[1:4]
driver, compiler = map(lambda p: str(Path(p).resolve()), (driver, compiler))
assert kind in ('worker', 'ultima')


def until(predicate, timeout=15):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if predicate():
            return
        time.sleep(.01)
    assert predicate(), 'condition timed out'


def blocked(proc):
    # Linux exposes the actual kernel wait site on hosts allowing proc access.
    # This distinguishes an event wait from the previous nanosleep loop.
    if not sys.platform.startswith('linux'):
        return
    path = Path(f'/proc/{proc.pid}/wchan')
    try:
        value = path.read_text().strip()
    except OSError:
        return
    if not value or value == '0':
        return  # kernel/container hides wait sites
    until(lambda: proc.poll() is None and 'poll' in path.read_text(), timeout=5)
    print('Observed native blocking wait:', path.read_text().strip())


with tempfile.TemporaryDirectory(prefix='ultima notification ') as folder:
    work = Path(folder)
    source = work / 'main.ult'
    source.write_text('int main(void) { return 0; }\n' if kind == 'worker'
                      else 'i64 main() { return 0; }\n')

    def send(prefix, seq):
        data = b'ULTLIVE1' + struct.pack('<I', seq)
        if seq:
            for name in ('main.ult', f'output-{seq}.obj'):
                raw = os.fsencode(name)
                data += struct.pack('<I', len(raw)) + raw
        temp, final = Path(str(prefix)+'.request.tmp'), Path(str(prefix)+'.request')
        temp.write_bytes(data)
        os.replace(temp, final)

    def ack(prefix, proc, seq):
        path = Path(str(prefix)+'.response')
        until(lambda: path.exists() or proc.poll() is not None)
        assert path.exists(), (proc.poll(), (work/'worker.stderr').read_text(errors='replace'))
        assert path.read_bytes() == b'ULTDONE1' + struct.pack('<I', seq)
        path.unlink()
        assert (work/f'output-{seq}.obj').stat().st_size

    def launch(prefix):
        with (work/'worker.stderr').open('wb') as stderr:
            return subprocess.Popen([compiler, '--worker-live', str(prefix), str(os.getpid())],
                                    cwd=work, stdout=subprocess.DEVNULL, stderr=stderr)

    prefix = work / 'mail box'
    send(prefix, 1)  # no notification is available for a pre-existing request
    proc = launch(prefix)
    try:
        ack(prefix, proc, 1)
        # Give the worker time to consume unrelated directory notifications.
        time.sleep(.15)
        blocked(proc)
        for seq in range(2, 9):
            send(prefix, seq)
            ack(prefix, proc, seq)
        send(prefix, 0)
        assert proc.wait(timeout=10) == 0
    finally:
        if proc.poll() is None:
            proc.kill(); proc.wait()

    # A missing directory at startup forces the old fallback. It must still
    # see requests once the directory becomes available.
    prefix = work / 'late directory' / 'mail'
    proc = launch(prefix)
    try:
        time.sleep(.2)
        assert proc.poll() is None
        prefix.parent.mkdir()
        send(prefix, 1); ack(prefix, proc, 1)
        send(prefix, 0); assert proc.wait(timeout=10) == 0
    finally:
        if proc.poll() is None:
            proc.kill(); proc.wait()

    # The native worker inherits the supervisor's stdout pipe. EOF after the
    # supervisor exits proves the idle worker also closed its inherited pipe.
    supervisor = '''import os, subprocess, sys
p = subprocess.Popen([sys.argv[1], '--worker-live', sys.argv[2], str(os.getpid())])
print(p.pid, flush=True)
sys.stdin.buffer.read()
'''
    parent = subprocess.Popen([sys.executable, '-c', supervisor, compiler, str(work/'orphan')],
                              cwd=work, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE)
    child = None
    try:
        child = int(parent.stdout.readline())
        time.sleep(.2)
        out, err = parent.communicate(input=b'', timeout=10)
        assert parent.returncode == 0 and not out, (out, err)
    except BaseException:
        if child:
            try: os.kill(child, signal.SIGTERM)
            except OSError: pass
        if parent.poll() is None: parent.kill()
        parent.communicate(timeout=10)
        raise

    if kind == 'worker':
        # Hold a compiler request open so the scheduler must wait for an event.
        (work/'slow.ult').write_text('int slow(void) { return 0; }\n')
        log = work/'events.log'
        env = dict(os.environ, ULTIMA_TEST_EVENT_LOG=str(log))
        proc = subprocess.Popen([driver, '--compiler', compiler, '--persistent-workers',
                                 '-j', '1', '-o', 'program.exe', 'slow.ult', 'main.ult'],
                                cwd=work, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            until(lambda: log.exists() and 'start slow.ult' in log.read_text())
            time.sleep(.15)
            blocked(proc)
            (work/'gate.ready').touch()
            out, err = proc.communicate(timeout=20)
            assert proc.returncode == 0, (out, err)
            assert b'1 compiler processes for 2 units' in out, out
            assert subprocess.run([str(work/'program.exe')], cwd=work, timeout=10).returncode == 0
        finally:
            (work/'gate.ready').touch()
            if proc.poll() is None:
                proc.kill(); proc.communicate(timeout=10)

print('Worker notification tests passed')
