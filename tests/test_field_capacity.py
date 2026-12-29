"""Dynamic field/constant lists, aggregate initialization and native layouts."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def fields(count):
    return ','.join(f'field{i}' for i in range(count))


def structure(count, name='Wide', extras=''):
    return f'struct {name} alias {name} {{ u32 {fields(count)}; {extras} }};\n'


def literal(count, start=0):
    return '{' + ','.join(map(str, range(start, start + count))) + '}'


with tempfile.TemporaryDirectory(prefix='ultima-fields-') as directory:
    work = Path(directory)
    source = work / 'main.ult'

    def invoke(text, expected=None, error=None, flags=(), level='-Odev'):
        source.write_text(text, encoding='utf-8')
        mode = ['--check'] if expected is None else ['-o', 'sample.exe']
        p = subprocess.run([str(compiler), level, '--no-token-dump', '--profile-compile=json', *flags, *mode, str(source)],
                           cwd=work, capture_output=True, text=True)
        if error is not None:
            assert p.returncode != 0 and error.lower() in (p.stderr + p.stdout).lower(), (p.stdout[-1000:], p.stderr[-3000:])
            return
        assert p.returncode == 0, (p.stdout[-1000:], p.stderr[-3000:])
        profile = next(json.loads(line) for line in p.stderr.splitlines()
                       if line.startswith('{"version":1,"kind":"compile_profile"'))
        assert all(a['live_bytes'] == 0 for a in profile['arenas'].values()), profile['arenas']
        if expected is not None:
            run = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
            assert run.returncode == 0 and run.stdout.strip() == expected, (run.stdout, run.stderr)
        return profile

    if case == 'native':
        n = 512
        text = structure(n) + f'global Wide stored = {literal(n)};\n'
        text += f'''i64 main() {{ Wide a = stored; Wide* p = &a;
          p->field511 = 42; print(a.field511); print(stored.field511);
          print(offset(Wide,field511)); print(size(Wide)); return 0; }}'''
        for level in ('-O0', '-Odev', '-O2'):
            invoke(text, '42\n511\n2044\n2048', level=level)
    elif case == 'nested':
        # Both layouts are wide; the parent scratch buffer survives recursive layout creation.
        text = f'struct Outer alias Outer {{ Wide child; u32 {fields(100)}; }};\n' + structure(128)
        init = '{' + literal(128) + ',' + ','.join(map(str, range(100))) + '}'
        text += f'global Outer data = {init};\nOuter copy(Outer value) {{ return value; }}\n'
        text += 'i64 main() { Outer a = copy(data); a.child.field127 = 42; print(a.child.field127); print(a.field99); print(offset(Outer,field99)); print(size(Outer)); return 0; }'
        invoke(text, '42\n99\n908\n912')
    elif case == 'comptime':
        n = 300
        text = structure(n) + f'''Wide make() {{ Wide a = {literal(n)}; a.field299 = 42; return a; }}
          const W = make(); const LAST = W.field299;
          global Wide stored = W;
          i64 main() {{ Wide a = make(); print(LAST); print(a.field299); print(stored.field298); return 0; }}'''
        invoke(text, '42\n42\n298')
    elif case == 'constants':
        text = 'struct Config alias Config { u32 value; ' + ''.join(f'const C{i} = {{{i}}};' for i in range(1024)) + '};\n'
        text += 'const Config W = Config.C1023; i64 main() { Config a = Config.C511; print(a.value); print(W.value); return 0; }'
        invoke(text, '511\n1023')
    elif case == 'union':
        text = 'union U alias U { u8 first; u32 ' + fields(300) + '; u64 last; u8[17] bytes; };\n'
        text += 'i64 main() { U u = {0}; u.field299 = 42; print(u.field0); print(offset(U,field299)); print(size(U)); print(alignment(U)); u.bytes[16] = 19; print(u.bytes[16]); return 0; }'
        invoke(text, '42\n0\n24\n8\n19')
    elif case == 'prefix':
        text = structure(100, extras=''.join(f'const C{i} = {literal(100,i)};' for i in range(70)))
        (work / 'wide.hult').write_text(text, encoding='utf-8')
        (work / 'cache').mkdir()
        text = '''include "wide.hult";
          const Wide W = Wide.C69;
          @comptime if (W.field99 == 168) { const X = 42; } else { const X = 0; }
          i64 main() { Wide a = Wide.C68; print(a.field99); print(W.field99); print(X); return 0; }'''
        for _ in range(2):
            invoke(text, '167\n168\n42', flags=('--header-cache', str(work / 'cache')))
    elif case == 'large_fields':
        # Check beyond 16-bit one-based ordinals without asking LLVM to emit a huge function.
        n = 66000
        text = structure(n) + 'void set(Wide* p) { p->field65999 = p->field65535; }\ni64 main() { return 0; }'
        invoke(text)
        invoke(structure(n, extras='u32 field65535;') + 'i64 main() { return 0; }', error='Duplicate struct field name')
    elif case == 'large_constants':
        n = 66000
        text = 'struct Config alias Config { u32 value; ' + ''.join(f'const C{i} = {{{i}}};' for i in range(n)) + '};\n'
        text += 'const Config W = Config.C65999; @comptime if (W.value == 65999) { const OK = 42; } else { const OK = missing; }\ni64 main() { return 0; }'
        invoke(text)
    elif case == 'invalid':
        text = structure(100)
        invoke(text + f'i64 main() {{ Wide a = {literal(99)}; return 0; }}', error='struct initializer field count mismatch')
        invoke(text + f'i64 main() {{ Wide a = {literal(101)}; return 0; }}', error='struct initializer field count mismatch')
        invoke(text + f'i64 main() {{ Wide a = {literal(100)}; print(a.field100); return 0; }}', error='unknown struct field')
        extras = ''.join(f'const C{i} = {{{i}}};' for i in range(100))
        invoke('struct Config alias Config { u32 value; ' + extras + 'const C99 = {1}; }; i64 main() { return 0; }', error='duplicate struct member')
        invoke('struct Config alias Config { u32 value; ' + extras + 'const value = {1}; }; i64 main() { return 0; }', error='duplicate struct member')
        invoke('i64 main() { simd u32[4] v = ' + literal(100) + '; return 0; }', error='initializer')
    else:
        raise AssertionError(case)
