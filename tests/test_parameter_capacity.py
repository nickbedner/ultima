"""Large ordinary, method, callback, native ABI and compile-time signatures."""
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def params(n, typ='u32', names=True):
    return ', '.join(f'{typ} a{i}' if names else typ for i in range(n))


def args(n):
    return ', '.join(str(i) for i in range(n))


def definition(n, name='sum'):
    return f'u32 {name}({params(n)}) {{ return a0 + a{n//2} + a{n-1}; }}\n'


with tempfile.TemporaryDirectory(prefix='ultima-params-') as directory:
    work = Path(directory)
    source = work / 'main.ult'

    def invoke(text, expected=None, error=None, flags=(), level='-Odev', mode=None):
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

    if case == 'native':
        for level in ('-O0', '-Odev', '-O2'):
            invoke(definition(128) + f'i64 main() {{ print(sum({args(128)})); return 0; }}', '191', level=level)
    elif case == 'methods':
        n = 96
        text = f'''struct Record alias Record {{ u32 value;
          u32 sum({params(n)}) @expression {{ value + a0 + a{n-1}; }}
        }}
        i64 main() {{ Record r = {{42}}; Record* p = &r; print(r.sum({args(n)})); print(p->sum({args(n)})); return 0; }}'''
        invoke(text, '137\n137')
    elif case == 'callbacks':
        n = 80
        text = f'''callback u32 Wide({params(n, names=False)});
          {definition(n)}
          Wide get() {{ return sum; }}
          u32 invoke(Wide f) {{ return f({args(n)}); }}
          i64 main() {{ Wide f = get(); print(f({args(n)})); print(invoke(f)); return 0; }}'''
        invoke(text, '119\n119')
    elif case == 'comptime':
        n = 192
        text = definition(n) + f'''const TOTAL = sum({args(n)});
          @comptime if (TOTAL == 287) {{ const VALID = 42; }} else {{ const VALID = missing; }}
          i64 main() {{ print(TOTAL); print(VALID); return 0; }}'''
        invoke(text, '287\n42')
    elif case == 'nested':
        n = 64
        # Force observable, left-to-right single evaluation of nested arguments.
        text = '''global u32 counter = 0;
          u32 next() { counter += 1; return counter; }\n''' + definition(n) + definition(n, 'shuffle')
        nested = 'sum(' + ','.join(['next()'] * n) + ')'
        outer = ','.join([nested] + ['next()'] * (n-1))
        # Inner sum 1 + 33 + 64 = 98; outer a32 = 96, a63 = 127.
        text += f'i64 main() {{ print(shuffle({outer})); print(counter); return 0; }}'
        invoke(text, '321\n127')
        # User function named shuffle must not inherit the intrinsic's 66-arg limit.
        invoke(definition(96, 'shuffle') + f'i64 main() {{ print(shuffle({args(96)})); return 0; }}', '143')
    elif case == 'mixed':
        n = 40
        text = f'''struct Pair alias Pair {{ u32 x, y; }}
          u32 mixed({params(n)}, Pair p, u32* ptr, u32[2] a, f32 v) {{ return a39 + p.x + p.y + *ptr + a[1] + (u32)v; }}
          i64 main() {{ Pair p = {{1, 2}}; u32 x = 3; u32[2] a = {{0, 4}};
            print(mixed({args(n)}, p, &x, a, 5.0)); return 0; }}'''
        invoke(text, '54')
    elif case == 'separate':
        n = 96
        (work / 'wide.hult').write_text(f'u32 sum({params(n)});\n', encoding='utf-8')
        (work / 'cache').mkdir()
        flags = ('--header-cache', str(work / 'cache'))
        invoke('include "wide.hult";\n' + definition(n), flags=flags, mode=['-c', '-o', 'library.obj'])
        text = f'include "wide.hult"; i64 main() {{ print(sum({args(n)})); return 0; }}'
        for _ in range(2):
            invoke(text, '143', flags=(*flags, '--link', 'library.obj'))
    elif case == 'ffi':
        n = 48
        # External C ABI, including arguments that must be passed on the stack.
        (work / 'wide.c').write_text('#include <stdint.h>\n' + f'uint32_t external_sum({params(n, "uint32_t")}) {{ return a0 + a24 + a47; }}\n', encoding='utf-8')
        invoke(f'extern u32 external_sum({params(n)});\ni64 main() {{ print(external_sum({args(n)})); return 0; }}', '71', flags=('--link', 'wide.c'))
    elif case == 'invalid':
        n = 96
        invoke(definition(n) + f'i64 main() {{ print(sum({args(n-1)})); return 0; }}', error='wrong number of arguments')
        invoke(f'u32 bad({params(n)}, u32 a72) {{ return 0; }}', error='Duplicate parameter name')
        invoke(f'callback u32 Wide({params(n, names=False)});\n' + definition(n-1) + 'i64 main() { Wide f = sum; return 0; }', error='callback')
        invoke('i64 main() { vector u8[2] v = {1, 2}; print(shuffle(v, ' + ','.join(['0']*65) + ')[0]); return 0; }', error='shuffle result lane count')
        invoke('i64 main() { asm(void, "nop", "", ' + ','.join(['0']*31) + '); return 0; }', error='Too many function arguments')
    elif case == 'large_check':
        n = 66000
        invoke(definition(n) + f'i64 main() {{ print(sum({args(n)})); return 0; }}')
    else:
        raise AssertionError(case)
