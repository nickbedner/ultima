"""Immutable member indexes and cached field ordinals across the pipeline."""
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def structure(name, fields, extras=''):
    return f'struct {name} alias {name} {{ u32 ' + ', '.join(fields) + '; ' + extras + ' };\n'


def collision_names(count, mask):
    names = []
    i = 0
    while len(names) < count:
        name = f'collision_{i}'
        h = 14695981039346656037
        for byte in name.encode():
            h = ((h ^ byte) * 1099511628211) & ((1 << 64) - 1)
        if h & mask == mask - 1:
            names.append(name)
        i += 1
    return names


with tempfile.TemporaryDirectory(prefix='ultima-member-symbols-') as directory:
    work = Path(directory)
    source = work / 'sample.ult'

    def invoke(text, expected=None, error=None, flags=()):
        source.write_text(text, encoding='utf-8')
        mode = ['--check'] if expected is None else ['-o', 'sample.exe']
        p = subprocess.run([str(compiler), '-Odev', *flags, *mode, str(source)],
                           cwd=work, capture_output=True, text=True)
        if error is not None:
            assert p.returncode != 0 and error.lower() in (p.stdout + p.stderr).lower(), (p.stdout[-1500:], p.stderr)
        else:
            assert p.returncode == 0, (p.stdout[-1500:], p.stderr)
            if expected is not None:
                result = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
                assert result.returncode == 0 and result.stdout.strip() == expected, (result.stdout, result.stderr)
        return p

    if case == 'fields':
        fields = [f'field{i}' for i in range(64)]
        text = structure('Wide', fields) + 'struct Outer alias Outer { Wide a; Wide b; };\n'
        values = ','.join(map(str, range(64)))
        text += f'''u32 calc() {{ Wide a = {{{values}}}; Wide b = a;
          a.field63 = a.field0 + a.field31; b.field0 = a.field63; return b.field0 + b.field63; }}
          const R = calc();
          i64 main() {{ Wide w = {{{values}}}; Outer o = {{w,w}};
          Outer* p = &o; p->b.field63 = 42; print(p->b.field63); print(o.a.field63);
          print(R); print(calc()); print(offset(Wide,field63)); return 0; }}'''
        invoke(text, expected='42\n63\n94\n94\n252')
    elif case == 'collision':
        names = collision_names(32, 63)
        text = structure('Wide', names)
        text += 'i64 main() { Wide w = {' + ','.join(map(str, range(32))) + '};\n'
        text += '\n'.join(f'print(w.{n});' for n in reversed(names)) + 'return 0; }'
        invoke(text, expected='\n'.join(map(str, reversed(range(32)))))
    elif case == 'methods':
        text = 'callback u32 op(u32); u32 plus(u32 x) { return x+1; }\n'
        for i in range(10):
            text += f'struct T{i} alias T{i} {{ u32 value; op fn; u32 get() @expression {{ value + {i}; }} void set(u32 x) {{ value = x; }} }};\n'
        text += 'i64 main() { T0 a = {2,plus}; T9 b = {10,plus}; b.set(30); print(a.get()); print(b.get()); print(b.fn(41)); return 0; }'
        invoke(text, expected='2\n39\n42')
    elif case == 'constants':
        names = collision_names(16, 31)
        text = structure('T', ['value'], ' '.join(f'const {n} = {{{i}}};' for i,n in enumerate(names)))
        text += f'const T C = T.{names[15]}; i64 main() {{ T a = T.{names[3]}; print(a.value); print(C.value); return 0; }}'
        invoke(text, expected='3\n15')
    elif case == 'enums':
        names = [f'M{i}' for i in range(255)]
        text = 'enum State : u16 { ' + ','.join(names) + ', OTHER = 254 }\n'
        text += 'i64 main() { print(State.M0); print(State.M127); print(State.M254); print(State.OTHER); print(State.M254 == State.OTHER); return 0; }'
        invoke(text, expected='0\n127\n254\n254\ntrue')
    elif case == 'prefix':
        fields = [f'field{i}' for i in range(12)]
        header = structure('T', fields, ' '.join(f'const C{i} = {{' + ','.join([str(i)]*12) + '};' for i in range(12)) + ' ' + ' '.join(f'u32 method{i}() @expression {{ field11 + {i}; }}' for i in range(10)))
        header += 'enum E : u16 { ' + ','.join(f'M{i}' for i in range(20)) + ' };\n'
        (work / 'types.hult').write_text(header, encoding='utf-8')
        (work / 'cache').mkdir()
        text = '''include "types.hult";
          const T C = T.C11;
          @comptime if (C.field11 == 11) { const X = 42; }
          @comptime if (E.M19 == (E)19) { const Y = X; }
          i64 main() { T a = T.C10; a.field11 = (u32)Y; print(a.field11); print(C.field11); print(a.method9()); return 0; }'''
        for _ in range(2):
            invoke(text, expected='42\n11\n51', flags=('--header-cache', str(work/'cache')))
    elif case == 'union':
        fields = [f'field{i}' for i in range(12)]
        text = 'union U alias U { u32 ' + ','.join(fields) + '; };\n'
        text += 'i64 main() { U u = {7}; u.field11 = 42; print(u.field0); print(u.field11); print(offset(U,field11)); return 0; }'
        invoke(text, expected='42\n42\n0')
    elif case == 'unknowns':
        fields = [f'field{i}' for i in range(12)]
        text = structure('T', fields, ' '.join(f'u32 m{i}() @expression {{ {i}; }}' for i in range(10)))
        init = 'T a = {' + ','.join(['0']*12) + '};'
        invoke(text + f'i64 main() {{ {init} print(a.missing); return 0; }}', error='unknown struct field')
        invoke(text + f'i64 main() {{ {init} a.missing(); return 0; }}', error='unknown struct method')
        invoke('enum E : u8 {' + ','.join(f'M{i}' for i in range(16)) + '} i64 main() { print(E.Missing); return 0; }', error='unknown enum member')
    elif case == 'duplicates':
        fields = [f'field{i}' for i in range(12)]
        invoke(structure('T', fields + ['field10']) + 'i64 main() { return 0; }', error='Duplicate struct field name')
        invoke('enum E : u8 {' + ','.join(f'M{i}' for i in range(16)) + ',M14} i64 main() { return 0; }', error='Duplicate enum member')
        text = structure('T', ['value'], ' '.join(f'const C{i} = {{{i}}};' for i in range(12)) + ' const C10 = {1};')
        invoke(text + 'i64 main() { return 0; }', error='duplicate struct member')
    else:
        raise AssertionError(case)
