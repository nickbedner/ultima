"""Dynamic dispatch, bounded reuse, protocol errors and abnormal exits."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
import os
import struct
import subprocess
import sys
import tempfile
import time

build, worker = map(lambda p: str(Path(p).resolve()), sys.argv[1:3])
with tempfile.TemporaryDirectory(prefix='ultima live workers ') as folder:
    work = Path(folder)
    log = work/'events.log'
    env = dict(os.environ, ULTIMA_TEST_EVENT_LOG=str(log))
    sources = ['slow.ult', 'fast.ult', 'gate.ult', 'main.ult', 'extra1.ult', 'extra2.ult']
    for name in ('slow', 'fast', 'gate', 'extra1', 'extra2', 'crash', 'silent'):
        (work/f'{name}.ult').write_text(f'int {name}(void) {{ return 1; }}\n')
    (work/'main.ult').write_text('int slow(void); int fast(void); int main(void) { return slow()+fast()!=2; }\n')

    def run(*args, ok=True):
        p = subprocess.run([build, '--compiler', worker, '--persistent-workers', *args], cwd=work,
                           env=env, capture_output=True, text=True, timeout=30)
        assert (p.returncode == 0) == ok, (p.stdout, p.stderr)
        return p

    # In the old 3-unit preassigned batches, gate was behind slow and could
    # never run until slow completed. A free worker must pick it up instead.
    p = run('-j', '2', '-o', 'app.exe', *sources)
    assert '2 compiler processes for 6 units' in p.stdout, p.stdout
    events = log.read_text().splitlines()
    assert events.index('end fast.ult') < events.index('start gate.ult') < events.index('end slow.ult'), events
    active = peak = 0
    for event in events:
        active += 1 if event.startswith('start ') else -1
        peak = max(peak, active)
        assert 0 <= active <= 2, events
    assert active == 0 and peak == 2
    assert subprocess.run([str(work/'app.exe')], cwd=work).returncode == 0
    original = (work/'app.exe').read_bytes()
    for source in ('crash.ult', 'silent.ult'):
        log.unlink()
        p = run('-j', '1', '-o', 'app.exe', source, 'fast.ult', ok=False)
        assert 'Compilation failed:' in p.stderr and 'UltimaBuild: linking' not in p.stdout
        assert log.read_text().splitlines() == ['start '+source]
        assert (work/'app.exe').read_bytes() == original
        assert not list(work.glob('*.ultima-build-*'))
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(lambda i: run('-j', '2', '-o', f'concurrent-{i}.exe', *sources), range(2)))
    assert not list(work.glob('*.ultima-build-*'))

    def request(seq, source='fast.ult', obj='one.obj'):
        data = b'ULTLIVE1' + struct.pack('<I', seq)
        if seq:
            for value in (source, obj):
                raw = os.fsencode(value)
                data += struct.pack('<I', len(raw)) + raw
        return data

    def send(data):
        (work/'mail.request.tmp').write_bytes(data)
        os.replace(work/'mail.request.tmp', work/'mail.request')

    def await_ack(seq, proc):
        deadline = time.monotonic()+10
        while not (work/'mail.response').exists():
            assert proc.poll() is None and time.monotonic() < deadline
            time.sleep(.005)
        assert (work/'mail.response').read_bytes() == b'ULTDONE1'+struct.pack('<I', seq)
        (work/'mail.response').unlink()

    # Direct protocol tests, including orderly retirement and request bound.
    for invalid in (request(2), request(1)[:-1], request(1)+b'junk', request(1, '-c'), request(1, 'bad\0name')):
        send(invalid)
        p = subprocess.run([worker, '--worker-live', 'mail', str(os.getpid())], cwd=work,
                           capture_output=True, timeout=10)
        assert p.returncode and b'Invalid Ultima live worker request' in p.stderr, p.stderr
        assert not (work/'one.obj').exists()
    proc = subprocess.Popen([worker, '--worker-live', 'mail', str(os.getpid())], cwd=work,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        for seq in range(1,9):
            send(request(seq)); await_ack(seq, proc)
        send(request(9))
        assert proc.wait(timeout=10) != 0
    finally:
        if proc.poll() is None: proc.kill(); proc.wait()
    assert not (work/'mail.response').exists()
    proc = subprocess.Popen([worker, '--worker-live', 'mail', str(os.getpid())], cwd=work,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        send(request(1)); await_ack(1, proc)
        send(request(0)); assert proc.wait(timeout=10) == 0
    finally:
        if proc.poll() is None: proc.kill(); proc.wait()
print('Dynamic persistent worker scheduling passed')
