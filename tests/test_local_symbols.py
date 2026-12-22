"""Lexical indexes: shadowing, deletion, frame isolation, and dynamic capacity."""
from pathlib import Path
import json
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def locals_(count, prefix='v'):
    return ''.join(f'u32 {prefix}{i} = {i};\n' for i in range(count))


def colliding_names(count):
    result = []
    i = 0
    while len(result) < count:
        name = f'wrap_{i}'
        h = 14695981039346656037
        for b in name.encode('ascii'):
            h = ((h ^ b) * 1099511628211) & ((1 << 64) - 1)
        if h & 511 == 510:
            result.append(name)
        i += 1
    return result


with tempfile.TemporaryDirectory(prefix='ultima-local-symbols-') as directory:
    work = Path(directory)
    source = work / 'sample.ult'

    def invoke(text, error=None, expected=None):
        source.write_text(text, encoding='utf-8')
        flags = ['--check'] if expected is None else ['-o', 'sample.exe']
        p = subprocess.run([str(compiler), '-Odev', '--profile-compile=json', *flags, str(source)], cwd=work,
                           capture_output=True, text=True)
        if error is not None:
            assert p.returncode != 0 and error.lower() in (p.stdout + p.stderr).lower(), (p.stdout[-1200:], p.stderr)
        else:
            assert p.returncode == 0, (p.stdout[-1200:], p.stderr)
            if expected is not None:
                result = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
                assert result.returncode == 0 and result.stdout.strip() == expected, (result.stdout, result.stderr)
        return p

    if case == 'shadow':
        text = 'const u32 v0 = 99;\nu32 f() {\n' + locals_(20)
        text += '''u32 sum = v0;
{ u32 v0 = 10; sum += v0; { u32 v0 = 20; sum += v0; } sum += v0; }
sum += v0 + v19; return sum; }
const C = f();
i64 main() { print(C); print(f()); print(v0); return 0; }
'''
        invoke(text, expected='59\n59\n99')
    elif case == 'collision':
        names = colliding_names(40)
        # A probe cluster wraps around the end of the table. Removing a shadow
        # restores the previous entry; removing another key must not break the cluster.
        text = 'u32 f() { u32 sum = 0;\n'
        text += ''.join(f'u32 {n} = {i};\n' for i, n in enumerate(names[:16]))
        for j in range(3):
            text += '{\n' + ''.join(f'u32 {n} = 1;\n' for n in names[16+j*8:24+j*8])
            text += f'u32 {names[0]} = 42; sum += {names[0]} + {names[15]} + {names[16+j*8]}; }}\n'
        text += 'return sum + ' + ' + '.join(names[:16]) + '; }\nconst C = f();\ni64 main() { print(C); print(f()); return 0; }'
        invoke(text, expected='294\n294')
    elif case == 'churn':
        # Over 512 distinct names in sibling scopes, but few simultaneously live.
        text = 'u32 f() { u32 sum = 0;\n' + locals_(8)
        for i in range(90):
            text += '{\n' + locals_(8, f's{i}_') + f'sum += s{i}_7 + v7; }}\n'
        text += 'return sum; }\nconst C = f();\ni64 main() { print(C); print(f()); return 0; }'
        invoke(text, expected='1260\n1260')
    elif case == 'threshold':
        text = 'u32 f() { u32 sum = 0;\n' + locals_(3)
        text += '''for (u32 i = 0; i < 50; i++) {
  { u32 v0 = i; u32 a = 1; u32 b = 2; u32 c = 3; u32 d = 4;
    if (i == 5) continue;
    if (i == 10) break;
    sum += v0 + a + b + c + d;
  }
  sum += v0 + v2;
}
return sum + v1; }
const C = f();
i64 main() { print(C); print(f()); return 0; }
'''
        invoke(text, expected='149\n149')
    elif case == 'aggregate':
        text = 'u32 f() {\n' + locals_(12)
        text += '''u32[2] a = {10,20};
{ u32[2] a = {a[0] + 1,a[1] + 1}; v0 += a[0] + a[1]; }
return v0 + a[0] + a[1] + v11; }
const C = f();
i64 main() { print(C); print(f()); return 0; }
'''
        invoke(text, expected='73\n73')
    elif case == 'isolation':
        text = 'const u32 v0 = 100;\nu32 leaf(u32 n) {\n' + locals_(16, 'p')
        text += 'return v0 + p15 + n; }\nu32 parent(u32 n) {\n' + locals_(16)
        text += 'if (n == 0) return leaf(v0); return parent(n-1) + v15; }\nconst C = parent(20);\ni64 main() { print(C); print(parent(20)); return 0; }'
        invoke(text, expected='415\n415')
    elif case == 'duplicates':
        invoke('i64 main() {\n' + locals_(16) + 'u32 v0 = 0; return 0; }', error='duplicate variable: v0')
        invoke('i64 main() {\n' + locals_(16) + '{ u32 v0 = 10; u32 v0 = 20; } return 0; }', error='duplicate variable: v0')
    elif case == 'expired':
        invoke('i64 main() {\n' + locals_(12) + '{ u32 gone = 1; } print(gone); return 0; }', error='gone')
        invoke('u32 f() {\n' + locals_(12) + 'return v0; }\ni64 main() { print(v0); return 0; }', error='v0')
    elif case == 'limit':
        # Exercise bindings in a nested scope.
        text = 'i64 main() {\n' + locals_(254) + '{ u32 extra = 1; u32 last = 42; print(last); } return 0; }'
        invoke(text, expected='42')
        invoke(text.replace('print(last);', 'u32 extra_binding = 1; print(last + extra_binding);'), expected='43')
    elif case == 'small':
        p = invoke('i64 main() { u32 a = 0; u32 b = a; return (i64)b; }')
        profile = next(json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
        assert profile['arenas']['semantic_nodes']['allocations'] == 0, profile
    else:
        raise AssertionError(case)
