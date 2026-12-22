"""Check exact JSON message contents and source restoration after arena disposal."""
import json
import subprocess
import sys

p = subprocess.run([sys.argv[1]], capture_output=True, text=True, encoding='utf-8')
assert p.returncode == 0, p.stderr
reports = [json.loads(line) for line in p.stdout.splitlines()]
lengths = [0, 1, 511, 512, 513, 65536, 131072, 3]
assert len(reports) == 2 * len(lengths) + 1
pattern = 'a"\\\n\r\t\x01z'
for i, n in enumerate(lengths):
    expected = (pattern * (n // len(pattern) + 1))[:n]
    diagnostic = reports[2*i]['diagnostics'][0]
    assert diagnostic['message'] == expected, n
    assert diagnostic['file'] == 'header".hult'
    assert diagnostic['range'] == {'start': {'line': 2, 'column': 2}, 'end': {'line': 2, 'column': 4}}
    after = reports[2*i+1]['diagnostics'][0]
    assert after['message'] == f'after {n} ok'
    assert after['file'] == 'root.ult'
assert reports[-1] == {'version': 1, 'diagnostics': []}
assert p.stderr == 'root.ult:1:2: error: text 42\n   1 | abc\n     |  ^\n', repr(p.stderr)
