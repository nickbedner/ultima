"""Exercise shared semantic name indexes without assuming pointer identity."""
from pathlib import Path
import json
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def functions(n):
    return ''.join(f'u32 func{i}() {{ return {i}; }}\n' for i in range(n))


def globals_(n):
    return ''.join(f'const G{i} = (u32){i};\n' for i in range(n))


def types(n):
    return ''.join(f'struct Tag{i} alias Alias{i} {{ u32 value; }};\n'
                   f'enum E{i} : u8 {{ ZERO, ONE }}\n'
                   f'callback u32 CB{i}(u32);\n' for i in range(n))


def colliding_names(n):
    result = []
    i = 0
    while len(result) < n:
        name = f'collision_{i}'
        h = 14695981039346656037
        for b in name.encode('ascii'):
            h = ((h ^ b) * 1099511628211) & ((1 << 64) - 1)
        if h & 255 == 0:
            result.append(name)
        i += 1
    return result


with tempfile.TemporaryDirectory(prefix='ultima-symbols-') as directory:
    work = Path(directory)
    source = work / 'sample.ult'

    def invoke(text, *flags, error=None, expected=None):
        source.write_text(text, encoding='utf-8')
        p = subprocess.run([str(compiler), '-Odev', *flags, str(source)], cwd=work,
                           capture_output=True, text=True)
        if error is not None:
            assert p.returncode != 0 and error.lower() in (p.stdout + p.stderr).lower(), (p.stdout[-1200:], p.stderr)
        else:
            assert p.returncode == 0, (p.stdout[-1200:], p.stderr)
            if expected is not None:
                result = subprocess.run([str(work / 'sample.exe')], cwd=work,
                                        capture_output=True, text=True)
                assert result.returncode == 0 and result.stdout.strip() == expected, (result.stdout, result.stderr)
        return p

    if case == 'functions':
        invoke(functions(110) + 'u32 fwd(u32 x);\n'
               'u32 use() { return fwd(func109()); }\n'
               'u32 fwd(u32 x) { return x + 1; }\n'
               'u32 fwd(u32 x);\nconst V = use();\n'
               'i64 main() { print(V + use()); return 0; }\n', '-o', 'sample.exe', expected='220')
    elif case == 'globals':
        invoke(globals_(200) + 'u32 read() { return G199; }\n'
               'u32 f(u32 G199) { { u32 G199 = 4; G199 += 1; } return G199 + read(); }\n'
               'const V = f(7);\n'
               'i64 main() { u32 G199 = 1; print(V + f(G199)); return 0; }\n', '-o', 'sample.exe', expected='406')
    elif case == 'types':
        invoke(types(24) + 'u32 bump(u32 n) { return n + 1; }\n'
               'i64 main() { Alias23 a = {20}; struct Tag0 b = {20}; E23 e = E23.ONE; '
               'CB23 cb = bump; print(cb(a.value + b.value + (u32)e)); return 0; }\n', '-o', 'sample.exe', expected='42')
    elif case == 'collision':
        names = colliding_names(96)
        text = ''.join(f'u32 {name}() {{ return {i}; }}\n' for i, name in enumerate(names))
        text += 'u32 result() { u32 sum = 0;\n' + ''.join(f'sum += {name}();\n' for name in reversed(names)) + 'return sum; }\n'
        text += 'const V = result();\ni64 main() { print(V); return 0; }\n'
        invoke(text, '-o', 'sample.exe', expected=str(sum(range(len(names)))))
    elif case == 'prefix':
        text = functions(12) + globals_(12) + types(12)
        text += '@comptime if (func11() == G11) { const SELECTED = G10; } else { const SELECTED = 0; }\n'
        text += '@comptime if (SELECTED == 10) { const FINAL = func11() + SELECTED; } else { const FINAL = 0; }\n'
        invoke(text + 'i64 main() { print(FINAL); return 0; }\n', '-o', 'sample.exe', expected='21')
    elif case == 'hidden':
        invoke(globals_(16) + 'u32 child() { return caller_local; }\n'
               'u32 parent() { u32 caller_local = 42; return child(); }\n'
               'const V = parent();\ni64 main() { return 0; }\n', '--check', error='caller_local')
    elif case == 'duplicates':
        invoke(functions(20) + 'u32 func19() { return 99; }\ni64 main() { return 0; }', '--check', error='duplicate function: func19')
        invoke(globals_(20) + 'const G19 = 99;\ni64 main() { return 0; }', '--check', error='duplicate variable: G19')
        invoke(types(20) + 'struct Other alias Alias19 { u32 value; };\ni64 main() { return 0; }', '--check', error='duplicate struct alias: Alias19')
    elif case == 'order':
        invoke(globals_(20) + 'const FIRST = LATER;\nconst LATER = 42;\ni64 main() { return 0; }', '--check', error='LATER')
        # No names may escape a branch or the function scope, even when the
        # global index has already been built.
        invoke(globals_(20) + 'i64 main() { { u32 gone = 1; } print(gone); return 0; }', '--check', error='gone')
    elif case == 'header':
        (work / 'names.hult').write_text(functions(20) + globals_(20) + types(12), encoding='utf-8')
        (work / 'cache').mkdir()
        text = 'include "names.hult";\ni64 main() { Alias11 a = {func19()}; print(a.value + G19); return 0; }'
        for _ in range(2):
            invoke(text, '--header-cache', 'cache', '-o', 'sample.exe', expected='38')
    elif case == 'small':
        p = invoke('i64 main() { return 0; }', '--check', '--profile-compile=json')
        profile = next(json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
        assert profile['arenas']['semantic_nodes']['allocations'] == 0, profile
    else:
        raise AssertionError(case)
