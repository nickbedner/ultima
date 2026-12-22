"""Guard compiler-owned C code against direct heap API references.

The generated-program runtime and external libraries have independent memory
ownership. This source audit is not a proof of allocation-free execution.
"""
from pathlib import Path
import re
import sys

# Recognize comments and literals before searching identifiers; preserve line
# numbers and token separation. Splice C continuation lines before scanning.
IGNORED = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\[\s\S]|[^"\\])*"|\'(?:\\[\s\S]|[^\'\\])*\'')
HEAP = re.compile(r'\b(?:malloc|calloc|realloc|free|aligned_alloc|reallocarray|'
                  r'strdup|strndup|_strdup|_wcsdup|wcsdup|_aligned_malloc|'
                  r'_aligned_realloc|_aligned_free|_recalloc|asprintf|vasprintf|'
                  r'HeapAlloc|HeapReAlloc|HeapFree|LocalAlloc|LocalReAlloc|'
                  r'LocalFree|GlobalAlloc|GlobalReAlloc|GlobalFree|posix_memalign)\b')


def references(source):
    # Preserve original line numbers by mapping the spliced characters back.
    # This also catches split identifiers such as mal\\<newline>loc.
    pieces = []
    lines = []
    line = 1
    i = 0
    while i < len(source):
        if source.startswith('\\\n', i):
            i += 2
            line += 1
            continue
        c = source[i]
        pieces.append(c)
        lines.append(line)
        line += c == '\n'
        i += 1
    code = IGNORED.sub(lambda m: ' ' * len(m.group()), ''.join(pieces))
    return [(lines[m.start()], m.group()) for m in HEAP.finditer(code)]


# Guard the guard: comments, string literals, split names, macro references.
assert references('/* free(p); */ "malloc"; // calloc\nchar c = \'"\';') == []
assert references('malloc /* x */ (1);\n#define ALLOC calloc\nmal\\\nloc(2);') == [
    (1, 'malloc'), (2, 'calloc'), (3, 'malloc')]
root = Path(sys.argv[1])
violations = []
count = 0
for directory in ('src', 'include'):
    for path in sorted((root / directory).rglob('*')):
        if path.suffix not in ('.c', '.h') or not path.is_file():
            continue
        relative = path.relative_to(root).as_posix()
        if relative == 'src/runtime.c':
            continue
        count += 1
        for line, name in references(path.read_text(encoding='utf-8-sig')):
            violations.append(f'{relative}:{line}: direct heap API reference: {name}')
assert count > 0, 'No compiler sources found'
if violations:
    raise SystemExit('\n'.join(violations))
print(f'Audited {count} compiler source/header files: no direct heap API references.')
