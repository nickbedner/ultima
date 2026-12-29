"""Compare native symbol lookup by measuring actual LLVM IR generation."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import tempfile


def workloads():
    for count in (4, 120):
        text = ''
        for i in range(12):
            text += f'u32 use{i}(u32 sum) {{\n'
            text += ''.join(f'u32 v{j} = sum + {j};\n' for j in range(count))
            text += ''.join(f'sum += v{j % count};\n' for j in range(130))
            text += 'return sum; }\n'
        yield f'locals_{count}', text + 'i64 main() { return 0; }\n'
    for count in (4, 100):
        text = ''.join(f'u32 helper{i}(u32 x) {{ return x + {i}; }}\n' for i in range(count))
        for i in range(12):
            text += f'u32 use{i}(u32 x) {{\n'
            text += ''.join(f'x = helper{j % count}(x);\n' for j in range(180))
            text += 'return x; }\n'
        yield f'functions_{count}', text + 'i64 main() { return 0; }\n'
    text = ''.join(f'global u32 G{i} = {i};\n' for i in range(180))
    for i in range(12):
        text += f'u32 use{i}(u32 x) {{\n'
        text += ''.join(f'x += G{j};\n' for j in range(180))
        text += 'return x; }\n'
    yield 'globals_180', text + 'i64 main() { return 0; }\n'
    text = ''.join(f'struct Tag{i} alias Alias{i} {{ u32 value; }};\n' for i in range(96))
    for i in range(12):
        text += f'u32 use{i}(Alias{95-i}* a) {{ u32 x = 0;\n'
        text += 'x += a->value;\n' * 180
        text += 'return x; }\n'
    yield 'types_96', text + 'i64 main() { return 0; }\n'


def measure(compiler, source, work):
    p = subprocess.run([str(compiler), '--no-token-dump', '--profile-compile=json', '-c',
                        str(source), '-o', str(work/'sample.obj')],
                       cwd=work, capture_output=True, text=True)
    if p.returncode:
        raise RuntimeError(p.stderr + p.stdout[-1000:])
    return next(json.loads(line) for line in p.stderr.splitlines()
                if line.startswith('{"version":1,"kind":"compile_profile"'))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('compiler', type=Path)
    parser.add_argument('--baseline', type=Path)
    parser.add_argument('--repeats', type=int, default=11)
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error('--repeats must be positive')
    compilers = {'new': args.compiler.resolve()}
    if args.baseline:
        compilers = {'baseline': args.baseline.resolve(), **compilers}
    results = []
    with tempfile.TemporaryDirectory(prefix='ultima-backend-symbol-bench-') as directory:
        work = Path(directory)
        for name, text in workloads():
            source = work / (name + '.ult')
            source.write_text(text, encoding='utf-8')
            samples = {key: [] for key in compilers}
            for compiler in compilers.values():
                measure(compiler, source, work)
            for i in range(args.repeats):
                for key in (list(compilers) if i % 2 == 0 else list(reversed(compilers))):
                    samples[key].append(measure(compilers[key], source, work))
            for key, values in samples.items():
                results.append({'workload': name, 'compiler': key,
                    'total_ms': statistics.median(p['total_ms'] for p in values),
                    'ir_ms': statistics.median(p['stages']['ir_generation']['ms'] for p in values),
                    'prepare_ms': statistics.median(p['stages']['prepare']['ms'] for p in values)})
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        for r in results:
            print(f"{r['workload']:18} {r['compiler']:8} total {r['total_ms']:8.3f} ms  IR {r['ir_ms']:8.3f} ms  prepare {r['prepare_ms']:8.3f} ms")


if __name__ == '__main__':
    main()
