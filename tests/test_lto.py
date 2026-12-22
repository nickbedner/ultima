"""Real Ultima LTO integration tests. Link cases require a working Clang/LLD."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

compiler, build, clang = (Path(p).resolve() for p in sys.argv[1:4])
case = sys.argv[4]
mode = sys.argv[5] if len(sys.argv) > 5 else "--lto"
assert mode in ("--lto", "--lto=thin")
MAGICS = (b'BC\xc0\xde', b'\xde\xc0\x17\x0b')
with tempfile.TemporaryDirectory(prefix='ultima lto ') as directory:
    work = Path(directory)
    output = work / 'application with spaces.exe'
    obj = work / 'unit.obj'
    (work / 'shared.hult').write_text('u32 answer(u32 x);\n')
    (work / 'main.ult').write_text('include "shared.hult";\ni64 main() { print(answer(21)); return 0; }\n')
    (work / 'answer.ult').write_text('include "shared.hult";\nu32 answer(u32 x) { return x * 2; }\n')
    sources = ('main.ult', 'answer.ult')

    def run(program, *args, ok=True):
        p = subprocess.run([str(program), *map(str, args)], cwd=work,
                           capture_output=True, text=True, timeout=120)
        assert (p.returncode == 0) == ok, (p.returncode, p.stdout[-3000:], p.stderr[-3000:])
        return p

    def unit(*args, source='answer.ult', ok=True):
        return run(compiler, '-c', '--no-token-dump', source, '-o', obj, *args, ok=ok)

    def link(*args, units=sources, ok=True):
        p = run(build, '-j', '2', '-o', output, *args, *units, ok=ok)
        assert not list(work.glob('*.ultima-build-*'))
        return p

    def execute(expected='42'):
        p = run(output)
        assert p.stdout.strip() == expected, p.stdout

    def need_linker():
        (work / 'probe.c').write_text('int main(void) { return 0; }\n')
        p = subprocess.run([str(clang), '-O2', '-flto=thin' if mode == '--lto=thin' else '-flto=full', '-fuse-ld=lld', 'probe.c',
                            '-o', 'probe.exe'], cwd=work, capture_output=True, text=True, timeout=60)
        if p.returncode:
            print('Clang/LLD LTO unavailable:', p.stderr)
            sys.exit(77)

    if case == 'object':
        unit('-O2'); assert obj.read_bytes()[:4] not in MAGICS
        for flags in ((mode,), (mode, '-O2'), (mode, '-O3')):
            unit(*flags, '--depfile', 'unit.d')
            assert obj.read_bytes()[:4] in MAGICS
            assert 'shared.hult' in (work / 'unit.d').read_text()
    elif case == 'cache':
        cache = ('--object-cache', 'cache', '--object-cache-stats')
        for flags in (('-O2',), ('--lto', '-O2'), ('--lto=thin', '-O2'), ('--lto=thin', '-O3')) if mode == '--lto=thin' else (('-O2',), (mode, '-O2'), (mode, '-O3')):
            p = unit(*flags, *cache); assert 'Object cache: miss, stored' in p.stderr, p.stderr
            before = obj.read_bytes()
            assert (before[:4] in MAGICS) == ('--lto' in flags or '--lto=thin' in flags)
            obj.unlink()
            p = unit(*flags, *cache, '--depfile', 'unit.d'); assert 'Object cache: hit' in p.stderr, p.stderr
            assert obj.read_bytes() == before and 'shared.hult' in (work / 'unit.d').read_text()
        (work / 'shared.hult').write_text('u32 answer(u32 x);\n// changed dependency\n')
        p = unit(mode, '-O2', *cache); assert 'Object cache: miss' in p.stderr
    elif case == 'reject':
        for args in ((mode, '-Odev'), (mode, '-O0'), (mode, '-O1'), (mode, '-Os'),
                     (mode, '-Oz'), (mode, mode)):
            assert unit(*args, ok=False).returncode == 2
        assert run(compiler, mode, 'main.ult', ok=False).returncode == 2
        assert run(compiler, mode, '--check', 'main.ult', ok=False).returncode == 2
        (work / 'reject.ult').write_text('u32 rejected(u32 x) @optimize(2) { return x; }\n')
        p = unit(mode, source='reject.ult', ok=False)
        assert 'explicit @optimize' in p.stderr
        (work / 'reject.ult').write_text('u32 rejected(u32 x) { return asm(u32, "bswap $0", "=r,0", x); }\n')
        p = unit(mode, source='reject.ult', ok=False)
        assert 'inline or naked assembly' in p.stderr
        assert not obj.exists()
        assert link(mode, '-Odev', ok=False).returncode == 2
    elif case == 'cross_unit':
        need_linker()
        if mode == '--lto=thin':
            (work / 'main.ult').write_text('include "shared.hult";\ninternal u32 helper(u32 x) @noinline { return x + 1; }\ni64 main() { print(answer(helper(20))); return 0; }\n')
            (work / 'answer.ult').write_text('include "shared.hult";\ninternal u32 helper(u32 x) @noinline { return x * 2; }\nu32 answer(u32 x) { return helper(x); }\n')
        for flags in ((mode,), (mode, '-O3')):
            link(*flags); execute()
        # Ordinary external object remains a native object during the LTO link.
        (work / 'extra.c').write_text('unsigned extra(unsigned x) { return x+1; }\n')
        run(clang, '-c', 'extra.c', '-o', 'extra.obj')
        (work / 'answer.ult').write_text('include "shared.hult";\nextern u32 extra(u32 x);\nu32 answer(u32 x) { return extra(x * 2); }\n')
        link(mode, '--link', 'extra.obj'); execute('43')
    elif case == 'dispatch':
        need_linker()
        (work / 'answer.ult').write_text('''include "shared.hult";
@comptime if (target.arch == ARCH_X64) {
  u32 specialized(u32 x) @cpu("+avx2") { return x * 2; }
  u32 answer(u32 x) { if (cpu_supports(cpu_feature.AVX2)) return specialized(x); return x * 2; }
} else {
  u32 answer(u32 x) { return x * 2; }
}
''')
        link(mode, '-O3'); execute()
    elif case == 'backend_cache':
        need_linker()
        assert mode == '--lto=thin'
        backend = work / 'backend cache, spaces'
        flags = (mode, '--thinlto-cache', backend, '--object-cache', 'objects', '--object-cache-stats')
        link(*flags); execute()
        def entries():
            return {f.name: (f.read_bytes(), f.stat().st_mtime_ns) for f in backend.glob('llvmcache-*') if f.is_file()}
        first = entries(); assert len(first) >= 2, first
        p = link(*flags); execute()
        assert p.stderr.count('Object cache: hit') == 2 and entries() == first
        (work / 'answer.ult').write_text('include "shared.hult";\nu32 answer(u32 x) { return x * 2 + 1; }\n')
        link(*flags); execute('43')
        assert set(entries()) - set(first)
    elif case in ('link_cache', 'failure'):
        need_linker()
        stamp = work / 'toolchain.stamp'; stamp.write_text('local LTO toolchain\n')
        cache = ('--object-cache', 'objects', '--object-cache-stats', '--link-cache', 'links', '--link-cache-stamp', stamp)
        p = link(mode, *cache); assert 'Link cache: miss' in p.stdout; execute()
        original = output.read_bytes(); mtime = output.stat().st_mtime_ns
        p = link(mode, *cache); assert 'Link cache: hit' in p.stdout and p.stderr.count('Object cache: hit') == 2
        assert output.read_bytes() == original and output.stat().st_mtime_ns == mtime
        if case == 'link_cache':
            p = link(mode, '-O3', *cache); assert 'Link cache: miss' in p.stdout; execute()
            p = link(mode, '-O3', *cache); assert 'Link cache: hit' in p.stdout
            p = link('-O3', *cache); assert 'Link cache: miss' in p.stdout; execute()
        else:
            p = link(mode, *cache, units=('main.ult',), ok=False)
            assert 'Link failed' in p.stderr and output.read_bytes() == original; execute()
    else:
        raise AssertionError(case)
