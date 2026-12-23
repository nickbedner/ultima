"""Cross-build process reuse, isolation, recycling and daemon framing."""
from pathlib import Path
import os
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from ultima_daemon import frame

kind, driver, compiler = sys.argv[1:4]
driver, compiler = (str(Path(p).resolve()) for p in (driver, compiler))
assert kind in ('worker', 'ultima')
with tempfile.TemporaryDirectory(prefix='ultima daemon ') as folder:
    work = Path(folder)
    source = work / 'main with spaces.ult'
    output = work / 'program with spaces.exe'
    def write_source(value):
        source.write_text(f'int main(void) {{ return {value}; }}\n' if kind == 'worker'
                          else f'i64 main() {{ return {value}; }}\n')
    if kind == 'worker':
        copy = work / 'compiler with spaces'
        shutil.copy2(compiler, copy)
        compiler = str(copy)
    write_source(0)
    proc = subprocess.Popen([driver, '--daemon-session'], cwd=work,
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    def read_until(prefix):
        lines = []
        for line in proc.stdout:
            lines.append(line.decode(errors='replace').rstrip())
            if line.startswith(prefix):
                return '\n'.join(lines)
        raise AssertionError((proc.poll(), lines))
    def build(*extra, ok=True, level='-Odev', jobs='1'):
        args = ['--compiler', compiler, '-j', jobs, level, '-o', output.name,
                source.name, *extra]
        proc.stdin.write(frame(args)); proc.stdin.flush()
        text = read_until(b'Ultima daemon: result ')
        assert text.endswith('result 0') == ok, text
        assert not list(work.glob('program*.ultima-build-*')), text
        return text
    def warm(text, count, new):
        assert f'Ultima daemon: {count} warm workers, {new} new processes' in text, text
    def run(expected):
        assert subprocess.run([str(output)], cwd=work, timeout=20).returncode == expected
    try:
        read_until(b'Ultima daemon: ready')
        warm(build(), 0, 1); run(0)
        write_source(3)
        text = build(); warm(text, 1, 0)
        assert 'Ultima worker: request 2:' in text, text
        run(3)
        for i in range(3, 9):
            text = build(); warm(text, 1, 0)
            assert f'Ultima worker: request {i}:' in text, text
        warm(build(), 0, 1)  # recycle after eight total units
        warm(build(level='-O1'), 0, 1)
        warm(build(level='-O1'), 1, 0)
        if kind == 'worker':
            # Replace executable contents without changing its argument or mtime.
            info = copy.stat()
            updated = work / 'replacement'
            shutil.copy2(copy, updated)
            with updated.open('ab') as f: f.write(b'daemon executable changed')
            os.utime(updated, ns=(info.st_atime_ns, info.st_mtime_ns))
            os.replace(updated, copy)
            warm(build(level='-O1'), 0, 1)
        warm(build(jobs='2'), 0, 1)
        previous = output.read_bytes()
        source.write_text('this is invalid !\n')
        build(ok=False, jobs='2')
        assert output.read_bytes() == previous
        write_source(0)
        warm(build(jobs='2'), 0, 1); run(0)
        if kind == 'worker':
            (work / 'crash.ult').write_text('int other(void) { return 0; }\n')
            build('crash.ult', ok=False, jobs='2')
            warm(build(jobs='2'), 0, 1)
        # A two-slot pool remains alive across builds.
        (work / 'extra.ult').write_text('int extra(void) { return 1; }\n' if kind == 'worker'
                                        else 'u32 extra() { return 1; }\n')
        text = build('extra.ult', jobs='2')
        assert '1 warm workers, 1 new processes' in text, text
        warm(build('extra.ult', jobs='2'), 2, 0)
        if kind == 'worker':
            stamp = work / 'toolchain.stamp'; stamp.write_text('test toolchain\n')
            cache = ['--link-cache', 'links', '--link-cache-stamp', stamp.name]
            assert 'Link cache: stored' in build(*cache, jobs='2')
            assert 'Link cache: hit' in build(*cache, jobs='2')
        proc.stdin.write(b'ULTDAEM1'+struct.pack('<I',0)); proc.stdin.flush()
        proc.stdin.close()
        assert proc.wait(timeout=20) == 0
        assert not list(work.glob('.ultima-daemon.ultima-build-*'))
    finally:
        if proc.poll() is None:
            proc.kill(); proc.wait()
        proc.stdout.close()
        if not proc.stdin.closed: proc.stdin.close()
    # Malformed or truncated requests fail closed and leave no staging pool.
    for bad in (b'', b'garbage!', b'ULTDAEM1'+struct.pack('<I',4097),
                b'ULTDAEM1'+struct.pack('<II',1,3)+b'a\0b',
                b'ULTDAEM1'+struct.pack('<II',1,4)+b'x'):
        p = subprocess.run([driver, '--daemon-session'], cwd=work, input=bad,
                           capture_output=True, timeout=20)
        assert p.returncode == (2 if bad else 0), p
        assert not list(work.glob('.ultima-daemon.ultima-build-*'))
print('Daemon session', kind, 'passed')
