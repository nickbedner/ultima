"""Native scheduler test with independent C workers and real linker.

The fixture is not an Ultima compiler. This checks wait-any scheduling,
argument passing, failure cleanup, and output publication separately.
"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

build, fixture = (Path(p).resolve() for p in sys.argv[1:3])
with tempfile.TemporaryDirectory(prefix='ultima scheduler ') as directory:
    work = Path(directory)
    worker = work / 'worker with spaces'
    shutil.copy2(fixture, worker)
    event_log = work / 'events.log'
    env = dict(os.environ, ULTIMA_TEST_EVENT_LOG=str(event_log))
    (work / 'slow.ult').write_text('int slow(void) { return 19; }\n')
    (work / 'fast.ult').write_text('int fast(void) { return 23; }\n')
    (work / 'gate.ult').write_text('int gate(void) { return 0; }\n')
    (work / 'main with spaces.ult').write_text('int slow(void); int fast(void); int main(void) { return slow()+fast()==42 ? 0 : 1; }\n')
    (work / 'bad.ult').write_text('not valid C!\n')

    def run(*args, ok=True):
        p = subprocess.run([str(build), '--compiler', str(worker), *args], cwd=work,
                           env=env, capture_output=True, text=True, timeout=45)
        assert (p.returncode == 0) == ok, (p.returncode, p.stdout, p.stderr)
        return p

    sources = ('slow.ult', 'fast.ult', 'gate.ult', 'main with spaces.ult')
    run('-j', '2', '-o', 'parallel output.exe', *sources)
    log = event_log.read_text().splitlines()
    assert log.index('start gate.ult') < log.index('end slow.ult'), log
    active = peak = 0
    for e in log:
        active += 1 if e.startswith('start ') else -1
        peak = max(peak, active)
        assert 0 <= active <= 2, log
    assert peak == 2 and active == 0
    output = work / 'parallel output.exe'
    assert subprocess.run([str(output)], cwd=work).returncode == 0
    original = output.read_bytes()
    event_log.unlink()
    run('-j', '1', '-o', output.name, 'bad.ult', 'fast.ult', ok=False)
    assert event_log.read_text().splitlines() == ['start bad.ult', 'end bad.ult']
    assert output.read_bytes() == original
    run('-j', '2', '-o', output.name, 'fast.ult', ok=False)  # no entry point
    assert output.read_bytes() == original
    run('-j', '1', '-o', 'slow.ult', 'fast.ult', ok=False)
    assert (work / 'slow.ult').read_text().startswith('int slow')
    run('-j', '0', '-o', output.name, *sources, ok=False)
    run('-j', '65', '-o', output.name, *sources, ok=False)
    # Two drivers in the same directory, different final outputs.
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(lambda n: run('-j', '2', '-o', f'concurrent-{n}.exe', *sources), range(2)))
    for n in range(2):
        assert subprocess.run([str(work / f'concurrent-{n}.exe')], cwd=work).returncode == 0
    assert not list(work.glob('*.ultima-build-*')), list(work.iterdir())
    assert not (work / 'main.obj').exists()
