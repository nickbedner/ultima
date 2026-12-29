"""Dynamic enum member arrays, ordinal indexes and integer semantics."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def members(count):
    return ','.join(f'M{i}' for i in range(count))


def enum(count, underlying='u32', name='E'):
    return f'enum {name} : {underlying} {{ {members(count)}, }};\n'


with tempfile.TemporaryDirectory(prefix='ultima-enums-') as directory:
    work = Path(directory)
    source = work / 'main.ult'

    def invoke(text, expected=None, error=None, flags=(), level='-Odev', mode=None):
        source.write_text(text, encoding='utf-8')
        if mode is None:
            mode = ['--check'] if expected is None else ['-o', 'sample.exe']
        p = subprocess.run([str(compiler), level, '--no-token-dump', '--profile-compile=json', *flags, *mode, str(source)],
                           cwd=work, capture_output=True, text=True)
        if error is not None:
            assert p.returncode != 0 and error.lower() in (p.stdout + p.stderr).lower(), (p.stdout[-1000:], p.stderr[-3000:])
            return
        assert p.returncode == 0, (p.stdout[-1000:], p.stderr[-3000:])
        profile = next(json.loads(line) for line in p.stderr.splitlines()
                       if line.startswith('{"version":1,"kind":"compile_profile"'))
        assert all(a['live_bytes'] == 0 for a in profile['arenas'].values()), profile['arenas']
        if expected is not None:
            p = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
            assert p.returncode == 0 and p.stdout.strip() == expected, (p.stdout, p.stderr)
        return profile

    if case == 'native':
        text = enum(1024, 'u16') + '''
          struct Record alias Record { E value; u16 other; };
          E get() { return E.M1023; }
          global E current = E.M256;
          const LAST = get();
          i64 main() { Record r = {LAST, 42}; E[2] a = {E.M511, E.M512};
            print(r.value); print(current); print(a[0]); print(a[1]);
            print(size(E)); print(alignment(E)); print(size(Record)); return 0; }'''
        for level in ('-O0', '-Odev', '-O2'):
            invoke(text, '1023\n256\n511\n512\n2\n2\n4', level=level)
    elif case == 'signed':
        text = 'enum E : i16 { M0 = -300,' + ','.join(f'M{i}' for i in range(1,601)) + ', RESET = -1, ZERO, ONE };'
        text += '''i64 main() { print(E.M0); print(E.M299); print(E.M300); print(E.M600);
          print(E.RESET); print(E.ZERO); print(E.ONE); return 0; }'''
        invoke(text, '-300\n-1\n0\n300\n-1\n0\n1')
    elif case == 'aliases':
        # Member count is independent of the cardinality of the underlying type.
        text = 'enum E : u8 { ' + ','.join(f'M{i} = {i % 256}' for i in range(1025)) + ', LAST };'
        text += '''i64 main() { print(E.M255); print(E.M511); print(E.M1024); print(E.LAST);
          if (E.M0 == E.M1024) print(42); print(size(E)); return 0; }'''
        invoke(text, '255\n255\n0\n1\n42\n1')
    elif case == 'large_native':
        # Cross the old 16-bit one-based ordinal boundary in native code and comptime.
        text = enum(66000) + '''
          const LAST = E.M65999;
          @comptime if ((u32)LAST == 65999) { const VALID = 42; } else { const VALID = missing; }
          E select_value(bool high) { if (high) return E.M65536; return E.M65535; }
          i64 main() { print(LAST); print(select_value(true)); print(select_value(false)); print(VALID); return 0; }'''
        invoke(text, '65999\n65536\n65535\n42')
    elif case == 'duplicate':
        invoke('enum E : u32 {' + members(66000) + ', M65535 = 1}; i64 main() { return 0; }', error='Duplicate enum member')
        invoke('enum E : u32 { M0, M0 }; i64 main() { return 0; }', error='Duplicate enum member')
        invoke(enum(1024) + 'i64 main() { print(E.M1024); return 0; }', error='unknown enum member')
    elif case == 'collision':
        def hash_name(name):
            h = 14695981039346656037
            for b in name.encode('ascii'):
                h = ((h ^ b) * 1099511628211) & ((1 << 64) - 1)
            return h
        # All 40 names collide at the final 128-slot table's last slot.
        names = [f'COLLIDE{i}' for i in range(20000) if hash_name(f'COLLIDE{i}') % 128 == 127][:40]
        assert len(names) == 40
        text = 'enum E : u16 { ' + ','.join(names) + ' };'
        invoke(text + f'i64 main() {{ print(E.{names[0]}); print(E.{names[31]}); print(E.{names[-1]}); return 0; }}', '0\n31\n39')
        invoke('enum E : u16 { ' + ','.join(names + [names[17]]) + ' };', error='Duplicate enum member')
    elif case == 'overflow':
        invoke(enum(257, 'u8'), error='Implicit enum member value exceeds underlying type')
        pre = 'enum E : i16 { ' + members(1024)
        invoke(pre + ', MAX = 32767, OVER };', error='Implicit enum member value exceeds underlying type')
        invoke(pre + ', OVER = 32768 };', error='Enum member value does not fit underlying type')
        invoke(pre + ', UNDER = -32769 };', error='Enum member value does not fit underlying type')
        pre = 'enum E : u64 { ' + members(1024)
        invoke(pre + ', MAX = 18446744073709551615, OVER };', error='Implicit enum member value exceeds underlying type')
        invoke(pre + ', MAX = 18446744073709551615, RESET = 0, NEXT }; i64 main() { print(E.NEXT); return 0; }', '1')
    elif case == 'prefix':
        (work / 'many.hult').write_text(enum(1024), encoding='utf-8')
        (work / 'cache').mkdir()
        text = '''include "many.hult";
          @comptime if ((u32)E.M1023 == 1023) { const V = E.M999; } else { const V = missing; }
          i64 main() { print(V); print(E.M256); return 0; }'''
        for _ in range(2):
            invoke(text, '999\n256', flags=('--header-cache', str(work / 'cache')))
    elif case == 'separate':
        (work / 'many.hult').write_text(enum(1024, 'u16') + 'E get(E value);\n', encoding='utf-8')
        invoke('include "many.hult"; E get(E value) { if (value == E.M1023) return E.M999; return E.M0; }',
               mode=['-c', '-o', 'library.obj'])
        invoke('include "many.hult"; i64 main() { print(get(E.M1023)); return 0; }', '999', flags=('--link', 'library.obj'))
    else:
        raise AssertionError(case)
