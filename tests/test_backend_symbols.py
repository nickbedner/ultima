"""Exercise native symbol lookup, including shadow restoration and layout copies."""
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def colliding_names(count, mask):
    names = []
    i = 0
    while len(names) < count:
        name = f'wrap_{i}'
        h = 14695981039346656037
        for byte in name.encode('ascii'):
            h = ((h ^ byte) * 1099511628211) & ((1 << 64) - 1)
        if h & mask == mask - 1:
            names.append(name)
        i += 1
    return names


with tempfile.TemporaryDirectory(prefix='ultima-backend-symbols-') as directory:
    work = Path(directory)
    source = work / 'sample.ult'

    def invoke(text, expected, flags=('-Odev',)):
        source.write_text(text, encoding='utf-8')
        p = subprocess.run([str(compiler), *flags, '--no-token-dump', '-o', 'sample.exe', str(source)],
                           cwd=work, capture_output=True, text=True)
        assert p.returncode == 0, (p.stdout[-1500:], p.stderr)
        result = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
        assert result.returncode == 0 and result.stdout.strip() == expected, (result.stdout, result.stderr)

    if case == 'functions':
        # Full canonical function table, including main. A separate run covers
        # prototype merging (the parser counts prototypes toward its limit).
        names = colliding_names(127, 255)
        text = ''.join(f'u32 {n}() {{ return {i}; }}\n' for i, n in enumerate(names))
        text += 'i64 main() { u32 sum = 0;\n' + ''.join(f'sum += {n}();\n' for n in reversed(names))
        invoke(text + 'print(sum); return 0; }', str(sum(range(127))))
        names = names[:126]
        text = f'u32 {names[-1]}();\n' + ''.join(f'u32 {n}() {{ return {i}; }}\n' for i, n in enumerate(names))
        text += f'i64 main() {{ print({names[-1]}()); return 0; }}'
        invoke(text, '125')
    elif case == 'types':
        # Distinct tag and alias namespaces; null aliases must not enter the table.
        names = colliding_names(64, 255)
        text = ''.join(f'struct {n} alias A{i} {{ u32 value; }};\n' for i, n in enumerate(names))
        text += ''.join(f'struct A{i} {{ u64 wide; }};\n' for i in range(64))
        text += f'const WIDTH = size(struct A63);\ni64 main() {{ A63 a = {{20}}; struct A63 b = {{22}}; struct {names[0]} c = {{1}}; '
        invoke(text + 'print((u64)a.value + b.wide); print(WIDTH); print(c.value); return 0; }', '42\n8\n1')
    elif case == 'globals':
        names = colliding_names(32, 511)
        text = ''.join(f'global u32 {n} = {i};\n' for i,n in enumerate(names))
        text += f'''u32 read() {{ return {names[31]}; }}
        u32 change(u32 {names[31]}) {{
          {{ u32 {names[0]} = 40; {names[31]} += {names[0]}; }}
          {names[0]} = 7; return {names[31]}; }}
        i64 main() {{ print(change(2)); print(read()); print({names[0]}); return 0; }}'''
        invoke(text, '42\n31\n7', flags=('-O2',))
    elif case == 'churn':
        names = colliding_names(32, 511)
        text = 'global u32 anchor = 1;\nu32 f() { u32 sum = 0;\n'
        text += ''.join(f'u32 {n} = {i};\n' for i,n in enumerate(names[:8]))
        for i in range(72):
            text += '{\n' + ''.join(f'u32 scope{i}_{j} = {j};\n' for j in range(8))
            text += ''.join(f'u32 {n} = 1;\n' for n in names[8:16])
            text += f'u32 {names[0]} = 10; sum += {names[0]} + {names[7]} + scope{i}_7; }}\n'
        text += f'return sum + {names[0]} + anchor; }}\ni64 main() {{ print(f()); print(anchor); return 0; }}'
        invoke(text, '1729\n1')
    elif case == 'threshold':
        text = '''global u32 a = 10;
        u32 f(u32 x) { u32 sum = 0; for (u32 i = 0; i < 10; i++) {
          u32 a = i; u32 b = 1; u32 c = 2; u32 d = 3; u32 e = 4;
          if (i == 2) continue; if (i == 5) break; sum += a + b + c + d + e;
        } return sum + a + x; }
        u32 small() { return a; }
        i64 main() { print(f(4)); print(small()); return 0; }'''
        invoke(text, '62\n10', flags=('-O0',))
    elif case == 'layout':
        text = ''.join(f'struct Tag{i} alias Alias{i} {{ u64 value; }};\n' for i in range(16))
        text += '''struct Outer alias Outer { Alias15 tail; struct Tag0 head; };
        @comptime if (size(Outer) == 16) { const SELECT = 42; } else { const SELECT = 0; }
        struct Late alias Late { Outer value; u64 other; };
        const L = size(Late);
        i64 main() { Late a = {{{20},{22}},0}; print(a.value.tail.value + a.value.head.value); print(SELECT); print(L); return 0; }'''
        invoke(text, '42\n42\n24')
    elif case == 'callbacks':
        text = 'callback u32 Op(u32);\n' + ''.join(f'u32 f{i}(u32 n) {{ return n + {i}; }}\n' for i in range(20))
        text += '''struct Item alias Item { Op run; u32 get(u32 n) { return run(n); } };
        i64 main() { Item item = {f19}; Op cb = f0; print(item.get(23)); print(cb(42)); return 0; }'''
        invoke(text, '42\n42')
    elif case == 'capacity':
        text = ''.join(f'global u32 g{i} = {i};\n' for i in range(128))
        text += 'u32 f() {\n' + ''.join(f'u32 l{i} = {i};\n' for i in range(127))
        text += '{ u32 g127 = 42; print(g127); } return g127 + l126; }\ni64 main() { print(f()); print(g127); return 0; }'
        invoke(text, '42\n253\n127')
    else:
        raise AssertionError(case)
