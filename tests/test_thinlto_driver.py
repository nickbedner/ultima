"""Driver ThinLTO tests with real Clang bitcode, independent of Ultima's frontend."""
from pathlib import Path
import subprocess
import sys
import tempfile

build, worker, clang = (Path(p).resolve() for p in sys.argv[1:4])
case = sys.argv[4]
with tempfile.TemporaryDirectory(prefix='ultima thin driver ') as directory:
    work = Path(directory)
    (work / 'probe.c').write_text('int main(void){return 0;}\n')
    p = subprocess.run([str(clang), '-O2', '-flto=thin', '-fuse-ld=lld', 'probe.c', '-o', 'probe.exe'], cwd=work, capture_output=True, text=True)
    if p.returncode:
        print('Clang/LLD ThinLTO unavailable:', p.stderr); sys.exit(77)
    (work / 'main.ult').write_text('int answer(int); int main(void){return answer(21)!=42;}\n')
    (work / 'answer.ult').write_text('int answer(int x){return x*2;}\n')
    output = work / 'application.exe'
    units = ('main.ult', 'answer.ult')
    (work / 'sdk.stamp').write_text('local test toolchain\n')
    cache = ('--link-cache', 'records', '--link-cache-stamp', 'sdk.stamp')
    backend = work / 'backend cache, spaces'
    thin = ('--lto=thin', '--thinlto-cache', str(backend))
    def run(*args, ok=True, sources=units, jobs=2):
        p = subprocess.run([str(build), '--compiler', str(worker), '-j', str(jobs), '-o', str(output), *args, *sources], cwd=work, capture_output=True, text=True, timeout=60)
        assert (p.returncode == 0) == ok, (p.stdout, p.stderr)
        assert not list(work.glob('*.ultima-build-*'))
        return p
    def execute(expected=0):
        assert subprocess.run([str(output)], cwd=work, timeout=15).returncode == expected
    def entries():
        return {f.name: (f.read_bytes(), f.stat().st_mtime_ns) for f in backend.glob('llvmcache-*') if f.is_file()}
    if case == 'backend':
        run(*thin); execute(); first = entries(); assert len(first) >= 2, first
        run(*thin); execute(); assert entries() == first, 'backend cache not reused'
        (work / 'answer.ult').write_text('int answer(int x){return x*2+1;}\n')
        run(*thin); execute(1); assert set(entries()) - set(first), 'changed module did not create new backend entries'
    elif case == 'modes':
        for flags in (('--lto',), ('--lto=thin',), ('--lto=thin','-O3'), ('-O3',)):
            assert 'Link cache: miss' in run(*flags,*cache).stdout; execute()
            assert 'Link cache: hit' in run(*flags,*cache).stdout; execute()
        assert 'Link cache: miss' in run('--lto=thin', '-O3', *cache, jobs=1).stdout
    elif case == 'failure':
        run(*thin); execute(); old=output.read_bytes()
        assert 'Link failed' in run(*thin, sources=('main.ult',), ok=False).stderr
        assert output.read_bytes()==old; execute()
        for flags in (('--lto=thin','-Odev'),('--lto','--lto=thin'),('--lto=thin','--lto=thin'),('--thinlto-cache','cache'),('--lto','--thinlto-cache','cache')):
            assert run(*flags,ok=False).returncode==2
        assert output.read_bytes()==old
    else:
        raise AssertionError(case)
