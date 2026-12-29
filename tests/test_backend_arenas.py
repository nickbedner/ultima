"""Exercise scratch nesting, driver lifetimes and linker arguments."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
root = Path(sys.argv[2]).resolve()
case = sys.argv[3]
with tempfile.TemporaryDirectory(prefix='ultima-backend-') as directory:
    work = Path(directory)
    source = work / 'sample.ult'
    def compile(*args):
        p = subprocess.run([str(compiler), '--profile-compile=json', '-Odev', *map(str, args)],
                           cwd=work, text=True, capture_output=True)
        assert p.returncode == 0, (p.stderr, p.stdout[-1500:])
        profile = next(json.loads(line) for line in p.stderr.splitlines()
                       if line.startswith('{"version":1,"kind":"compile_profile"'))
        assert all(a['live_bytes'] == 0 for a in profile['arenas'].values()), profile['arenas']
        return profile['arenas']
    def run(name='program.exe'):
        p = subprocess.run([str(work / name)], cwd=work, capture_output=True, text=True)
        assert p.returncode == 0, p.stderr
        return p.stdout.strip()
    if case == 'nested_constants':
        source.write_text('struct Pair alias Pair { u32 x, y; };\n'
                          'struct Outer alias Outer { Pair p; u32 z; };\n'
                          'global Outer[2048] data = {' + ','.join('{{%d,%d},%d}' % (i, i+1, i+2) for i in range(2048)) + '};\n'
                          'i64 main() { print(data[2047].p.y + data[0].z); return 0; }\n')
        a = compile(source, '-o', 'program.exe')['backend_scratch']
        assert run() == '2050'
        assert a['allocations'] >= 4097 and a['blocks'] <= 2 and a['rewinds'] >= 4097, a
    elif case == 'aggregate_arrays':
        source.write_text('const u32[4] C = {1,2,3,4};\n'
                          'const u32[4] D = {5,6,7,8};\n'
                          'u32 get(u32 i) { return C[i] + D[i]; }\n'
                          'i64 main() { u32[4] a = {5,6,7,8}; print(a[3]+get(2)); return 0; }\n')
        a = compile(source, '-o', 'program.exe')['backend_scratch']
        assert run() == '18'
        # Compilation-wide records keep the block active; rewinding now reuses
        # the same block's payload rather than recycling a whole spare block.
        assert a['allocations'] >= 3 and a['blocks'] == 1 and a['rewinds'] >= 3, a
    elif case == 'optimization':
        a = compile(root / 'examples/function_optimization/mixed.ult', '-o', 'program.exe')['backend_scratch']
        assert run() == '45'
        assert a['allocations'] >= 3 and a['blocks'] == 1 and a['rewinds'] >= 3, a
    elif case == 'dependency_growth':
        for i in range(40):
            (work / f'header {i}.hult').write_text(f'const C{i} = {i};\n')
        source.write_text(''.join(f'include "header {i}.hult";\n' for i in range(40)) +
                          'i64 main() { print(C39); return 0; }\n')
        a = compile('-c', source, '-o', 'program.obj', '--depfile', 'program.d')['driver_storage']
        dep = (work / 'program.d').read_text()
        assert all(f'header\\ {i}.hult' in dep for i in range(40)), dep
        assert a['allocations'] >= 45 and a['blocks'] == 1, a
    elif case == 'link_arguments':
        source.write_text('extern i32 answer();\ni64 main() { print(answer()); return 0; }\n')
        (work / 'native code.c').write_text('int answer(void) { return 42; }\n')
        a = compile(source, '--link', 'native code.c', '-o', 'program with spaces.exe')['driver_storage']
        assert run('program with spaces.exe') == '42'
        assert a['allocations'] >= 2 and a['blocks'] == 1, a
    elif case == 'check_empty':
        source.write_text('i64 main() { return 0; }\n')
        a = compile('--check', source)
        assert a['backend_scratch']['blocks'] == a['driver_storage']['blocks'] == 0, a
    else:
        raise AssertionError(case)
