"""Large lexical blocks, exact-sized arrays, and existing execution semantics."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]

with tempfile.TemporaryDirectory(prefix='ultima-blocks-') as directory:
    work = Path(directory)
    source = work / 'main.ult'

    def invoke(text, expected=None, error=None, flags=(), level='-Odev'):
        source.write_text(text, encoding='utf-8')
        args = ['--check'] if expected is None else ['-o', 'sample.exe']
        p = subprocess.run([str(compiler), level, '--no-token-dump', '--profile-compile=json', *flags, *args, str(source)],
                           cwd=work, capture_output=True, text=True)
        if error is not None:
            assert p.returncode != 0 and error in p.stderr, (p.stdout[-1000:], p.stderr[-3000:])
            return
        assert p.returncode == 0, (p.stdout[-1000:], p.stderr[-3000:])
        profile = next(json.loads(line) for line in p.stderr.splitlines()
                       if line.startswith('{"version":1,"kind":"compile_profile"'))
        assert all(a['live_bytes'] == 0 for a in profile['arenas'].values()), profile['arenas']
        if expected is not None:
            run = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
            assert run.returncode == 0 and run.stdout.strip() == expected, (run.stdout, run.stderr)
        return profile

    def adds(count, name='x'):
        return (f'{name} += 1;\n') * count

    if case == 'native':
        text = 'u32 compute(u32 x) {\n' + adds(1024) + 'return x; }\ni64 main() { print(compute(7)); return 0; }'
        for level in ('-O0', '-Odev', '-O2'):
            invoke(text, '1031', level=level)
    elif case == 'expression':
        text = 'u32 compute(u32 x) @expression {\n' + adds(600) + 'x + 42; }\nconst V = compute(0);\ni64 main() { print(V); print(compute(1)); return 0; }'
        invoke(text, '642\n643')
    elif case == 'nested':
        text = 'u32 compute() { u32 x = 0; for (u32 i = 0; i < 4; i++) {\n' + adds(300)
        text += 'if (i == 1) continue; { u32 x = 42;\n' + adds(500) + 'if (x != 542) return 0; }\n'
        text += adds(400) + 'if (i == 2) break; }\n' + adds(300) + 'return x; }\nconst V = compute();\ni64 main() { print(V); print(compute()); return 0; }'
        invoke(text, '2000\n2000')
    elif case == 'prefix':
        (work / 'large.hult').write_text('u32 compute() { u32 x = 0;\n' + adds(900) + 'return x; }\n', encoding='utf-8')
        (work / 'cache').mkdir()
        text = 'include "large.hult";\n@comptime if (compute() == 900) { const VALUE = 42; } else { const VALUE = 0; }\ni64 main() { print(VALUE); print(compute()); return 0; }'
        for _ in range(2):
            invoke(text, '42\n900', flags=('--header-cache', str(work / 'cache')))
    elif case == 'large_check':
        # Cross the old 16-bit ordinal boundary, and confirm exact-sized array storage.
        profile = invoke('void large(u32 x) {\n' + adds(66000) + '}\ni64 main() { return 0; }')
        assert profile['arenas']['parser_arrays']['requested_bytes'] >= 66000 * 8, profile
        assert profile['arenas']['parser_builders']['rewinds'] >= 2, profile
    elif case == 'late_error':
        invoke('i64 main() { u32 x = 0;\n' + adds(800) + 'missing = 42; return 0; }', error='missing')
        invoke('i64 main() { u32 x = 0;\n' + adds(800), error="Expected '}' before end of file")
    elif case == 'missing_return':
        invoke('u32 compute(u32 x) {\n' + adds(800) + '}\ni64 main() { return 0; }', error='missing return in function: compute')
    elif case == 'budget':
        text = 'u32 compute() { u32 x = 0; for (u32 i = 0; i < 1000; i++) {\n' + adds(600) + '} return x; }\nconst VALUE = compute();\ni64 main() { return 0; }'
        invoke(text, error='comptime evaluation step limit exceeded')
    else:
        raise AssertionError(case)
