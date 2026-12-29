"""Compare aggregate member lookup on synthetic compiler workloads."""
import argparse
import json
from pathlib import Path
import statistics
import subprocess
import tempfile


def workloads():
    for count in (4, 64):
        fields = ','.join(f'field{i}' for i in range(count))
        text = f'struct Wide alias Wide {{ u32 {fields}; }};\n'
        for i in range(12):
            text += f'u32 use{i}(Wide* a) {{ u32 sum = 0;\n'
            text += ''.join(f'sum += a->field{count - 1 - j % min(4, count)};\n' for j in range(180))
            text += 'return sum; }\n'
        yield f'fields_{count}', text + 'i64 main() { return 0; }\n'
    for count in (4, 100):
        text = 'struct Item alias Item { u32 x;\n'
        text += ''.join(f'u32 method{i}() @expression {{ x + {i}; }}\n' for i in range(count))
        text += '};\n'
        for i in range(12):
            text += f'u32 use{i}(Item* a) {{ u32 sum = 0;\n'
            text += ''.join(f'sum += a->method{count - 1 - j % min(4,count)}();\n' for j in range(180))
            text += 'return sum; }\n'
        yield f'methods_{count}', text + 'i64 main() { return 0; }\n'
    for count in (4, 256):
        text = 'enum E : u16 { ' + ','.join(f'M{i}' for i in range(count)) + ' };\n'
        for i in range(12):
            text += f'u32 use{i}(u32 sum) {{\n'
            text += ''.join(f'sum += (u32)E.M{count - 1 - j % min(4,count)};\n' for j in range(180))
            text += 'return sum; }\n'
        yield f'enum_{count}', text + 'i64 main() { return 0; }\n'
    text = 'struct T alias T { u32 x; ' + ''.join(f'const C{i} = {{{i}}};' for i in range(64)) + ' };\n'
    text += 'u32 read(T a) { return a.x; }\n'
    for i in range(12):
        text += f'u32 use{i}(u32 sum) {{\n'
        text += ''.join(f'sum += read(T.C{63 - j % 4});\n' for j in range(180))
        text += 'return sum; }\n'
    yield 'constants_64', text + 'i64 main() { return 0; }\n'


def measure(compiler, source, work):
    p = subprocess.run([str(compiler), '-Odev', '--check', '--profile-compile=json', str(source)],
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
    with tempfile.TemporaryDirectory(prefix='ultima-symbol-bench-') as directory:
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
                    'semantic_ms': statistics.median(p['stages']['semantic']['ms'] for p in values),
                    'parse_ms': statistics.median(p['stages']['parse']['ms'] for p in values),
                    'semantic_storage': values[-1]['arenas']['semantic_nodes'],
                    'frame_storage': values[-1]['arenas']['semantic_frames']})
    if args.json:
        print(json.dumps(results, indent=2))
    else:
        for r in results:
            print(f"{r['workload']:18} {r['compiler']:8} total {r['total_ms']:8.3f} ms  semantic {r['semantic_ms']:8.3f} ms  parse {r['parse_ms']:8.3f} ms")
            print(f"  semantic arena: {r['semantic_storage']['requested_bytes']} requested bytes, {r['semantic_storage']['peak_bytes']} peak bytes")


if __name__ == '__main__':
    main()
