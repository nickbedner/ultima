"""Exercise the production COFF archive reader with real cross-target LLD."""
from pathlib import Path
import os
import io
import shutil
import subprocess
import sys
import tarfile
import tempfile

fixture, clang = (Path(p).resolve() for p in sys.argv[1:3])

def tool(name):
    p = clang.parent / (name + ('.exe' if os.name == 'nt' else ''))
    return str(p) if p.is_file() else shutil.which(name)

lld, ar = tool('lld-link'), tool('llvm-ar')
if not lld or not ar:
    sys.exit(77)
if len(sys.argv) > 3 and sys.argv[3] == 'native':
    assert os.name == 'nt'
    with tempfile.TemporaryDirectory(prefix='ultima coff native ') as temp:
        work = Path(temp)
        source = work / 'native.c'; obj = work / 'native.obj'
        lib = work / 'ultima_coff_dep_test.lib'
        stamp = work / 'sdk.stamp'; stamp.write_text('native sdk\n')
        cache = work / 'link records'; output = work / 'game with spaces.exe'
        pdb = output.with_suffix('.pdb')
        (work / 'main.ult').write_text('extern i32 native_answer();\ni64 main() { print(native_answer()); return 0; }\n')
        def library(value):
            source.write_text(f'int native_answer(void) {{ return {value}; }}\n')
            subprocess.run([str(clang), '-c', str(source), '-o', str(obj)], check=True)
            subprocess.run([ar, 'rcs', str(lib), str(obj)], check=True)
        def build(status, debug=False, ok=True):
            p = subprocess.run([str(fixture), '-Odev', '-j', '1', '-o', str(output),
                                '--object-cache', 'objects', '--link-cache', str(cache),
                                '--link-cache-stamp', str(stamp), '--link-cache-dependencies',
                                '--library', 'ultima_coff_dep_test', *(['-g'] if debug else []), 'main.ult'],
                               cwd=work, capture_output=True, text=True, timeout=120)
            assert (p.returncode == 0) == ok, (p.stdout, p.stderr)
            assert 'Link cache: '+status in p.stdout, p.stdout
            assert not list(work.glob('*.ultima-build-*')), p.stderr
            if status == 'miss' and ok: assert 'Link cache: stored' in p.stdout, p.stdout
            if status == 'hit': assert 'UltimaBuild: linking' not in p.stdout, p.stdout
        def execute(value):
            p = subprocess.run([str(output)], capture_output=True, text=True, timeout=20)
            assert p.returncode == 0 and p.stdout.strip() == str(value), (p.stdout, p.stderr)
        library(42); build('miss'); execute(42); build('hit')
        entry, = cache.glob('*.uld'); assert b'ultima_coff_dep_test.lib' in entry.read_bytes()
        old = lib.stat(); library(43); os.utime(lib, ns=(old.st_atime_ns, old.st_mtime_ns))
        build('miss'); execute(43); build('hit')
        previous = output.read_bytes(); lib.unlink(); build('miss', ok=False)
        assert output.read_bytes() == previous
        library(43); build('miss', debug=True); execute(43); build('hit', debug=True)
        assert pdb.is_file()
        pdb.write_bytes(pdb.read_bytes()+b'changed'); build('miss', debug=True); build('hit', debug=True)
    print('Native Windows COFF link-cache integration passed')
    sys.exit(0)
with tempfile.TemporaryDirectory(prefix='ultima coff deps ') as temp:
    work = Path(temp)
    stage = work / 'private stage'; stage.mkdir()
    output = work / 'game.exe'; pdb = work / 'game.pdb'
    exe = stage / 'result.exe'; archive = stage / 'link-dependencies.tar'
    unit = stage / 'unit.obj'; runtime = work / 'runtime.obj'
    libdir = work / ('long library path ' + 'x'*80); libdir.mkdir()
    lib = libdir / 'answer.lib'; obj = work / 'answer.obj'
    stamp = work / 'stamp'; stamp.write_text('toolchain identity\n')
    cache = work / 'records'

    def compile_c(dest, code, probe=False):
        src = dest.with_suffix('.c'); src.write_text(code)
        p = subprocess.run([str(clang), '--target=x86_64-pc-windows-msvc', '-c', str(src), '-o', str(dest)], capture_output=True)
        if probe and p.returncode: sys.exit(77)
        assert p.returncode == 0, p.stderr

    compile_c(unit, 'int answer(void); int runtime(void); int main(void) { return answer()+runtime(); }', True)
    compile_c(runtime, 'int runtime(void) { return 0; }')
    def library(value):
        compile_c(obj, f'int answer(void) {{ return {value}; }}')
        subprocess.run([ar, 'rcs', str(lib), str(obj)], check=True)
    def link():
        subprocess.run([lld, '/entry:main', '/subsystem:console', '/nodefaultlib', '/debug:full', '/manifest:embed',
                        '/out:'+str(exe), '/pdb:'+str(pdb), '/reproduce:'+str(archive),
                        '/libpath:'+str(libdir), str(unit), str(runtime), 'answer.lib'], check=True)
        shutil.copyfile(exe, output)
    def record(op, ok=True):
        p = subprocess.run([str(fixture), 'coff-'+op, *map(str,(cache, stamp, output, pdb, unit, runtime, clang, archive, exe))], capture_output=True)
        if (p.returncode == 0) != ok and archive.exists():
            try:
                with tarfile.open(archive, 'r:') as reproducer:
                    print('LLD reproducer entries:', [(member.name, member.size) for member in reproducer])
            except (tarfile.TarError, OSError) as exc:
                print('LLD reproducer inspection failed:', exc)
        assert (p.returncode == 0) == ok, (op, p.returncode, p.stderr)

    library(42); link(); record('store'); record('hit')
    entry, = cache.glob('*.uld'); original = entry.read_bytes(); tar = archive.read_bytes()
    assert b'answer.lib' in original and b'runtime.obj' in original and b'unit.obj' not in original
    archive.unlink(); record('hit') # No reproducer required for a warm hit.
    archive.write_bytes(tar)
    # Force a USTAR split path independently of the installed LLVM version.
    # Repack the actual captured bytes, changing only the path encoding.
    def prefixed_archive(unsafe=False):
        result = bytearray()
        with tarfile.open(fileobj=io.BytesIO(tar), mode='r:') as original_tar:
            for member in original_tar:
                data = original_tar.extractfile(member).read()
                if member.name.endswith('/runtime.obj'):
                    prefix, name = member.name.rsplit('/', 1)
                    if unsafe:
                        prefix += '/private stage/..'
                    prefix = prefix.encode('ascii')
                    assert len(prefix) <= 155
                    info = tarfile.TarInfo(name)
                    info.size = len(data)
                    header = bytearray(info.tobuf(format=tarfile.USTAR_FORMAT))
                    header[345:345+len(prefix)] = prefix
                    header[148:156] = b' '*8
                    header[148:156] = f'{sum(header):06o}\0 '.encode('ascii')
                    result.extend(header)
                else:
                    result.extend(member.tobuf(format=tarfile.PAX_FORMAT))
                result.extend(data)
                result.extend(b'\0' * (-len(data) % 512))
        return bytes(result) + b'\0'*1024

    archive.write_bytes(prefixed_archive()); record('store'); record('hit')
    assert entry.read_bytes() == original
    archive.write_bytes(prefixed_archive(unsafe=True)); record('store', False)
    assert entry.read_bytes() == original
    archive.write_bytes(tar)
    # Bad tar checksum, truncation and nonzero trailing content cannot be stored.
    for bad in (tar[:100], b'X'+tar[1:], tar[:-1024], tar+b'bad'):
        archive.write_bytes(bad); record('store', False); assert entry.read_bytes() == original
    archive.write_bytes(tar)
    # Archive contains old library contents even after its timestamp is restored.
    old = lib.stat(); library(43); os.utime(lib, ns=(old.st_atime_ns, old.st_mtime_ns))
    record('hit', False); record('store', False); assert entry.read_bytes() == original
    link(); record('store'); record('hit')
    pdb.write_bytes(pdb.read_bytes()+b'corrupt'); record('hit', False)
    link(); record('store'); record('hit')
    lib.unlink(); record('hit', False)
print('COFF dependency archive, long names, stale bytes, PDB and malformed tar tests passed')
