#!/usr/bin/env python3
"""Check explicit source ownership and LLVM-independent compiler stages.

This is a source/include audit, not a substitute for native compilation.
"""
from pathlib import Path
import re
import sys

INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"\n]+)[>"]', re.M)
COMMENTS = re.compile(r'/\*[\s\S]*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'')
STAGES = ('common', 'driver', 'frontend', 'semantic', 'backend')


def audit(root, manifest):
    root = root.resolve()
    owners = {}
    for line in manifest.read_text(encoding='utf-8').splitlines():
        name, values = line.split('=', 1)
        if name in owners:
            raise ValueError(f'duplicate source owner: {name}')
        paths = [(root / value).resolve() for value in values.split(';') if value.endswith('.c')]
        if len(paths) != len(set(paths)):
            raise ValueError(f'duplicate compilation input: {name}')
        owners[name] = set(paths)
    if set(owners) != {'compiler', 'build', 'runtime'} or any(not v for v in owners.values()):
        raise ValueError('missing or unexpected source owner')
    actual = {p.resolve() for p in (root / 'src').rglob('*.c')}
    configured = set().union(*owners.values())
    if configured != actual:
        raise ValueError(f'unowned sources: {sorted(map(str, actual - configured))}; '
                         f'missing or external sources: {sorted(map(str, configured - actual))}')
    if owners['runtime'] != {root / 'src/runtime.c'} or owners['runtime'] & (owners['compiler'] | owners['build']):
        raise ValueError('runtime must remain a separate compilation input')
    for path in actual:
        parts = path.relative_to(root).parts
        if len(parts) == 2 and parts[-1] in ('main.c', 'runtime.c'):
            continue
        if len(parts) < 3 or parts[1] not in STAGES:
            raise ValueError(f'compiler source outside a stage: {path}')
    # Quoted project includes are resolved using the same local-directory and
    # public-include search order as production CMake. Check all conditional
    # branches, even those not active on the host platform.
    visited = set()

    def walk(path):
        if path in visited:
            return
        visited.add(path)
        source = path.read_text(encoding='utf-8-sig').replace('\\\n', '')
        source = COMMENTS.sub(lambda m: (' ' * (len(m[0]) - m[0].count('\n')) + '\n' * m[0].count('\n'))
                              if m[0].startswith(('/*', '//')) else m[0], source)
        for kind, name in INCLUDE.findall(source):
            if name.startswith(('llvm-c/', 'llvm/')):
                raise ValueError(f'LLVM dependency outside native backend: {path.relative_to(root)} -> {name}')
            if kind != '"':
                continue
            candidates = (path.parent / name, root / 'include' / name)
            target = next((p.resolve() for p in candidates if p.is_file()), None)
            if target is None:
                raise ValueError(f'unresolved project include: {path.relative_to(root)} -> {name}')
            if root / 'src/backend' in target.parents:
                raise ValueError(f'private backend dependency: {path.relative_to(root)} -> {name}')
            if target.name in ('parser_internal.h', 'semantic_internal.h') and target.parent != path.parent:
                raise ValueError(f'cross-stage private header: {path.relative_to(root)} -> {name}')
            walk(target)

    for stage in STAGES[:-1]:
        for path in (root / 'src' / stage).rglob('*'):
            if path.suffix in ('.c', '.h'):
                walk(path.resolve())
    walk(root / 'src/main.c')
    print(f'Source ownership: {len(actual)} C files; LLVM-independent include closure: {len(visited)} files')


if __name__ == '__main__':
    try:
        audit(Path(sys.argv[1]), Path(sys.argv[2]))
    except (OSError, ValueError, IndexError) as exc:
        raise SystemExit(f'Architecture audit failed: {exc}')
