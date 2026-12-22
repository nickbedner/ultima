"""Debug LTO integration (real compiler or POSIX native C worker)."""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

build, compiler, clang = (Path(p).resolve() for p in sys.argv[1:4])
mode, kind = sys.argv[4:6]
assert mode in ('--lto', '--lto=thin') and kind in ('ultima', 'worker')
windows = os.name == 'nt'
with tempfile.TemporaryDirectory(prefix='ultima debug lto ') as directory:
    work = Path(directory)
    output = work / 'game with spaces.exe'
    pdb = output.with_suffix('.pdb')
    sources = ('main.ult', 'helper.ult')
    (work / 'probe.c').write_text('int main(void){return 0;}\n')
    flto = '-flto=thin' if mode == '--lto=thin' else '-flto=full'
    probe = subprocess.run([str(clang), '-g', '-O2', flto, '-fuse-ld=lld', 'probe.c', '-o', 'probe.exe'], cwd=work, capture_output=True, text=True, timeout=60)
    if probe.returncode:
        print('Clang/LLD debug LTO unavailable:', probe.stderr)
        sys.exit(77)
    if kind == 'ultima':
        # An observable call and explicit noinline keep both functions alive
        # even when interprocedural constant propagation is profitable.
        (work / 'shared.hult').write_text('u32 answer(u32 x);\n')
        (work / 'main.ult').write_text('include "shared.hult";\ni64 main() { print(answer(21)); return 0; }\n')
        (work / 'helper.ult').write_text('include "shared.hult";\nu32 answer(u32 x) @noinline { u32 doubled = x * 2; print(doubled); return doubled; }\n')
    else:
        (work / 'main.ult').write_text('int answer(int); volatile int seed=21; int main(void){return answer(seed)!=42;}\n')
        (work / 'helper.ult').write_text('__attribute__((noinline)) int answer(int x){int doubled=x*2; return doubled;}\n')
    (work / 'stamp').write_text('local toolchain identity\n')
    cache = ('--link-cache', 'links', '--link-cache-stamp', 'stamp')
    backend = work / 'backend cache'
    flags = (mode, '--thinlto-cache', backend) if mode == '--lto=thin' else (mode,)
    if kind == 'ultima':
        flags += ('--object-cache', 'objects', '--object-cache-stats')
    def run(program, *args, ok=True):
        p = subprocess.run([str(program), *map(str,args)], cwd=work, capture_output=True, text=True, timeout=120)
        assert (p.returncode == 0) == ok, (p.returncode, p.stdout[-3000:], p.stderr[-3000:])
        return p
    def link(*extra, ok=True, units=sources):
        p = run(build, '--compiler', compiler, '-j', '2', '-o', output, *flags, *cache, *extra, *units, ok=ok)
        assert not list(work.glob('*.ultima-build-*'))
        return p
    def execute():
        p = run(output)
        if kind == 'ultima': assert p.stdout.split() == ['42','42'], p.stdout
    def check_debug():
        if windows:
            data = pdb.read_bytes()
            assert data.startswith(b'Microsoft C/C++ MSF 7.00')
            image = output.read_bytes(); pos = image.index(b'RSDS')+24
            assert image[pos:image.index(b'\0',pos)] == pdb.name.encode()
        else:
            data = output.read_bytes(); assert b'.debug_line' in data
        for source in sources: assert source.encode() in data, source
        if not windows and shutil.which('readelf'):
            info = run(shutil.which('readelf'), '--debug-dump=decodedline', output).stdout
            assert all(source in info for source in sources), info
    # Check debug cache separation, then the O3 configuration too. Objects
    # restored from cache must retain metadata and the executable must stay put.
    for extra in (('-O2',), ('-g','-O2'), ('-g','-O3')):
        p=link(*extra); assert 'Link cache: miss' in p.stdout and 'Link cache: stored' in p.stdout, p.stdout
        if kind=='ultima': assert p.stderr.count('Object cache: miss, stored')==2, p.stderr
        execute()
        if '-g' in extra: check_debug()
        elif windows: assert not pdb.exists()
        else: assert b'.debug_line' not in output.read_bytes()
        previous=output.read_bytes(),output.stat().st_mtime_ns
        symbols=(pdb.read_bytes(),pdb.stat().st_mtime_ns) if windows and '-g' in extra else None
        p=link(*extra); assert 'Link cache: hit' in p.stdout, p.stdout
        if kind=='ultima': assert p.stderr.count('Object cache: hit')==2, p.stderr
        assert (output.read_bytes(),output.stat().st_mtime_ns)==previous
        if symbols: assert (pdb.read_bytes(),pdb.stat().st_mtime_ns)==symbols
    if mode=='--lto=thin':
        entries={f.name:f.stat().st_mtime_ns for f in backend.glob('llvmcache-*') if f.is_file()}
        assert entries, 'missing ThinLTO cache entries'
        # Remove the executable to force a real backend cache lookup.
        output.unlink()
        assert 'Link cache: miss' in link('-g','-O3').stdout
        check_debug();execute()
        assert {f.name:f.stat().st_mtime_ns for f in backend.glob('llvmcache-*') if f.is_file()}==entries
    if windows:
        pdb.unlink();assert 'Link cache: miss' in link('-g','-O3').stdout;check_debug();execute()
        with pdb.open('ab') as f:f.write(b'changed')
        assert 'Link cache: miss' in link('-g','-O3').stdout;check_debug()
    previous=output.read_bytes(); symbols=pdb.read_bytes() if windows else None
    assert 'Link failed' in link('-g','-O3',units=('main.ult',),ok=False).stderr
    assert output.read_bytes()==previous
    if windows: assert pdb.read_bytes()==symbols
    execute()
print(kind, mode, 'debug LTO linking, cache separation and failure handling passed')
