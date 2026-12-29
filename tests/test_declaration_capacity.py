"""Compilation-wide declaration tables grow beyond their historical 128 limit."""
from pathlib import Path
import json
import subprocess
import sys
import tempfile

compiler = Path(sys.argv[1]).resolve()
case = sys.argv[2]


def functions(n, attrs=''):
    return ''.join(f'u32 func{i}() {attrs} {{ return {i}; }}\n' for i in range(n))


def structures(n):
    return ''.join(f'struct T{i} alias A{i} {{ u32 value; }};\n' for i in range(n))


with tempfile.TemporaryDirectory(prefix='ultima-declarations-') as directory:
    work = Path(directory)
    source = work / 'sample.ult'

    def compile_file(text, *flags, error=None, output=None):
        source.write_text(text, encoding='utf-8')
        p = subprocess.run([str(compiler), '-Odev', '--profile-compile=json', *flags, str(source)],
                           cwd=work, capture_output=True, text=True)
        if error is not None:
            assert p.returncode != 0 and error.lower() in (p.stdout + p.stderr).lower(), (p.stdout[-1200:], p.stderr)
            return
        assert p.returncode == 0, (p.stdout[-1200:], p.stderr)
        profile = next(json.loads(line) for line in p.stderr.splitlines()
                       if line.startswith('{"version":1,"kind":"compile_profile"'))
        assert all(a['live_bytes'] == 0 for a in profile['arenas'].values()), profile['arenas']
        if output is not None:
            p = subprocess.run([str(work / 'sample.exe')], cwd=work, capture_output=True, text=True)
            assert p.returncode == 0 and p.stdout.strip() == output, (p.stdout, p.stderr)

    if case == 'functions':
        compile_file('u32 func511();\nu32 first() { return func511(); }\n' + functions(512) +
                     'const V = first();\ni64 main() { print(V + func400() + func0()); return 0; }',
                     '-o', 'sample.exe', output='911')
    elif case == 'methods':
        text = 'struct Many alias Many { u32 v; ' + ''.join(
            f'u32 method{i}() @expression {{ v + {i}; }}\n' for i in range(180)) + '};\n'
        compile_file(text + 'i64 main() { Many m = {3}; print(m.method179()); return 0; }',
                     '-o', 'sample.exe', output='182')
    elif case == 'types':
        # Forward value layout, independent tags/aliases, pointer cycles, and lazy LLVM target preparation.
        text = 'struct Outer alias Outer { struct T399 tail; A0 head; };\n' + structures(400)
        text += 'struct A399 { u64 wide; };\nstruct Node alias Node { Node* next; u32 value; };\n'
        compile_file(text + 'const W = size(Outer);\ni64 main() { Outer o = {{20},{22}}; struct A399 a = {7}; print(o.tail.value + o.head.value); print(W); print(size(struct A399)); print(a.wide); return 0; }',
                     '-o', 'sample.exe', output='42\n8\n8\n7')
    elif case == 'optimization':
        compile_file(functions(160, '@optimize(2)') + 'i64 main() { print(func159() + func0()); return 0; }',
                     '-o', 'sample.exe', output='159')
    elif case == 'prefix':
        (work / 'many.hult').write_text(functions(180) + structures(180), encoding='utf-8')
        (work / 'cache').mkdir()
        text = '''include "many.hult";
        @comptime if (func179() == 179) { const A = size(A179); }
        @comptime if (size(A179) == A) { const B = (u32)42; }
        struct Later alias Later { A179 value; u64 other; };
        const L = size(Later);
        i64 main() { Later l = {{B},0}; print(l.value.value); print(L); return 0; }'''
        for _ in range(2):
            compile_file(text, '--header-cache', str(work / 'cache'), '-o', 'sample.exe', output='42\n16')
    elif case == 'duplicates':
        compile_file(functions(300) + 'u32 func299() { return 0; }\ni64 main() { return 0; }', '--check', error='duplicate function: func299')
        compile_file(structures(300) + 'struct T299 { u64 v; };\ni64 main() { return 0; }', '--check', error='duplicate struct: T299')
        compile_file(structures(300) + 'struct Extra alias A299 { u64 v; };\ni64 main() { return 0; }', '--check', error='duplicate struct alias: A299')
    elif case == 'cycle':
        compile_file(structures(300) + 'struct Left { struct Right x; };\nstruct Right { struct Left x; };\ni64 main() { return 0; }',
                     '--check', error='recursive struct value layout')
    elif case == 'large_check':
        # Cross the old fixed table size by a wide margin without requiring a large linker run.
        compile_file(functions(4096) + structures(2048) + 'i64 main() { A2047 a = {func4095()}; return 0; }', '--check')
    elif case == 'separate':
        header = ''.join(f'u32 func{i}();\n' for i in range(300)) + structures(300)
        (work / 'many.hult').write_text(header, encoding='utf-8')
        compile_file('include "many.hult";\n' + functions(300), '-c', '-o', 'library.obj')
        compile_file('include "many.hult";\ni64 main() { A299 a = {func299()}; print(a.value); return 0; }',
                     '--link', 'library.obj', '-o', 'sample.exe', output='299')
    else:
        raise AssertionError(case)
