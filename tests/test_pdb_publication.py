"""Exercise the production PDB pair publisher/cache with real PE/PDB files.
Cross-generate a freestanding COFF object; no Windows SDK or emulator needed.
"""
from pathlib import Path
import os
import shutil
import subprocess
import sys
import tempfile

fixture, clang = (Path(p).resolve() for p in sys.argv[1:3])
subprocess.run([str(fixture), 'paths'], check=True)
lld = clang.parent / ('lld-link.exe' if os.name == 'nt' else 'lld-link')
if not lld.is_file():
    lld = shutil.which('lld-link')
if not lld:
    print('No lld-link available for cross-target PDB fixture')
    sys.exit(77)
with tempfile.TemporaryDirectory(prefix='ultima pdb ') as temp:
    work = Path(temp)
    stage = work / 'private stage'; stage.mkdir()
    exe = work / 'game with spaces.exe'; pdb = exe.with_suffix('.pdb')
    staged_exe = stage / 'result.exe'; staged_pdb = stage / pdb.name
    backup = stage / 'previous-pdb.backup'
    obj = work / 'unit.obj'; source = work / 'unit.c'
    stamp = work / 'stamp'; stamp.write_text('toolchain identity\n')
    cache = work / 'links'
    def run(*args, ok=True):
        p = subprocess.run([str(fixture), *map(str, args)], capture_output=True, text=True)
        assert (p.returncode == 0) == ok, (args, p.returncode, p.stderr)
    def link(value):
        source.write_text(f'int main(void) {{ return {value}; }}\n')
        p = subprocess.run([str(clang), '--target=x86_64-pc-windows-msvc', '-g', '-gcodeview', '-c', str(source), '-o', str(obj)], capture_output=True)
        if p.returncode and not obj.exists():
            print('Configured compiler cannot produce COFF:', p.stderr.decode(errors='replace'))
            sys.exit(77)
        assert p.returncode == 0, p.stderr
        subprocess.run([str(lld), '/entry:main', '/subsystem:console', '/nodefaultlib', '/debug:full',
                        '/out:'+str(staged_exe), '/pdb:'+str(staged_pdb), '/pdbaltpath:%_PDB%', str(obj)], check=True)
        image = staged_exe.read_bytes(); pos = image.index(b'RSDS') + 24
        assert image[pos:image.index(b'\0',pos)] == pdb.name.encode()
        assert staged_pdb.read_bytes().startswith(b'Microsoft C/C++ MSF 7.00')
    def publish(ok=True, image=staged_exe):
        run('publish', image, staged_pdb, exe, pdb, backup, ok=ok)
    def record(op, ok=True):
        run(op, cache, stamp, exe, pdb, obj, clang, ok=ok)
    link(0); publish(); original = exe.read_bytes(), pdb.read_bytes()
    assert not staged_exe.exists() and not staged_pdb.exists() and not backup.exists()
    record('store'); record('hit')
    pdb.unlink(); record('hit', ok=False); pdb.write_bytes(original[1]); record('hit')
    pdb.write_bytes(original[1]+b'changed'); record('hit', ok=False); pdb.write_bytes(original[1])
    exe.write_bytes(original[0]+b'changed'); record('hit', ok=False); exe.write_bytes(original[0]); record('hit')
    link(1)
    # A non-PDB destination cannot be overwritten, even with a valid staged pair.
    pdb.write_bytes(b'unrelated data'); publish(ok=False)
    assert pdb.read_bytes()==b'unrelated data' and exe.read_bytes()==original[0]
    pdb.write_bytes(original[1])
    # Force the second rename to fail (EXDEV) after PDB publication. This
    # exercises rollback rather than just preflight rejection.
    if os.name != 'nt' and Path('/dev/shm').is_dir() and os.stat('/dev/shm').st_dev != work.stat().st_dev:
        with tempfile.TemporaryDirectory(dir='/dev/shm') as separate:
            image = Path(separate) / 'image.exe'; shutil.copyfile(staged_exe,image)
            publish(ok=False,image=image)
            assert (exe.read_bytes(),pdb.read_bytes())==original and not backup.exists()
        link(1)
    publish(); assert not backup.exists()
    assert exe.read_bytes()!=original[0]
    record('hit',ok=False); record('store'); record('hit')
print('PDB publication, final embedded filename, rollback and paired cache validation passed')
