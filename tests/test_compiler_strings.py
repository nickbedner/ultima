"""Exercise identifier interning in real compilations, including cached headers."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]
with tempfile.TemporaryDirectory(prefix='ultima-strings-') as directory:
    work = Path(directory)
    source = work / 'main.ult'
    def run(*args):
        p = subprocess.run([str(compiler), '--profile-compile=json', *args, str(source)],
                           cwd=work, capture_output=True, text=True)
        assert p.returncode == 0, (p.stdout[-1000:], p.stderr)
        profile = next(json.loads(line) for line in p.stderr.splitlines() if line.startswith('{"version":1,"kind":"compile_profile"'))
        a = profile['arenas']['parser_strings']
        i = profile['identifiers']
        assert a['live_bytes'] == 0 and a['allocations'] >= i['unique']
        assert i['requests'] >= i['unique'] and i['input_bytes'] >= i['unique_bytes']
        return profile, p.stderr
    if case == 'repeated':
        # Each assignment references position twice; each function declares it once.
        source.write_text('\n'.join(f'u32 f{i}(u32 position) {{\n' + 'position = position + 1;\n' * 200 + 'return position;\n}' for i in range(12)) + '\ni64 main() { return 0; }\n')
        profile, _ = run('--check')
        i = profile['identifiers']
        assert i['requests'] == 4837 and i['unique'] == 14, i
        assert profile['arenas']['parser_strings']['blocks'] == 1
    elif case == 'headers':
        (work / 'shared.hult').write_text('u32 plus(u32 position) { return position + 1; }\n')
        source.write_text('include "shared.hult";\ninclude "shared.hult";\ni64 main() { u32 position = 41; print(plus(position)); return 0; }\n')
        (work / 'cache').mkdir()
        cold, _ = run('-Odev', '--header-cache', 'cache', '--header-cache-stats', '-o', 'sample.exe')
        warm, stderr = run('-Odev', '--header-cache', 'cache', '--header-cache-stats', '-o', 'sample.exe')
        assert cold['identifiers'] == warm['identifiers'], (cold, warm)
        assert warm['identifiers']['unique'] == 4, warm['identifiers']
        assert '1 hits, 0 misses' in stderr, stderr
        assert subprocess.check_output([str(work / 'sample.exe')], cwd=work).strip() == b'42'
    elif case == 'literals':
        source.write_text('i64 main() { str name = "hello\\tworld"; print(name); print("hello\\tworld"); print("different"); return 0; }\n')
        profile, _ = run('-Odev', '-o', 'sample.exe')
        assert profile['identifiers']['unique'] == 3, profile['identifiers']
        assert subprocess.check_output([str(work / 'sample.exe')], cwd=work).splitlines() == [b'hello\tworld', b'hello\tworld', b'different']
    else:
        raise AssertionError(case)
