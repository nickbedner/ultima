"""Test allocation counts and lifetimes, never machine-dependent timing."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
case = sys.argv[3]

with tempfile.TemporaryDirectory(prefix='ultima-arenas-') as work:
    work = Path(work)
    source = work / 'sample.ult'
    if case == 'parser':
        # Large enough to cross many arena blocks.
        functions = []
        for i in range(12):
            functions.append(f'u32 f{i}(u32 x) {{\n' + 'x = x * 3 + 1;\n' * 200 + 'return x;\n}')
        source.write_text('\n'.join(functions) + '\ni64 main() { return 0; }\n')
    elif case == 'prefix':
        source.write_text('const N = 42;\n' + ''.join(f'@comptime if (N == 42) {{ const C{i} = N; }} else {{ const C{i} = 0; }}\n' for i in range(20)) + 'i64 main() { print(C19); return 0; }\n')
    elif case == 'scratch':
        source.write_text('''simd u32[4] make() {
  simd u32[4] v = (simd u32[4])0;
  for (u32 i = 0; i < 500; i++) {
    simd u32[4] t = (simd u32[4])1;
    v = v + t;
  }
  return v;
}
const V = make();
i64 main() { print(V[0]); return 0; }
''')
    elif case == 'repeated_scratch':
        source.write_text('''simd u32[4] make(u32 base) {
  simd u32[4] v = (simd u32[4])base;
  for (u32 i = 0; i < 500; i++) {
    simd u32[4] t = (simd u32[4])1;
    v = v + t;
  }
  return v;
}
''' + ''.join(f'const V{i} = make((u32){i});\n' for i in range(20)) +
            'i64 main() { print(V0[0] + V19[0]); return 0; }\n')
    elif case == 'prefix_vectors':
        source.write_text('const simd u32[4] V = {1, 2, 3, 4};\n' +
            ''.join(f'@comptime if (V[3] == 4) {{ const C{i} = V[0] + (u32){i}; }} else {{ const C{i} = (u32)0; }}\n' for i in range(20)) +
            'i64 main() { print(C0 + C19 + V[3]); return 0; }\n')
    elif case == 'semantic_constants':
        source.write_text('simd u8[64] make(u8 base) { return (simd u8[64])base + (simd u8[64])1; }\n' +
            ''.join(f'const V{i} = make((u8){i});\n' for i in range(80)) +
            'u8 fetch(u32 i) { return V0[i] + V79[i]; }\ni64 main() { print(fetch(3)); return 0; }\n')
    elif case == 'frame_calls':
        source.write_text("""u32 bump(u32 x) { return x + 1; }
u32 sum(u32 n) {
  u32 result = 0;
  for (u32 i = 0; i < n; i++) result += bump(i);
  return result;
}
const V = sum(2000);
i64 main() { print(V); return 0; }
""")
    elif case == 'frame_recursive':
        source.write_text("""simd u32[4] build(u32 n) {
  if (n == 0) return (simd u32[4])1;
  simd u32[4] result = build(n - 1);
  return result + (simd u32[4])n;
}
const V = build(50);
const W = build(50);
i64 main() { print(V[0] + W[3]); return 0; }
""")
    elif case == 'frame_prefix':
        source.write_text('u32 answer() { return 42; }\n' +
            ''.join(f'@comptime if (answer() == 42) {{ const C{i} = {i}; }} else {{ const C{i} = 0; }}\n' for i in range(20)) +
            'i64 main() { print(C19); return 0; }\n')
    elif case == 'frame_signature':
        source.write_text("""u32 count() { return 4; }
u32[count()] make() { u32[4] result = {1,2,3,4}; return result; }
const V = make();
i64 main() { print(V[3]); return 0; }
""")
    elif case == 'semantic_empty':
        source.write_text('i64 main() { return 0; }\n')
    elif case == 'semantic_method':
        source = root / 'examples/callback_method_field.ult'
    elif case == 'empty_scratch':
        source = root / 'examples/compile_profile/comptime.ult'
    elif case == 'method':
        source = root / 'examples/callback_method_field.ult'
    else:
        raise AssertionError(case)
    args = ['--check'] if case in ('parser','empty_scratch','method','semantic_empty') else ['-Odev', '-o', 'sample.exe']
    result = subprocess.run([str(compiler), '--profile-compile=json', *args, str(source)], cwd=work, capture_output=True, text=True)
    assert result.returncode == 0, (result.stdout[-1000:], result.stderr)
    profile = next(json.loads(line) for line in result.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
    arenas = profile['arenas']
    assert set(arenas) == {'parser_nodes','conditional_prefix','comptime_scratch','semantic_nodes','semantic_frames','parser_strings','parser_sources','header_tokens','parser_temporary','parser_arrays','parser_builders','parser_metadata','backend_scratch','driver_storage','object_cache_temporary'}
    for a in arenas.values():
        assert a['live_bytes'] == 0, a
        assert 0 <= a['peak_bytes'] <= a['mapped_bytes'], a
        assert a['blocks'] + a['reused_blocks'] <= a['allocations'], a
    assert arenas['parser_nodes']['allocations'] > 0
    if case == 'parser':
        a = arenas['parser_nodes']; assert a['allocations'] > 10000 and a['blocks'] * 50 < a['allocations'], a
    if case == 'prefix':
        a = arenas['conditional_prefix']; assert a['allocations'] > 100 and a['blocks'] < 5 and a['reused_blocks'] >= 19 and a['rewinds'] == 20, a
    if case == 'scratch':
        a = arenas['comptime_scratch']; assert a['allocations'] >= 500 and a['blocks'] * 50 < a['allocations'], a
    if case == 'empty_scratch':
        assert arenas['comptime_scratch']['blocks'] == 0
    if case == 'repeated_scratch':
        a = arenas['comptime_scratch']; assert a['allocations'] > 20000 and a['blocks'] < 5 and a['reused_blocks'] >= 19 and a['requested_bytes'] > a['mapped_bytes'], a
    if case == 'prefix_vectors':
        p = arenas['conditional_prefix']; a = arenas['comptime_scratch']
        assert p['rewinds'] == 20 and p['reused_blocks'] >= 19 and p['blocks'] < 5, p
        assert a['reused_blocks'] >= 20 and a['blocks'] < 5, a
    if case == 'semantic_empty':
        assert arenas['semantic_nodes']['allocations'] == arenas['semantic_nodes']['blocks'] == 0
        assert arenas['semantic_frames']['allocations'] == arenas['semantic_frames']['blocks'] == 0
    if case == 'semantic_constants':
        a = arenas['semantic_nodes']
        assert a['allocations'] > 5000 and 1 < a['blocks'] < a['allocations'] // 50, a
        assert not a['rewinds'] and not a['reused_blocks'], a
    if case == 'semantic_method':
        assert arenas['semantic_nodes']['allocations'] > 0
    frame = arenas['semantic_frames']
    assert frame['allocations'] >= frame['rewinds'], frame
    if case == 'frame_calls':
        assert frame['allocations'] == 2001 and frame['blocks'] <= 2, frame
        assert frame['requested_bytes'] < frame['allocations'] * 2048, frame
    if case == 'frame_recursive':
        assert frame['allocations'] == 102 and frame['blocks'] <= 2 and frame['reused_blocks'] > 0, frame
    if case == 'frame_prefix':
        assert frame['allocations'] == 20 and frame['blocks'] == 1 and frame['reused_blocks'] == 19, frame
    if case == 'frame_signature':
        assert frame['allocations'] >= 3 and frame['blocks'] <= 2, frame
    if case in ('prefix', 'scratch', 'repeated_scratch', 'prefix_vectors', 'semantic_constants', 'semantic_method', 'frame_calls', 'frame_recursive', 'frame_prefix', 'frame_signature'):
        expected = {'prefix': b'42', 'scratch': b'500', 'repeated_scratch': b'1019', 'prefix_vectors': b'25', 'semantic_constants': b'81', 'semantic_method': b'10', 'frame_calls': b'2001000', 'frame_recursive': b'2552', 'frame_prefix': b'19', 'frame_signature': b'4'}[case]
        assert subprocess.check_output([str(work / 'sample.exe')], cwd=work).strip() == expected
