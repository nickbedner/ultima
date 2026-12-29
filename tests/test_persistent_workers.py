"""Bounded dynamic compiler workers, failure isolation and cache state."""
from pathlib import Path
import json
import os
import re
import time
import struct
import subprocess
import sys
import tempfile

kind, driver, compiler = sys.argv[1:4]
driver, compiler = map(lambda p: str(Path(p).resolve()), (driver, compiler))
assert kind in ('worker', 'ultima', 'profile')


def manifest(units):
    data = b'ULTWORK1' + struct.pack('<I', len(units))
    for unit in units:
        for path in unit:
            raw = os.fsencode(path)
            data += struct.pack('<I', len(raw)) + raw
    return data


with tempfile.TemporaryDirectory(prefix='ultima persistent ') as directory:
    work = Path(directory)

    def run(args, ok=True):
        p = subprocess.run(list(map(str, args)), cwd=work, capture_output=True,
                           text=True, timeout=120)
        assert (p.returncode == 0) == ok, (args, p.returncode, p.stdout, p.stderr)
        return p

    if kind == 'profile':
        sources = ['heavy unit.ult', 'light unit.ult', 'third unit.ult', 'fourth unit.ult']
        # Distinct units share symbol names but differ in content and size.
        for index, source in enumerate(sources):
            aliases = ''.join(f'alias u32 WorkerAlias{i};\n' for i in range(1024)) if index == 0 else ''
            (work/source).write_text(aliases + f'u32 answer() {{ return {42 + index}; }}\n')
        requests = [0, 1, 0, 2, 1, 3, 2, 3]
        with (work/'worker.stdout').open('wb') as stdout, (work/'worker.stderr').open('wb') as stderr:
            proc = subprocess.Popen([compiler, '--worker-live', 'profile-mail', str(os.getpid()),
                                     '-Odev', '--object-cache', 'objects', '--object-cache-stats',
                                     '--profile-compile=json'], cwd=work, stdout=stdout, stderr=stderr)
            try:
                def send(seq, source=None, output=None):
                    data = b'ULTLIVE1' + struct.pack('<I', seq)
                    if seq:
                        for value in (source, output):
                            raw = os.fsencode(value)
                            data += struct.pack('<I', len(raw)) + raw
                    (work/'profile-mail.request.tmp').write_bytes(data)
                    os.replace(work/'profile-mail.request.tmp', work/'profile-mail.request')
                for seq, source_index in enumerate(requests, 1):
                    send(seq, sources[source_index], f'{seq}.obj')
                    deadline = time.monotonic()+60
                    while not (work/'profile-mail.response').exists():
                        assert proc.poll() is None and time.monotonic() < deadline, (seq, proc.poll(), (work/'worker.stderr').read_text(errors='replace'))
                        time.sleep(.005)
                    assert (work/'profile-mail.response').read_bytes() == b'ULTDONE1'+struct.pack('<I', seq)
                    (work/'profile-mail.response').unlink()
                send(0)
                assert proc.wait(timeout=30) == 0
            finally:
                if proc.poll() is None: proc.kill(); proc.wait()
        diagnostics = (work/'worker.stderr').read_text()
        profiles = [json.loads(line) for line in diagnostics.splitlines() if line.startswith('{')]
        assert len(profiles) == len(requests), diagnostics
        seen = {}
        for seq, (source_index, q) in enumerate(zip(requests, profiles), 1):
            hit = source_index in seen
            assert q['object_cache']['status'] == ('hit' if hit else 'miss'), q
            assert q['object_cache']['stored'] == (not hit), q
            assert q['stages']['parse']['calls'] == (0 if hit else 1), q
            assert q['stages']['object_generation']['calls'] == (0 if hit else 1), q
            assert q['arenas']['object_cache_temporary']['allocations'] > 0, q
            for name, a in q['arenas'].items():
                assert a['live_bytes'] == 0, (seq, name, a)
                assert 0 <= a['peak_bytes'] <= a['mapped_bytes'], (seq, name, a)
            if hit:
                assert q['identifiers']['requests'] == 0, q
                assert q['arenas']['parser_nodes']['allocations'] == 0, q
                assert q['arenas']['backend_scratch']['allocations'] == 0, q
                assert (work/f'{seq}.obj').read_bytes() == (work/f'{seen[source_index]}.obj').read_bytes()
            else:
                seen[source_index] = seq
        assert profiles[0]['arenas']['parser_metadata']['allocations'] > profiles[1]['arenas']['parser_metadata']['allocations']
        assert len(seen) == 4
    else:
        count = 17
        sources = ['main with spaces.ult'] + [f'part {i}.ult' for i in range(1, count)]
        prototypes = ''.join(f'{"int" if kind == "worker" else "u32"} part_{i}();\n' for i in range(1, count))
        calls = ' + '.join(f'part_{i}()' for i in range(1, count))
        expected = sum(range(1, count))
        (work/sources[0]).write_text(prototypes + (f'int main(void) {{ return ({calls}) != {expected}; }}\n' if kind == 'worker' else f'i64 main() {{ print({calls}); return 0; }}\n'))
        for i, source in enumerate(sources[1:], 1):
            # Repeated names in independent units exercise state isolation.
            text = (f'static int helper(void) {{ return {i}; }}\nint part_{i}(void) {{ return helper(); }}\n'
                    if kind == 'worker' else f'struct local_type alias local_type {{ u32 value; }};\n'
                    f'enum local_enum : u32 {{ VALUE = {i} }}\n'
                    f'internal u32 helper() {{ local_type v = {{(u32)local_enum.VALUE}}; return v.value; }}\n'
                    f'u32 part_{i}() {{ return helper(); }}\n')
            (work/source).write_text(text)
        cache = ['--object-cache', 'objects', '--object-cache-stats'] if kind == 'ultima' else []
        base = [driver, '--compiler', compiler, '-Odev', '-j', '1', '-o', 'app.exe', *cache]
        normal = run([*base[:len(base)-len(cache)], *sources])
        assert 'persistent worker)' not in normal.stdout
        previous = run([work/'app.exe']).stdout
        if kind == 'ultima': assert previous.strip() == str(expected)
        p = run([*base, '--persistent-workers', *sources])
        assert '3 compiler processes for 17 units' in p.stdout, p.stdout
        assert p.stdout.count('Ultima worker: request ') == count
        assert run([work/'app.exe']).stdout == previous
        if kind == 'ultima': assert p.stderr.count('Object cache: miss, stored') == count, p.stderr
        assert not list(work.glob('*.ultima-build-*'))
        # Concurrent workers; all units still link in original order.
        parallel = base.copy(); parallel[parallel.index('-j')+1] = '3'
        p = run([*parallel, '--persistent-workers', *sources])
        assert 3 <= int(re.search(r'(\d+) compiler processes for 17 units', p.stdout)[1]) <= 5
        assert p.stdout.count('Ultima worker: request ') == count
        assert run([work/'app.exe']).stdout == previous
        if kind == 'ultima': assert p.stderr.count('Object cache: hit') == count, p.stderr
        original = (work/'app.exe').read_bytes()
        (work/sources[2]).write_text('this is not valid source !\n')
        p = run([*base, '--persistent-workers', *sources], ok=False)
        assert 'Compilation failed:' in p.stderr and 'UltimaBuild: linking' not in p.stdout
        assert p.stdout.count('Ultima worker: request ') == 3, p.stdout
        assert '1 compiler processes for 17 units' in p.stdout
        assert (work/'app.exe').read_bytes() == original
        assert not list(work.glob('*.ultima-build-*'))
        run([*base, '--persistent-workers', '--persistent-workers', *sources], ok=False)
        # Validate the whole manifest before executing even the first request.
        valid = manifest([(sources[1], 'first.obj'), (sources[3], 'second.obj')])
        # The retired C manifest writer was not used by the scheduler. The
        # private batch reader remains supported for prebuilt manifests.
        (work/'valid.batch').write_bytes(valid)
        p = run([compiler, '--worker-batch', 'valid.batch', '-O0'])
        assert p.stdout.count('Ultima worker: request ') == 2, p.stdout
        for name in ('first.obj', 'second.obj'):
            assert (work/name).stat().st_size > 0
            (work/name).unlink()
        for data in (valid[:-1], valid+b'junk', b'ULTWORK1'+struct.pack('<I',9),
                     b'ULTWORK1'+struct.pack('<II',1,2**32-1),
                     manifest([(sources[1], 'first.obj'), ('-c','second.obj')]),
                     manifest([(sources[1], 'first.obj'), ('bad\0name','second.obj')])):
            (work/'bad.batch').write_bytes(data)
            p = run([compiler, '--worker-batch', 'bad.batch'], ok=False)
            assert 'Invalid Ultima worker batch' in p.stderr
            assert not (work/'first.obj').exists() and not (work/'second.obj').exists()
print('Persistent worker',kind,'passed')
