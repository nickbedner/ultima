#!/usr/bin/env python3
"""Verify the lexer fingerprint is current and scoped to production token.c."""
import hashlib
import json
from pathlib import Path
import re
import sys


def check(root, database):
    source = root / 'src/frontend/token.c'
    header = root / 'include/token.h'
    hashes = ''.join(hashlib.sha256(p.read_bytes()).hexdigest()
                     for p in (source, header))
    fingerprint = hashlib.sha256(hashes.encode('ascii')).hexdigest()
    entries = json.loads(database.read_text(encoding='utf-8'))
    production = test_lexers = 0
    for entry in entries:
        command = entry.get('command', ' '.join(entry.get('arguments', [])))
        output = entry.get('output', '') + ' ' + command
        # Ninja Multi-Config may insert a configuration between .dir and src.
        output = output.replace('\\', '/')
        is_token = (Path(entry['directory']) / entry['file']).resolve() == source.resolve()
        is_production = is_token and 'CMakeFiles/Ultima.dir/' in output
        is_test = is_token and 'CMakeFiles/ultima_test_lexer_objects.dir/' in output
        definitions = re.findall(r'(?:-D|/D)\s*\"?ULTIMA_LEXER_VERSION\b', command)
        if is_production:
            production += 1
            if len(definitions) != 1 or fingerprint not in command:
                raise ValueError('production lexer fingerprint missing, duplicated or stale')
        elif definitions:
            raise ValueError('lexer fingerprint leaked into another compile command: '
                             + entry['file'])
        if is_test:
            test_lexers += 1
    if not production or not test_lexers:
        raise ValueError('expected production and assertion-enabled test lexer commands')
    print(f'Lexer fingerprint isolated: {production} production, '
          f'{test_lexers} unversioned test lexer commands; {len(entries)} total commands')


if __name__ == '__main__':
    try:
        check(Path(sys.argv[1]), Path(sys.argv[2]))
    except (OSError, ValueError, KeyError, IndexError) as exc:
        print(f'Lexer build scope check failed: {exc}', file=sys.stderr)
        sys.exit(1)
