#!/usr/bin/env python3
"""Collect comparable Ultima compilation profiles, without running generated programs."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import random
import re
import shutil
import statistics
import subprocess
import sys
import tempfile
import time


MODES = ('check', 'object', 'executable', 'header-cold', 'header-warm',
         'object-miss', 'object-hit')
LEVELS = ('Odev', 'O0', 'O1', 'O2', 'O3', 'Os', 'Oz')
STAGES = ('source_read', 'token_dump', 'parse', 'semantic', 'prepare',
          'ir_generation', 'optimization', 'verification', 'object_generation',
          'backend_cleanup', 'dependency_file', 'link')
DETAIL = ('comptime', 'target_setup')
HEADER_STATS = re.compile(r'^Header token cache: (\d+) hits, (\d+) misses, (\d+) writes$', re.M)


def sha256(path):
    with path.open('rb') as stream:
        digest = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def create_workloads(work, root):
    # Both compilers read identical copies from identical source paths.
    shutil.copytree(root / 'lib', work / 'lib')
    sources = {
        'tiny': 'i64 main() { print(42); return 0; }\n',
        'parser': ''.join(
            f'u32 transform{i}(u32 value) {{\n' + '  value = value * 3 + 1;\n' * 80
            + '  return value;\n}\n' for i in range(6))
            + 'i64 main() { print(transform5(42)); return 0; }\n',
        'comptime': (root / 'examples/compile_profile/comptime.ult').read_text(encoding='utf-8'),
        'vector': '''include "lib/vector_math.hult";
vec3 update(vec3 position, vec3 velocity, f32 dt) {
  return position + normalize(velocity) * dt;
}
i64 main() { vec3 p = update(vec3(0), vec3(1, 0, 0), 2); print(p.x); return 0; }
''',
        'math': '''include "lib/math.hult";
vec4 transform(vec3 position, f32 angle) {
  mat4 world = translate(vec3(10, 0, 0));
  world *= rotate_y(angle);
  return world * vec4(position.x, position.y, position.z, 1);
}
i64 main() { vec4 p = transform(vec3(1, 2, 3), 0); print(p.x); return 0; }
''',
    }
    for name, text in sources.items():
        (work / (name + '.ult')).write_bytes(text.encode('utf-8'))
    return tuple(sources)


def profile_record(stderr, mode):
    records = [json.loads(line) for line in stderr.splitlines()
               if line.startswith('{"version":1,"kind":"compile_profile"')]
    if len(records) != 1:
        raise RuntimeError('Expected exactly one compilation profile: ' + stderr[-2000:])
    record = records[0]
    if record.get('mode') != mode:
        raise RuntimeError('Unexpected compilation profile mode')
    def duration(value):
        if not isinstance(value, (float, int)) or not math.isfinite(value) or value < 0:
            raise RuntimeError('Invalid profile duration')
    duration(record['total_ms'])
    for group, names in (('stages', STAGES), ('detail', DETAIL)):
        for name in names:
            item = record[group][name]
            duration(item['ms'])
            if type(item['calls']) is not int or item['calls'] < 0:
                raise RuntimeError('Invalid profile call count')
    return record


def invoke(compiler, work, source, level, scenario, output, cache, timeout):
    mode = ('check' if scenario.startswith('header-') else
            'object' if scenario.startswith('object-') else scenario)
    command = [str(compiler), '-' + level, '--no-token-dump', '--profile-compile=json']
    if mode == 'check':
        command.append('--check')
    elif mode == 'object':
        command.extend(['-c', '-o', str(output)])
    else:
        command.extend(['-o', str(output)])
    if scenario.startswith('header-'):
        command.extend(['--header-cache', str(cache), '--header-cache-stats'])
    if scenario.startswith('object-'):
        command.extend(['--object-cache', str(cache)])
    command.append(str(source))
    output.unlink(missing_ok=True)
    start = time.perf_counter_ns()
    process = subprocess.run(command, cwd=work, capture_output=True, text=True,
                             encoding='utf-8', errors='replace', timeout=timeout)
    elapsed = (time.perf_counter_ns() - start) / 1e6
    if process.returncode:
        raise RuntimeError(f'{source.name} {scenario}: compiler exit {process.returncode}\n'
                           + process.stderr[-4000:])
    profile = profile_record(process.stderr, mode)
    profile['process_ms'] = elapsed
    if mode != 'check':
        if not output.is_file() or output.stat().st_size == 0:
            raise RuntimeError('Compiler produced no output artifact')
        profile['output_bytes'] = output.stat().st_size
    if scenario.startswith('header-'):
        matches = HEADER_STATS.findall(process.stderr)
        if len(matches) != 1:
            raise RuntimeError('Missing or ambiguous header cache statistics')
        hits, misses, writes = map(int, matches[0])
        if scenario == 'header-cold' and not (hits == 0 and misses > 0 and writes == misses):
            raise RuntimeError(f'Expected cold header cache, got {matches[0]}')
        if scenario == 'header-warm' and not (hits > 0 and misses == writes == 0):
            raise RuntimeError(f'Expected warm header cache, got {matches[0]}')
        profile['header_cache'] = dict(hits=hits, misses=misses, writes=writes)
    if scenario.startswith('object-'):
        expected = scenario[7:]
        state = profile.get('object_cache', {})
        if state.get('status') != expected or (expected == 'miss' and not state.get('stored')):
            raise RuntimeError(f'Expected object cache {expected}, got {state}')
        if expected == 'hit' and any(profile['stages'][s]['calls'] for s in
                                     ('parse', 'semantic', 'ir_generation', 'object_generation')):
            raise RuntimeError('Object cache hit unexpectedly compiled source')
    elif 'object_cache' in profile:
        raise RuntimeError('Object cache unexpectedly enabled')
    return profile


def sample(compiler, work, source, level, scenario, directory, timeout):
    # Unique cache directories guarantee logical cache misses, not cold OS pages.
    directory.mkdir()
    cache = directory / 'cache'
    cache.mkdir()
    output = directory / ('bench.exe' if scenario == 'executable' else 'bench.obj')
    expected_hash = None
    if scenario in ('header-warm', 'object-hit'):
        seed = 'header-cold' if scenario == 'header-warm' else 'object-miss'
        invoke(compiler, work, source, level, seed, output, cache, timeout)
        if scenario == 'object-hit':
            expected_hash = sha256(output)
    result = invoke(compiler, work, source, level, scenario, output, cache, timeout)
    if expected_hash is not None and sha256(output) != expected_hash:
        raise RuntimeError('Cached object differs from the object used to populate the cache')
    shutil.rmtree(directory)
    return result


def distribution(values):
    median = statistics.median(values)
    return dict(median=median, min=min(values), max=max(values),
                mad=statistics.median(abs(value - median) for value in values))


def summarize(samples):
    return dict(process_ms=distribution([r['process_ms'] for r in samples]),
                compiler_ms=distribution([r['total_ms'] for r in samples]),
                stages_ms={name: distribution([r['stages'][name]['ms'] for r in samples])
                           for name in STAGES},
                detail_ms={name: distribution([r['detail'][name]['ms'] for r in samples])
                           for name in DETAIL},
                arenas={name: {metric: distribution([r['arenas'][name][metric] for r in samples])
                               for metric in ('requested_bytes', 'mapped_bytes', 'peak_bytes', 'live_bytes')}
                        for name in samples[0].get('arenas', {})})


def compare_metric(before, after):
    """Describe observed distributions; overlapping ranges are not a statistical test."""
    a, b = before['median'], after['median']
    return dict(baseline=before, candidate=after,
                speedup=a / b if a > 0 and b > 0 else None,
                change_percent=(b / a - 1) * 100 if a > 0 else None,
                ranges_overlap=max(before['min'], after['min']) <= min(before['max'], after['max']))


def compare_rows(before, after):
    if (before['workload'], before['mode']) != (after['workload'], after['mode']):
        raise ValueError('Cannot compare different workload/scenario pairs')
    a, b = before['summary'], after['summary']
    process = compare_metric(a['process_ms'], b['process_ms'])
    row = dict(workload=before['workload'], mode=before['mode'],
               baseline_ms=a['process_ms']['median'], candidate_ms=b['process_ms']['median'],
               speedup=process['speedup'], process_ms=process,
               compiler_ms=compare_metric(a['compiler_ms'], b['compiler_ms']))
    for group in ('stages_ms', 'detail_ms'):
        row[group] = {name: compare_metric(a[group][name], b[group][name]) for name in a[group]}
    # Compare only common arena categories; never sum peaks across stages.
    row['arenas'] = {name: {metric: compare_metric(a['arenas'][name][metric], b['arenas'][name][metric])
                           for metric in sorted(a['arenas'][name].keys() & b['arenas'][name].keys())}
                     for name in sorted(a['arenas'].keys() & b['arenas'].keys())}
    row['baseline_only_arenas'] = sorted(a['arenas'].keys() - b['arenas'].keys())
    row['candidate_only_arenas'] = sorted(b['arenas'].keys() - a['arenas'].keys())
    return row


def compare_results(report):
    groups = {'baseline': {}, 'candidate': {}}
    for row in report['results']:
        key = row['workload'], row['mode']
        group = groups[row['compiler']]
        if key in group:
            raise ValueError('Duplicate workload/scenario pair: ' + str(key))
        group[key] = row
    if not groups['baseline'] or groups['baseline'].keys() != groups['candidate'].keys():
        raise ValueError('Reports must contain identical workload/scenario pairs')
    report['comparisons'] = [compare_rows(before, groups['candidate'][key])
                             for key, before in groups['baseline'].items()]
    for row in report['comparisons']:
        process = row['process_ms']
        ratio = process['speedup']
        text = f'{ratio:.3f}x' if ratio is not None else 'n/a'
        overlap = 'ranges overlap' if process['ranges_overlap'] else 'ranges disjoint'
        print(f'{row["workload"]:10} {row["mode"]:14} {row["baseline_ms"]:9.3f} -> '
              f'{row["candidate_ms"]:9.3f} ms ({text}; {overlap})')
        for group in ('stages_ms', 'detail_ms'):
            for name, metric in row[group].items():
                a, b = metric['baseline']['median'], metric['candidate']['median']
                if a > 0 or b > 0:
                    print(f'  {name:22} {a:9.3f} -> {b:9.3f} ms')
    print('Observed ranges only; no statistical significance or pass/fail threshold implied.')


def compare_saved_reports(before, after):
    """Recompute comparisons from raw samples in two compatible saved reports."""
    keys = ('version', 'platform', 'machine', 'python', 'logical_cpus', 'level',
            'repeats', 'warmups', 'order_seed', 'inputs')
    for key in keys:
        if key not in before or key not in after or before[key] != after[key]:
            raise ValueError('Incompatible saved reports: ' + key)
    if before['version'] != 1:
        raise ValueError('Unsupported saved report version')
    report = {key: before[key] for key in keys}
    report.update(comparison_kind='separate_runs', compilers={}, results=[])
    for label, source in (('baseline', before), ('candidate', after)):
        report['compilers'][label] = source['compilers']['candidate']
        for row in source['results']:
            if row['compiler'] != 'candidate':
                continue
            samples = row['samples']
            if len(samples) != source['repeats'] or not samples:
                raise ValueError('Unexpected sample count in saved report')
            # Do not trust precomputed summaries in a saved file.
            report['results'].append(dict(compiler=label, workload=row['workload'],
                                          mode=row['mode'], summary=summarize(samples), samples=samples))
    compare_results(report)
    print('Separate runs: matching metadata cannot establish identical machine load or toolchains.')
    return report


def write_report(output, report):
    # Same-directory temporary and replace: failures never truncate a prior report.
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode='w', encoding='utf-8', dir=output.parent,
                                     prefix=output.name + '.', delete=False) as stream:
        temporary = Path(stream.name)
    try:
        temporary.write_text(json.dumps(report, indent=2, allow_nan=False) + '\n', encoding='utf-8')
        temporary.replace(output)
    finally:
        temporary.unlink(missing_ok=True)
    print(f'Report: {output}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('compiler', type=Path, nargs='?')
    parser.add_argument('--compare-reports', type=Path, nargs=2, metavar=('BASELINE', 'CANDIDATE'),
                        help='compare two previously saved reports without compiling')
    parser.add_argument('--baseline', type=Path, help='compare a second compiler on the same inputs')
    parser.add_argument('--repeats', type=int, default=5)
    parser.add_argument('--warmups', type=int, default=1)
    parser.add_argument('--level', choices=LEVELS, default='O2')
    parser.add_argument('--modes', nargs='+', choices=MODES, default=list(MODES))
    parser.add_argument('--workloads', nargs='+', choices=('tiny', 'parser', 'comptime', 'vector', 'math'))
    parser.add_argument('--timeout', type=float, default=180)
    parser.add_argument('--output', type=Path, required=True, help='JSON report, replaced only after success')
    args = parser.parse_args()
    if args.compare_reports:
        if args.compiler or args.baseline:
            parser.error('--compare-reports cannot be combined with compiler executables')
        paths = [path.resolve(strict=True) for path in args.compare_reports]
        output = args.output.resolve()
        if output in paths or (output.exists() and any(os.path.samefile(output, path) for path in paths)):
            parser.error('comparison output must not overwrite an input report')
        before, after = (json.loads(path.read_text(encoding='utf-8')) for path in paths)
        write_report(output, compare_saved_reports(before, after))
        return
    if args.compiler is None:
        parser.error('a compiler executable or --compare-reports is required')
    if args.repeats < 1 or args.warmups < 0 or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error('positive repeats and timeout, nonnegative warmups required')
    compilers = {'candidate': args.compiler.resolve(strict=True)}
    if args.baseline:
        compilers = {'baseline': args.baseline.resolve(strict=True), **compilers}
    output = args.output.resolve()
    if output in compilers.values():
        parser.error('report must not overwrite a compiler executable')
    root = Path(__file__).resolve().parents[1]
    report = dict(version=1, platform=platform.platform(), machine=platform.machine(),
                  python=platform.python_version(), logical_cpus=os.cpu_count(),
                  level=args.level, repeats=args.repeats,
                  warmups=args.warmups, order_seed=175, compilers={
                      key: dict(path=str(path), sha256=sha256(path)) for key, path in compilers.items()},
                  results=[])
    with tempfile.TemporaryDirectory(prefix='ultima-pipeline-bench-') as temp:
        work = Path(temp)
        names = create_workloads(work, root)
        report['inputs'] = {p.relative_to(work).as_posix(): sha256(p)
                            for p in sorted(work.rglob('*')) if p.is_file()}
        # Cache scenarios are restricted to representative inputs. Header cases
        # require actual includes; object cases cover a small and a math unit.
        cases = [(name, mode) for name in names if not args.workloads or name in args.workloads
                 for mode in MODES if mode in args.modes
                 and (not mode.startswith('header-') or name in ('vector', 'math'))
                 and (not mode.startswith('object-') or name in ('tiny', 'math'))]
        if not cases:
            parser.error('no applicable workload/mode combinations')
        jobs = [(key, name, mode) for name, mode in cases for key in compilers]
        records = {job: [] for job in jobs}
        rng = random.Random(175)
        counter = 0
        for repetition in range(-args.warmups, args.repeats):
            ordered = list(jobs)
            rng.shuffle(ordered)
            for key, name, mode in ordered:
                counter += 1
                result = sample(compilers[key], work, work / (name + '.ult'), args.level,
                                mode, work / f'run-{counter}', args.timeout)
                if repetition >= 0:
                    records[key, name, mode].append(result)
            print(f'Completed round {repetition + 1} of {args.repeats}' if repetition >= 0
                  else 'Completed warmup round', flush=True)
        for key, name, mode in jobs:
            values = records[key, name, mode]
            row = dict(compiler=key, workload=name, mode=mode, summary=summarize(values), samples=values)
            report['results'].append(row)
            timing = row['summary']['process_ms']
            print(f'{key:10} {name:10} {mode:14} {timing["median"]:9.3f} ms '
                  f'(MAD {timing["mad"]:.3f})')
        if args.baseline:
            report['comparison_kind'] = 'interleaved'
            compare_results(report)
    write_report(output, report)


if __name__ == '__main__':
    try:
        main()
    except (OSError, RuntimeError, ValueError, KeyError, subprocess.SubprocessError) as error:
        print(f'Benchmark failed: {error}', file=sys.stderr)
        raise SystemExit(1)
