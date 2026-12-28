"""Source lifetimes, nested token-cache arenas, and bounded literal parsing."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]
with tempfile.TemporaryDirectory(prefix='ultima-sources-') as directory:
    work = Path(directory)
    source = work / 'main.ult'
    def run(*args, failure=None):
        p = subprocess.run([str(compiler), '--profile-compile=json', *args, str(source)],
                           cwd=work, capture_output=True, text=True)
        if failure is not None:
            assert p.returncode != 0 and failure in p.stderr, (p.stdout[-1000:], p.stderr)
            return p
        assert p.returncode == 0, (p.stdout[-1000:], p.stderr)
        profile = next(json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
        for name in ('parser_sources', 'header_tokens', 'parser_temporary', 'parser_metadata'):
            assert profile['arenas'][name]['live_bytes'] == 0, profile
        return profile['arenas'], p.stderr
    if case == 'root':
        text = 'i64 main() { return 0; }\n'
        source.write_bytes(text.encode())
        a, _ = run('--check')
        assert a['parser_sources']['allocations'] == 1, a # root bytes
        assert a['parser_metadata']['allocations'] == 1, a # root file identity
        assert a['parser_sources']['requested_bytes'] >= len(text) + 1
        assert a['header_tokens']['allocations'] == a['parser_temporary']['allocations'] == 0
    elif case == 'nested':
        (work / 'cache').mkdir()
        (work / 'deep.hult').write_text('const BASE = 40;\n')
        (work / 'outer.hult').write_text('include "deep.hult";\ni32 value() { return BASE + 2; }\n')
        source.write_text('include "outer.hult";\ninclude "deep.hult";\ni64 main() { print(value()); return 0; }\n')
        opts = ('-Odev', '--header-cache', 'cache', '--header-cache-stats', '-o', 'sample.exe')
        cold, stderr = run(*opts)
        assert '0 hits, 2 misses, 2 writes' in stderr, stderr
        warm, stderr = run(*opts)
        assert '2 hits, 0 misses, 0 writes' in stderr, stderr
        assert cold['header_tokens']['rewinds'] == warm['header_tokens']['rewinds'] == 2
        assert subprocess.check_output([str(work / 'sample.exe')], cwd=work).strip() == b'42'
        for path in (work / 'cache').glob('*.cache'):
            data = bytearray(path.read_bytes()); data[-1] ^= 1; path.write_bytes(data)
        repaired, stderr = run(*opts)
        assert '0 hits, 2 misses, 2 writes' in stderr, stderr
        assert repaired['header_tokens']['rewinds'] == 4, repaired
        _, stderr = run(*opts)
        assert '2 hits, 0 misses' in stderr, stderr
    elif case == 'reuse':
        (work / 'cache').mkdir()
        for i in range(30):
            (work / f'h{i}.hult').write_text(f'// header {i}\n')
        source.write_text(''.join(f'include "h{i}.hult";\n' for i in range(30)) + 'i64 main() { return 0; }\n')
        opts = ('--check', '--header-cache', 'cache', '--header-cache-stats')
        cold, stderr = run(*opts)
        assert '0 hits, 30 misses, 30 writes' in stderr, stderr
        warm, stderr = run(*opts)
        assert '30 hits, 0 misses, 0 writes' in stderr, stderr
        for a in (cold, warm):
            assert a['header_tokens']['blocks'] == 1 and a['header_tokens']['reused_blocks'] == 29, a
            assert a['parser_temporary']['blocks'] == 1 and a['parser_temporary']['reused_blocks'] == 29, a
    elif case == 'diagnostic':
        (work / 'header.hult').write_text('u32 wrong() { return missing_name; }\n')
        source.write_text('include "header.hult";\ni64 main() { return 0; }\n')
        (work / 'cache').mkdir()
        for _ in range(2):
            p = run('--check', '--header-cache', 'cache', failure='missing_name')
            assert 'header.hult:1:' in p.stderr, p.stderr
            assert 'return missing_name' in p.stderr, p.stderr
    elif case == 'numbers':
        zeros = '0' * 256
        source.write_text(f'i64 main() {{ u64 big = {zeros}18446744073709551615; f64 real = 1.{zeros}; char c = \'A\'; print(big); print(real == 1.0); print(c); return 0; }}\n')
        a, _ = run('-Odev', '-o', 'sample.exe')
        assert a['parser_temporary']['allocations'] == 2 and a['parser_temporary']['blocks'] == 1, a
        out = subprocess.check_output([str(work / 'sample.exe')], cwd=work).splitlines()
        assert out == [b'18446744073709551615', b'true', b'A'], out
        source.write_text(f'i64 main() {{ u64 big = {zeros}18446744073709551616; return 0; }}\n')
        run('--check', failure='Integer literal exceeds u64 range')
        source.write_text('i64 main() { f64 big = ' + '9' * 400 + '.0; return 0; }\n')
        run('--check', failure='Floating-point literal is invalid or out of range')
    elif case == 'growth':
        (work / 'cache').mkdir()
        # Exceed the initial token array many times and nest an include at its midpoint.
        (work / 'deep.hult').write_text('const VALUE = 42;\n')
        (work / 'outer.hult').write_text('u32 work(u32 x) {\n' + 'x = x + 1;\n' * 200 + 'return x; }\ninclude "deep.hult";\nu32 another(u32 x) {\n' + 'x = x + 1;\n' * 200 + 'return x; }\n')
        source.write_text('include "outer.hult";\ni64 main() { print(VALUE); return 0; }\n')
        opts = ('-Odev', '--header-cache', 'cache', '--header-cache-stats', '-o', 'sample.exe')
        cold, stderr = run(*opts)
        assert '0 hits, 2 misses, 2 writes' in stderr, stderr
        assert cold['header_tokens']['allocations'] > 10, cold
        _, stderr = run(*opts)
        assert '2 hits, 0 misses' in stderr, stderr
        assert subprocess.check_output([str(work / 'sample.exe')], cwd=work).strip() == b'42'
    else:
        raise AssertionError(case)
