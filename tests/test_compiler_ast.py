"""Check compact AST storage and native assembly metadata lifetime."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]
with tempfile.TemporaryDirectory(prefix='ultima-ast-') as directory:
    work = Path(directory)
    source = work / 'sample.ult'
    expected = None
    if case == 'density':
        text = '\n'.join(f'u32 f{i}(u32 x) {{ ' + 'x = x * 3 + 1; ' * 200 + 'return x; }' for i in range(12))
        text += '\ni64 main() { return 0; }'
    elif case == 'materialization':
        text = 'vector u8[64] make(u8 base) { return (vector u8[64])base + (vector u8[64])1; }\n'
        text += ''.join(f'const V{i} = make((u8){i});\n' for i in range(80))
        text += 'i64 main() { print(V0[3] + V79[3]); return 0; }'
        expected = '81'
    elif case == 'assembly':
        text = '''const N = 40;
@comptime if (target.arch == ARCH_X64) {
  u32 calculate(u32 x) { return @pure asm(u32, "add $0, 2", "=r,0", x); }
} else {
  @comptime if (target.arch == ARCH_ARM64) {
    u32 calculate(u32 x) { return @pure asm(u32, "add ${0:w}, ${1:w}, #2", "=r,r", x); }
  } else { u32 calculate(u32 x) { return x + 2; } }
}
@comptime if (N == 40) { const M = N; } else { const M = 0; }
i64 main() { print(calculate((u32)M)); return 0; }
'''
        expected = '42'
    else:
        raise AssertionError(case)
    source.write_text(text, encoding='utf-8')
    options = ['--check'] if expected is None else ['-Odev', '-o', 'sample.exe']
    p = subprocess.run([str(compiler), '--profile-compile=json', *options, str(source)], cwd=work, capture_output=True, text=True)
    assert p.returncode == 0, (p.stdout[-1000:], p.stderr)
    profile = next(json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
    arenas = profile['arenas']
    assert all(not a['live_bytes'] for a in arenas.values()), arenas
    nodes = arenas['parser_nodes']
    assert 0 < nodes['requested_bytes'] <= 192 * nodes['allocations'], nodes
    if case == 'density':
        assert nodes['allocations'] > 10000, nodes
    if case == 'materialization':
        semantic = arenas['semantic_nodes']
        assert semantic['allocations'] > 5000 and semantic['requested_bytes'] < 192 * semantic['allocations'] + 65536, semantic
    if expected is not None:
        assert subprocess.check_output([str(work / 'sample.exe')], cwd=work).decode().strip() == expected
