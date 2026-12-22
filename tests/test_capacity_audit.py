"""Remaining source/path bounds and intentional resource limits."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]
with tempfile.TemporaryDirectory(prefix='ultima-audit-') as directory:
    work = Path(directory)
    source = work / 'main.ult'

    def run(*args, cwd=work, success=True):
        p = subprocess.run([str(compiler), '-Odev', *map(str, args)], cwd=cwd,
                           capture_output=True, text=True, timeout=60)
        assert (p.returncode == 0) == success, (p.returncode, p.stdout[-3000:], p.stderr[-3000:])
        return p

    def reject(message, *args):
        p = run('--check', '--diagnostic-format=json', *args, source, success=False)
        d = json.loads(p.stdout)['diagnostics'][0]
        assert message in d['message'], d
        return d

    if case == 'root_nul':
        source.write_bytes(b'i64 main() { return 0; }\x00invalid')
        d = reject('embedded NUL byte')
        assert Path(d['file']) == source, d
        p = run('-c', source, '-o', 'bad.obj', success=False)
        assert 'embedded NUL byte' in p.stderr and not (work / 'bad.obj').exists()
    elif case == 'include_nul':
        (work / 'bad.hult').write_bytes(b'const VALUE = 42;\x00invalid')
        source.write_text('include "bad.hult";\ni64 main() { return 0; }')
        (work / 'cache').mkdir()
        d = reject('embedded NUL byte', '--header-cache', work / 'cache')
        assert 'bad.hult' in d['message'] and Path(d['file']) == source, d
        assert not list((work / 'cache').iterdir())
    elif case == 'oversize':
        # POSIX sparse files exercise the size check without allocating 2 GiB
        # of disk or memory. Windows files need explicit sparse-file setup.
        if os.name != 'nt':
            with source.open('wb') as f:
                f.truncate(2**31)
            reject('maximum byte length for source coordinates')
            source.rename(work / 'huge.hult')
            source.write_text('include "huge.hult";\ni64 main() { return 0; }')
            d = reject('maximum byte length for source coordinates')
            assert 'huge.hult' in d['message'], d
    elif case == 'long_path':
        # Native Windows filesystem path policy can restrict this independently
        # of Ultima. Exercise the POSIX getcwd growth path on supported systems.
        if os.name != 'nt':
            deep = work
            for i in range(14):
                deep = deep / (f'd{i}_' + 'x' * 92)
                deep.mkdir()
            assert len(str(deep)) > 1024
            (deep / 'header.hult').write_text('const VALUE = 42;')
            (deep / 'main.ult').write_text(f'include "{deep / "header.hult"}";\ni64 main() {{ print(VALUE); return 0; }}')
            p = run('-c', 'main.ult', '-o', 'main.obj', cwd=deep)
            assert 'CWD: ' + str(deep.resolve()) + '\n' in p.stdout, p.stdout[-2000:]
            assert (deep / 'main.obj').is_file()
    elif case == 'deep_include':
        count = 350
        for i in range(count):
            text = f'include "h{i+1}.hult";\n' if i+1 < count else 'include "./h0.hult";\nconst VALUE = 42;\n'
            (work / f'h{i}.hult').write_text(text)
        source.write_text('include "h0.hult";\ninclude "./h349.hult";\ni64 main() { print(VALUE); return 0; }')
        (work / 'cache').mkdir()
        for label in ('misses', 'hits'):
            p = run('--check', '--header-cache', work / 'cache', '--header-cache-stats', source)
            assert f'{count} {label}' in p.stderr, p.stderr
    elif case == 'deep_conditions':
        source.write_text('@comptime if (true) {\n' * 600 + 'const VALUE = 42;\n' + '}\n' * 600 + 'i64 main() { print(VALUE); return 0; }')
        run('--check', source)
    elif case == 'wide_types':
        # Layout queries do not allocate the queried object. Verify a bound
        # above UINT32_MAX and a deeply indirect pointer, not a giant allocation.
        source.write_text('const BIG = size(u8[4294967296]);\ni64 main() { u32' + '*' * 300 + ' p = null; print(BIG); print(size(p)); return 0; }')
        run(source, '-o', 'sample.exe')
        p = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True, timeout=10)
        assert p.returncode == 0 and p.stdout.strip() == '4294967296\n8', (p.stdout, p.stderr)
        source.write_text('i64 main() { print(size(u64[9223372036854775807])); return 0; }')
        reject('array object size exceeds native addressable range')
    else:
        raise AssertionError(case)
