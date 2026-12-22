"""Dynamic nominal IDs, parser type-name indexing and native representation."""
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def enums(n, underlying='u32'):
    return ''.join(f'enum E{i} : {underlying} {{ ZERO, VALUE = {i % 100} }};\n' for i in range(n))


def callbacks(n):
    return ''.join(f'callback u32 C{i}(u32);\n' for i in range(n))


with tempfile.TemporaryDirectory(prefix='ultima-nominal-') as directory:
    work = Path(directory)
    source = work / 'main.ult'

    def invoke(text, expected=None, error=None, flags=(), mode=None, level='-Odev'):
        source.write_text(text, encoding='utf-8')
        if mode is None:
            mode = ['--check'] if expected is None else ['-o', 'sample.exe']
        p = subprocess.run([str(compiler), level, '--no-token-dump', *flags, *mode, str(source)],
                           cwd=work, capture_output=True, text=True)
        if error is not None:
            assert p.returncode != 0 and error.lower() in (p.stdout + p.stderr).lower(), (p.stdout[-1000:], p.stderr[-3000:])
            return
        assert p.returncode == 0, (p.stdout[-1000:], p.stderr[-3000:])
        if expected is not None:
            p = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
            assert p.returncode == 0 and p.stdout.strip() == expected, (p.stdout, p.stderr)

    if case == 'enums':
        text = enums(1024, 'u16') + '''
          E1023 get(E1023 v) { return v; }
          const LAST = get(E1023.VALUE);
          struct R alias R { E0 first; E128 middle; E1023 last; }
          global E1023 saved = E1023.VALUE;
          i64 main() { R r = {E0.ZERO, E128.VALUE, LAST};
            E1023[2] array = {saved, r.last}; print(r.middle); print(array[1]);
            print(size(E1023)); print(size(R)); return 0; }'''
        for level in ('-O0', '-Odev', '-O2'):
            invoke(text, '28\n23\n2\n6', level=level)
    elif case == 'callbacks':
        text = callbacks(1024) + '''
          u32 add(u32 v) { return v + 1; }
          C1023 get() { return add; }
          callback C1023 Factory();
          struct R alias R { C128 middle; C1023 last; }
          i64 main() { C0 first = add; C1023 f = get(); Factory factory = get;
            R r = {add, f}; C1023 g = factory(); print(first(10)); print(r.middle(20));
            print(r.last(30)); print(g(41)); return 0; }'''
        for level in ('-O0', '-Odev', '-O2'):
            invoke(text, '11\n21\n31\n42', level=level)
    elif case == 'mixed':
        text = enums(300) + callbacks(300) + '''
          global u32 counter = 0;
          u32 add(u32 v) { return v + 1; }
          i64 main() { E128 a = E128.VALUE; E129 b = E129.VALUE;
            C299 f = add; vector u32[4] v = {1,2,3,4};
            atomic_store(&counter, f((u32)a), memory_order.RELEASE);
            print(atomic_load(&counter, memory_order.ACQUIRE)); print(b);
            print(size(cpu_feature)); print(reduce_add(v)); return 0; }'''
        invoke(text, '29\n29\n1\n10')
    elif case == 'underlying':
        text = enums(300) + ''.join(f'enum T{i} : {t} {{ VALUE = {v} }};\n' for i,(t,v) in enumerate([('i8',-1),('i16',-2),('i32',-3),('i64',-4),('u8',255),('u16',65535),('u32',4294967295),('u64',18446744073709551615)]))
        text += 'i64 main() {' + ''.join(f'print(T{i}.VALUE); print(size(T{i}));' for i in range(8)) + 'return 0;}'
        invoke(text, '-1\n1\n-2\n2\n-3\n4\n-4\n8\n255\n1\n65535\n2\n4294967295\n4\n18446744073709551615\n8')
    elif case == 'nominal':
        invoke(enums(300) + 'i64 main() { E299 a = E298.VALUE; return 0; }', error='enum')
        invoke(callbacks(300) + 'u32 id(u32 x) { return x; } i64 main() { C298 a = id; C299 b = a; return 0; }', error='incompatible callback types')
        invoke(callbacks(300) + 'i64 main() { C299 f = null; print(f(1,2)); return 0; }', error='wrong number of arguments')
    elif case == 'duplicate':
        base = enums(300) + callbacks(300)
        for decl in ('enum E129 : u32 { X };', 'callback u32 C129(u32);', 'enum C129 : u32 { X };', 'callback u32 E129(u32);', 'enum memory_order : u32 { X };', 'callback u32 cpu_feature(u32);'):
            invoke(base + decl, error='Duplicate or reserved')
    elif case == 'collision':
        def hash_name(name):
            h = 14695981039346656037
            for b in name.encode('ascii'):
                h = ((h ^ b) * 1099511628211) & ((1 << 64) - 1)
            return h
        names = [f'Collision{i}' for i in range(20000) if hash_name(f'Collision{i}') % 128 == 127][:48]
        assert len(names) == 48
        text = ''.join(f'enum {name} : u32 {{ VALUE = {i} }};\n' if i % 2 == 0 else f'callback u32 {name}(u32);\n' for i, name in enumerate(names))
        invoke(text + f'u32 id(u32 x) {{ return x; }} i64 main() {{ {names[-1]} f = id; print(f((u32){names[-2]}.VALUE)); return 0; }}', '46')
        invoke(text + f'callback u32 {names[24]}(u32);', error='Duplicate or reserved')
    elif case == 'prefix':
        (work / 'types.hult').write_text(enums(300) + callbacks(300), encoding='utf-8')
        (work / 'cache').mkdir()
        text = '''include "types.hult";
          @comptime if ((u32)E299.VALUE == 99) { enum Active : u32 { V = 42 }; }
          else { enum Inactive : u32 { V = 0 }; }
          callback u32 Later(u32);
          u32 inc(u32 x) { return x+1; }
          i64 main() { C299 f = inc; Later g = inc; print(f(41)); print(g(9)); print(Active.V); return 0; }'''
        for _ in range(2):
            invoke(text, '42\n10\n42', flags=('--header-cache', str(work / 'cache')))
    elif case == 'separate':
        (work / 'types.hult').write_text(enums(300) + callbacks(300) + 'E299 get(E299 v); C299 factory();\n', encoding='utf-8')
        invoke('include "types.hult"; u32 inc(u32 x) { return x+1; } E299 get(E299 v) { return v; } C299 factory() { return inc; }', mode=['-c','-o','library.obj'])
        # Local type IDs differ between translation units, but the native ABI does not.
        invoke('enum Extra : u8 { X }; callback void ExtraCB(); include "types.hult"; i64 main() { C299 f = factory(); print(f(41)); print(get(E299.VALUE)); return 0; }', '42\n99', flags=('--link','library.obj'))
    elif case == 'large_check':
        invoke(enums(66000) + callbacks(66000) + '''
          u32 id(u32 x) { return x; }
          i64 main() { C65999 f = id; E65999 v = E65999.VALUE; print(f((u32)v)); return 0; }''')
    else:
        raise AssertionError(case)
