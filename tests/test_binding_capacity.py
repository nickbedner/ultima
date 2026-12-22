"""Dynamic bindings, stable storage, growth and lexical restoration."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def globals_(count, qualifier='global', prefix='G'):
    return ''.join(f'{qualifier} u32 {prefix}{i} = {i};\n' for i in range(count))


def locals_(start, end, prefix='v'):
    return ''.join(f'u32 {prefix}{i} = {i};\n' for i in range(start, end))


def collision_names(count):
    names = []
    i = 0
    while len(names) < count:
        name = f'wrap_{i}'
        h = 14695981039346656037
        for b in name.encode('ascii'):
            h = ((h ^ b) * 1099511628211) & ((1 << 64) - 1)
        if h & 1023 == 1022:
            names.append(name)
        i += 1
    return names


with tempfile.TemporaryDirectory(prefix='ultima-bindings-') as directory:
    work = Path(directory)
    source = work / 'sample.ult'

    def invoke(text, expected=None, error=None, flags=()):
        source.write_text(text, encoding='utf-8')
        args = ['--check'] if expected is None else ['-o', 'sample.exe']
        p = subprocess.run([str(compiler), '-Odev', '--profile-compile=json', *flags, *args, str(source)],
                           cwd=work, capture_output=True, text=True)
        if error:
            assert p.returncode != 0 and error.lower() in (p.stdout + p.stderr).lower(), (p.stdout[-1500:], p.stderr[-3000:])
            return
        assert p.returncode == 0, (p.stdout[-1500:], p.stderr[-3000:])
        profile = next(json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
        assert all(a['live_bytes'] == 0 for a in profile['arenas'].values()), profile['arenas']
        if expected is not None:
            run = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
            assert run.returncode == 0 and run.stdout.strip() == expected, (run.stdout, run.stderr)
        return profile

    if case == 'globals':
        text = globals_(600) + globals_(600, 'const', 'C')
        text += '''u32 update(u32 G599) { G0 += G599; return G0 + G598 + C599; }
        i64 main() { print(update(7)); print(G599); print(G0); return 0; }'''
        invoke(text, '1204\n599\n7')
    elif case == 'locals':
        # Nested scopes exercise simultaneously live bindings.
        text = 'u32 f() {\n' + locals_(0, 180) + '{\n' + locals_(180, 360) + '{\n' + locals_(360, 540)
        text += 'v0 = v179 + v180 + v359 + v360 + v539; } v0 += v359; } return v0; }\ni64 main() { print(f()); return 0; }'
        invoke(text, '1976')
    elif case == 'recursive':
        text = 'u32 f(u32 n) {\n' + locals_(0, 180) + '{\n' + locals_(180, 360)
        text += 'if (n == 0) return v359; return f(n-1) + v0 + v180 + v359; } }\nconst VALUE = f(4);\ni64 main() { print(VALUE); print(f(4)); return 0; }'
        profile = invoke(text, '2515\n2515')
        assert profile['arenas']['semantic_frames']['rewinds'] == 5, profile
    elif case == 'shadow':
        # Grow with active shadows; restore the old lexical and global names.
        text = globals_(300) + 'u32 f(u32 G299) { u32 v0 = 10; u32 sum = 0; { u32 v0 = 20; u32 G299 = 30;\n'
        text += locals_(1, 180) + '{\n' + locals_(180, 360)
        text += 'sum += v0 + G299 + v359; } sum += v0 + G299; } sum += v0 + G299; return sum; }\ni64 main() { print(f(7)); print(G299); return 0; }'
        invoke(text, '476\n299')
    elif case == 'collision':
        names = collision_names(40)
        text = 'u32 f() { u32 sum = 0;\n' + ''.join(f'u32 {name} = {i};\n' for i,name in enumerate(names[:20]))
        text += locals_(0, 180) + '{\n' + locals_(180, 360)
        text += ''.join(f'u32 {name} = 1;\n' for name in names[20:])
        text += f'u32 {names[0]} = 42; sum += {names[0]} + {names[19]} + {names[39]}; }}\n'
        text += 'return sum + ' + ' + '.join(names[:20]) + '; }\nconst C = f();\ni64 main() { print(C); print(f()); return 0; }'
        invoke(text, '252\n252')
    elif case == 'prefix':
        (work / 'many.hult').write_text(globals_(600, 'const'), encoding='utf-8')
        (work / 'cache').mkdir()
        text = '''include "many.hult";
        @comptime if (G599 == 599) { const A = G300 + G299; }
        @comptime if (A == G599) { const B = 42; }
        i64 main() { print(B); print(G599); return 0; }'''
        for _ in range(2):
            invoke(text, '42\n599', flags=('--header-cache', str(work / 'cache')))
    elif case == 'duplicate':
        invoke(globals_(500) + 'global u32 G499 = 0; i64 main() { return 0; }', error='duplicate variable: G499')
        invoke('i64 main() {\n' + locals_(0, 180) + '{\n' + locals_(180, 360) + 'u32 v359 = 0; } return 0; }', error='duplicate variable: v359')
    elif case == 'expired':
        invoke('i64 main() {\n' + locals_(0, 180) + '{\n' + locals_(180, 360) + '} print(v359); return 0; }', error='v359')
        invoke(globals_(500, 'const') + 'u32 f() { return late; } const V = f(); const late = 1; i64 main() { return 0; }', error='late')
    elif case == 'large_check':
        invoke(globals_(4096, 'const') + 'i64 main() { print(G4095); return 0; }')
    elif case == 'aggregate':
        # Keep aggregate constants and mutable storage available through table growth.
        text = 'const u32[4] FIRST = {1,2,3,4};\n' + globals_(400)
        text += 'const u32[4] LAST = {5,6,7,8};\nu32 f(u32 i) { u32 sum = FIRST[i] + LAST[i];\n'
        text += locals_(0, 180) + '{\n' + locals_(180, 360)
        text += 'u32[4] a = {10,20,30,40}; { u32[4] a = {a[0]+1,a[1]+1,a[2]+1,a[3]+1}; sum += a[i]; } sum += a[i]; } return sum; }\ni64 main() { print(f(2)); print(FIRST[3]); print(LAST[3]); return 0; }'
        invoke(text, '71\n4\n8')
    else:
        raise AssertionError(case)
