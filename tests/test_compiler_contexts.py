"""Shared file-scope bindings and stable, private frame-local storage."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]
expected = None
error = None
if case == 'parameters':
    params = ', '.join(f'u32 p{i}' for i in range(32))
    args = ', '.join(str(i) for i in range(32))
    text = f'''const u32 BIAS = 10;
u32 sum({params}) {{ return p0 + p7 + p8 + p16 + p24 + p31 + BIAS; }}
u32 outer() {{
  u32 BIAS = 100;
  return sum({args}) + BIAS;
}}
const V = outer();
i64 main() {{ print(V); return 0; }}
'''
    expected = b'196'
elif case == 'scopes':
    text = '''const u32 BIAS = 7;
const vector u32[4] TABLE = {1,2,3,4};
u32 leaf(u32 n) { return n + BIAS + TABLE[3]; }
u32 outer(u32 BIAS) {
  vector u32[4] TABLE = (vector u32[4])10;
  u32 result = leaf(BIAS) + TABLE[0];
'''
    text += ''.join(f'  u32 a{i} = {i};\n' for i in range(20))
    text += '''  {
    u32 a19 = 50;
    result += leaf(a19);
  }
  {
    u32 a19 = 60;
    result += leaf(a19);
  }
  a0 += leaf(a19);
  return result + a0 + a7 + a8 + a16 + a19;
}
const V = outer(100);
i64 main() { print(V); print(BIAS); print(TABLE[3]); return 0; }
'''
    # 121 + 61 + 71 + 30 + 7 + 8 + 16 + 19
    expected = b'333\n7\n4'
elif case == 'deep':
    text = 'vector u32[4] f(u32 n) {\n'
    text += ''.join(f'  u32 a{i} = n + {i};\n' for i in range(18))
    text += '''  if (n == 0) return (vector u32[4])a17;
  vector u32[4] value = f(n - 1);
  return value + (vector u32[4])(a0 + a8 + a17);
}
const V = f(40);
const W = f(40);
i64 main() { print(V[0]); print(W[3]); return 0; }
'''
    expected = str(17 + 3 * sum(range(1, 41)) + 25 * 40).encode()
    expected += b'\n' + expected
elif case in ('limit_ok', 'limit_expanded'):
    text = ''.join(f'const u32 G{i} = {i};\n' for i in range(239))
    text += 'u32 f() {\n' + ''.join(f'  u32 x{i} = {i};\n' for i in range(16 if case == 'limit_ok' else 18))
    text += '  return x15 + G238;\n}\nconst V = f();\ni64 main() { print(V); return 0; }\n'
    expected = b'253'
elif case == 'signature':
    text = '''const u32 N = 4;
u32 count() { return N; }
u32[count()] build() { u32[4] v = {1,2,3,4}; return v; }
u32 outer() {
  u32 N = 99;
  u32[4] v = build();
  return v[3] + N;
}
const V = outer();
i64 main() { print(V); return 0; }
'''
    expected = b'103'
else:
    raise AssertionError(case)

with tempfile.TemporaryDirectory(prefix='ultima-contexts-') as path:
    work = Path(path)
    source = work / 'sample.ult'
    source.write_text(text, encoding='utf-8')
    args = ['--check'] if error else ['-Odev', '-o', 'sample.exe']
    result = subprocess.run([str(compiler), '--profile-compile=json', *args, str(source)], cwd=work, capture_output=True, text=True)
    if error:
        assert result.returncode != 0 and error in result.stdout + result.stderr, (result.stdout[-2000:], result.stderr)
    else:
        assert result.returncode == 0, (result.stdout[-2000:], result.stderr)
        actual = subprocess.check_output([str(work / 'sample.exe')], cwd=work).strip().replace(b'\r\n', b'\n')
        assert actual == expected, (actual, expected)
        profile = next(json.loads(line) for line in result.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
        frame = profile['arenas']['semantic_frames']
        assert frame['live_bytes'] == 0
        if case in ('parameters', 'scopes', 'deep', 'limit_ok', 'limit_expanded'):
            assert frame['allocations'] > frame['rewinds'] > 0, frame
            assert frame['requested_bytes'] < frame['allocations'] * 2048, frame
        if case == 'deep':
            assert frame['rewinds'] == 82 and frame['peak_bytes'] <= 4 * 65536, frame
