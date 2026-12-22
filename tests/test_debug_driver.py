"""Independent Linux driver test using a real C worker and native linker."""
from pathlib import Path
import subprocess
import sys
import tempfile

build, worker = (Path(p).resolve() for p in sys.argv[1:3])
with tempfile.TemporaryDirectory(prefix='ultima debug driver ') as directory:
    work = Path(directory)
    output = work / 'app.exe'
    (work / 'main.ult').write_text('int helper(void);\nint main(void) { return helper() == 42 ? 0 : 1; }\n')
    (work / 'helper.ult').write_text('int helper(void) { return 42; }\n')
    (work / 'stamp').write_text('toolchain identity\n')
    args = ('--compiler', worker, '-j', '2', '--link-cache', 'links',
            '--link-cache-stamp', 'stamp', '-o', output, 'main.ult', 'helper.ult')
    def run(*extra, ok=True):
        p = subprocess.run([str(build), *map(str, extra), *map(str, args)], cwd=work,
                           capture_output=True, text=True, timeout=60)
        assert (p.returncode == 0) == ok, (p.stdout, p.stderr)
        return p
    for flags in ((), ('-g',)):
        p = run(*flags)
        assert 'Link cache: miss' in p.stdout and 'Link cache: stored' in p.stdout, p.stdout
        assert subprocess.run([str(output)], cwd=work).returncode == 0
        data = output.read_bytes()
        assert (b'.debug_line' in data) == bool(flags)
        if flags:
            assert b'main.ult' in data and b'helper.ult' in data
        before = output.stat().st_mtime_ns
        p = run(*flags)
        assert 'Link cache: hit' in p.stdout and 'UltimaBuild: linking' not in p.stdout
        assert output.stat().st_mtime_ns == before and output.read_bytes() == data
    assert run('-g', '--lto', '-O0', ok=False).returncode == 2
    assert run('-g', '-g', ok=False).returncode == 2
    assert not list(work.glob('*.ultima-build-*'))
