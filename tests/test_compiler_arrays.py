"""Compact parser arrays, nested builder lifetimes and existing list limits."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]
with tempfile.TemporaryDirectory(prefix='ultima-arrays-') as directory:
    work = Path(directory)
    source = work / 'main.ult'
    def run(text, expected=None, failure=None):
        source.write_text(text, encoding='utf-8')
        options = ['--check'] if expected is None else ['-Odev', '-o', 'sample.exe']
        p = subprocess.run([str(compiler), '--profile-compile=json', *options, str(source)], cwd=work, capture_output=True, text=True)
        if failure is not None:
            assert p.returncode != 0 and failure in p.stderr, (p.stdout[-1000:], p.stderr)
            return
        assert p.returncode == 0, (p.stdout[-1000:], p.stderr)
        profile = next(json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
        a = profile['arenas']
        assert not a['parser_arrays']['live_bytes'] and not a['parser_builders']['live_bytes'], a
        if expected is not None:
            actual = subprocess.check_output([str(work / 'sample.exe')], cwd=work, text=True).strip()
            assert actual == expected, (actual, expected)
        return a
    if case == 'compact':
        a = run('i64 main() { return 0; }')
        assert a['parser_arrays']['allocations'] == 2 and a['parser_arrays']['requested_bytes'] == 48, a
        a = run('u32 id(u32 x) { return x; }\nvoid empty() {}\n' +
                '\n'.join(f'u32 fn_{i}() {{ return id(id({i})); }}' for i in range(80)) + '\ni64 main() { return 0; }')
        assert a['parser_arrays']['requested_bytes'] < 4096, a
        assert a['parser_arrays']['blocks'] == 1 and a['parser_builders']['blocks'] == 0, a
        assert a['parser_builders']['rewinds'] > 200, a
    elif case == 'calls':
        params = ', '.join(f'u32 a{i}' for i in range(32))
        args = ', '.join(str(i) for i in range(32))
        run(f'callback u32 fn({params});\nu32 sum({params}) {{ return a0 + a31; }}\ni64 main() {{ fn f = sum; print(f({args})); return 0; }}', '31')
        run(f'u32 sum({params}, u32 extra) {{ return extra; }}\ni64 main() {{ print(sum({args}, 32)); return 0; }}', '32')
        run(f'u32 sum({params}) {{ return 0; }}\ni64 main() {{ print(sum({args}, 32)); return 0; }}', failure='wrong number of arguments')
    elif case == 'methods':
        params = ', '.join(f'u32 a{i}' for i in range(31))
        args = ', '.join(str(i) for i in range(31))
        text = f'''struct state alias state {{
  u32 value;
  u32 get() @expression {{ value; }}
  u32 add({params}) @expression {{ value + a30; }}
}};
u32 compute() {{ state s = {{12}}; return s.get() + s.add({args}); }}
@comptime if (true) {{ const X = 1; }}
@comptime if (X == 1) {{ const Y = 1; }}
i64 main() {{ print(compute()); return 0; }}'''
        run(text, '54')
    elif case == 'aggregates':
        fields = ', '.join(f'field_{i}' for i in range(64))
        vals = ', '.join(str(i) for i in range(64))
        members = ', '.join(f'M{i}' for i in range(256))
        array = ', '.join(str(i) for i in range(2048))
        run(f'''enum E : u16 {{ {members} }}
struct big alias big {{ u32 {fields}; const VALUES = {{{vals}}}; }};
struct outer alias outer {{ big item; u32 value; }};
i64 main() {{ u32[2048] values = {{{array}}}; outer o = {{{{{vals}}}, 3}}; print(values[2047]); print(o.item.field_63); print((u16)E.M255); return 0; }}''', '2047\n63\n255')
    elif case == 'blocks':
        run('i64 main() { u32 x = 0; ' + 'x += 1; ' * 253 + 'print(x); return 0; }', '253')
        run('i64 main() { u32 x = 0; ' + 'x += 1; ' * 254 + 'print(x); return 0; }', '254')
    elif case == 'assembly':
        # Long text grows all builders while nested ordinary calls in bindings
        # use the same scratch arena. Test only on the supported x64 target.
        text = 'u32 input() { return 42; }\n@comptime if (target.arch == ARCH_X64) { u32 value() { u32 result = 0; @pure asm { mov $dst, $src; ' + 'nop; ' * 400 + '} outputs(r dst: result) inputs(r src: input()); return result; } } else { u32 value() { return 42; } }\ni64 main() { print(value()); return 0; }'
        run(text, '42')
    else:
        raise AssertionError(case)
