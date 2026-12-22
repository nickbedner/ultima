"""Full LTO driver test with Clang-produced bitcode (no Ultima frontend needed)."""
from pathlib import Path
import subprocess
import sys
import tempfile

build, fixture, clang = (Path(p).resolve() for p in sys.argv[1:4])
case = sys.argv[4]
with tempfile.TemporaryDirectory(prefix='ultima lto driver ') as directory:
    work = Path(directory)
    (work / 'probe.c').write_text('int main(void){return 0;}\n')
    probe = subprocess.run([str(clang), '-O2', '-flto=full', '-fuse-ld=lld', 'probe.c', '-o', 'probe'], cwd=work, capture_output=True, text=True)
    if probe.returncode:
        print('Clang/LLD unavailable:', probe.stderr); sys.exit(77)
    (work / 'main.ult').write_text('int answer(int); int main(void){return answer(21)!=42;}\n')
    (work / 'answer.ult').write_text('int answer(int x){return x*2;}\n')
    output = work / 'lto program.exe'
    stamp = work / 'sdk.stamp'; stamp.write_text('test sdk\n')
    cache = ('--link-cache', 'records', '--link-cache-stamp', str(stamp))
    units = ('main.ult', 'answer.ult')
    def run(*args, ok=True, status=None, sources=units, worker=fixture):
        p = subprocess.run([str(build), '--compiler', str(worker), '-j', '2', '-o', str(output), *args, *sources], cwd=work, capture_output=True, text=True, timeout=60)
        assert (p.returncode == 0) == ok, (p.stdout, p.stderr)
        if status: assert 'Link cache: '+status in p.stdout, p.stdout
        assert not list(work.glob('*.ultima-build-*'))
        return p
    def execute(expected=0):
        assert subprocess.run([str(output)], cwd=work, timeout=15).returncode == expected
    if case == 'cross_unit':
        run(); execute()
        run('--lto'); execute()
        run('--lto', '-O3'); execute()
        # Link a native object alongside bitcode inputs.
        (work / 'extra.c').write_text('int extra(void){return 1;}\n')
        subprocess.run([str(clang), '-c', 'extra.c', '-o', 'extra.o'], cwd=work, check=True)
        (work / 'answer.ult').write_text('int extra(void); int answer(int x){return x*2+extra();}\n')
        run('--lto', '--link', 'extra.o'); execute(1)
    elif case == 'cache':
        run('--lto', *cache, status='miss'); execute()
        before = output.read_bytes();mtime = output.stat().st_mtime_ns
        run('--lto', *cache, status='hit'); execute()
        assert before == output.read_bytes() and mtime == output.stat().st_mtime_ns
        run('--lto', '-O3', *cache, status='miss'); execute()
        run('--lto', '-O3', *cache, status='hit'); execute()
        run('-O3', *cache, status='miss'); execute()
        run('-O3', *cache, status='hit'); execute()
        (work / 'answer.ult').write_text('int answer(int x){return x*2+1;}\n')
        run('--lto', '-O3', *cache, status='miss'); execute(1)
    elif case == 'failure':
        run('--lto'); execute(); before = output.read_bytes()
        p = run('--lto', sources=('main.ult',), ok=False); assert 'Link failed' in p.stderr
        assert output.read_bytes() == before; execute()
        p = run('--lto', '-Odev', ok=False); assert p.returncode == 2
        # A compiler override that ignores --lto must not silently emit native code.
        script = work / 'ignore-lto'; script.write_text('#!/usr/bin/env python3\nimport os,sys\nos.execv('+repr(str(fixture))+', [ '+repr(str(fixture))+' ]+[a for a in sys.argv[1:] if a!="--lto"])\n'); script.chmod(0o755)
        p = run('--lto', ok=False, worker=script)
        assert 'did not emit LLVM bitcode' in p.stderr and output.read_bytes() == before; execute()
    else:
        raise AssertionError(case)
