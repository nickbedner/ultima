#!/usr/bin/env python3
"""Deterministic, multi-unit engine-kernel benchmarks for UltimaBuild."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import random
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'examples' / 'engine_benchmarks'
MASK = 0xffffffff
WORKLOADS = ('entities', 'terrain', 'physics', 'audio', 'dispatch', 'pool')
# Train each profile at the same level and LTO mode as its consumer.
CONFIGS = {
    'O2': ('-O2',), 'O3': ('-O3',),
    'full': ('-O3', '--lto'), 'thin': ('-O3', '--lto=thin'),
    'pgo': ('-O3',), 'full-pgo': ('-O3', '--lto'),
    'thin-pgo': ('-O3', '--lto=thin'),
}
TRAIN = (49, 50, 51)  # ASCII '1', '2', '3'
TEST = (55, 56)       # held-out ASCII '7', '8'


def mix(x):
    x = ((x ^ (x >> 13)) * 1664525 + 1013904223) & MASK
    return x ^ (x >> 16)


def reference(name, seed, rounds):
    """Independent integer oracle; FP kernels use exact binary-fraction units."""
    if name == 'entities':
        items = [[x & 65535, (x >> 16) & 31, 1 + (x & 127)]
                 for x in (mix(seed + i) for i in range(2048))]
        for step in range(rounds):
            for e in items:
                if e[2] > 1:
                    e[0] = (e[0] + e[1]) & 65535
                    e[2] -= int(((e[0] ^ step) & 31) == 0)
                else:
                    e[1], e[2] = mix(e[0] + step + seed) & 31, 128
        return sum(p + v * 17 + h * 31 for p, v, h in items) & MASK
    if name == 'terrain':
        total = 0
        for y in range(rounds):
            for x in range(4096):
                h = 4 * (mix(seed + (x >> 3) + y * 8191) & 1023)
                h += 2 * (mix(seed + (x >> 1) + y * 4099) & 255)
                h += mix(seed + x + y * 2053) & 63
                total += h * (3 if h > 2600 else 1)
        return total & MASK
    if name == 'physics':
        # Position units 1/32, velocity units 1/8, timestep 1/4.
        # All operations in the Ultima kernel are exactly representable f32.
        positions, velocities = [], []
        for i in range(2048):
            x = mix(seed + i)
            positions.append((x & 255) * 4)
            velocities.append(((x >> 8) & 31) - 16)
        for _ in range(rounds):
            for i in range(2048):
                v = velocities[i] - 1
                p = positions[i] + v
                if p < 0:
                    p, v = 0, 16
                positions[i] = p
                velocities[i] = min(32, max(-32, v))
        return sum(p * 8 + (v + 32) * 32 for p, v in zip(positions, velocities)) & MASK
    if name == 'audio':
        xs = [mix(seed + i) for i in range(1024)]
        left = [(x & 255) - 128 for x in xs]
        right = [((x >> 8) & 255) - 128 for x in xs]
        total = 0
        for step in range(rounds):
            for i in range(1024):
                # Weighted samples in units of 1/512.
                sample = 3 * left[(i + step) & 1023] + 2 * right[(i + 3 * step) & 1023]
                total += min(512, max(-512, sample)) + 512
        return total & MASK
    if name == 'dispatch':
        value = seed
        for step in range(rounds):
            for i in range(4096):
                if (i + seed + step) & 31 == 0:
                    value = (mix(value) + 19) & MASK
                else:
                    value = ((value * 3) ^ (value >> 7)) & MASK
        return value
    if name == 'pool':
        next_slot, slots, values = list(range(1, 1025)), [1024]*1024, [0]*1024
        head, state, total = 0, seed, 0
        for _ in range(rounds):
            for _ in range(4096):
                state = mix(state)
                slot = state & 1023
                index = slots[slot]
                if index == 1024:
                    if head != 1024:
                        index, head = head, next_slot[head]
                        slots[slot], values[index] = index, state
                else:
                    total += values[index]
                    slots[slot], next_slot[index], head = 1024, head, index
        return (total + head) & MASK
    raise ValueError(name)


def prepare(work, name, rounds):
    work.mkdir()
    for filename in ('shared.hult', 'mix.ult', name + '.ult'):
        shutil.copyfile(SOURCE / filename, work / filename)
    (work / 'main.ult').write_text(
        'include "shared.hult";\nextern i32 getchar();\ni64 main() {\n'
        '  i32 input = getchar();\n  if (input < 48 || input > 57) { return 1; }\n'
        f'  print(workload((u32)input, {rounds}));\n  return 0;\n}}\n', encoding='utf-8')
    return ['main.ult', name + '.ult', 'mix.ult']


def command(args, cwd, env, timeout, data=None):
    start = time.perf_counter()
    p = subprocess.run([str(a) for a in args], cwd=cwd, env=env, input=data,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
    ms = (time.perf_counter() - start) * 1000
    if p.returncode:
        raise RuntimeError(f'Command failed ({p.returncode}): {args!r}\n'
                           + (p.stdout[-4000:] + p.stderr[-4000:]).decode(errors='replace'))
    return p, ms


def checked_run(binary, work, env, timeout, seed, expected):
    p, ms = command([binary], work, env, timeout, bytes([seed]))
    if p.stdout.split() != [str(expected).encode()]:
        raise RuntimeError(f'{binary.name}: seed {seed}: expected {expected}, got {p.stdout!r}')
    return ms


def benchmark(args, root):
    env = dict(os.environ)
    # Training runs override this variable in their private environments.
    env.pop('LLVM_PROFILE_FILE', None)
    if env.get('CCC_OVERRIDE_OPTIONS'):
        raise RuntimeError('Unset CCC_OVERRIDE_OPTIONS before benchmarking')
    has_pgo = any('pgo' in c for c in args.configs)
    profdata = args.profdata
    if has_pgo:
        if not profdata:
            raise RuntimeError('Specify --profdata with llvm-profdata matching your Clang')
        profdata = str(Path(profdata).resolve()) if Path(profdata).is_file() else shutil.which(profdata)
        if not profdata:
            raise RuntimeError('llvm-profdata executable not found')
        command([profdata, '--version'], root, env, args.timeout)
    report = {'schema': 1, 'driver': str(args.driver), 'compiler': str(args.compiler) if args.compiler else None,
              'platform': platform.platform(), 'rounds': args.rounds, 'jobs': args.jobs,
              'repeats': args.repeats, 'train_runs_per_seed': args.train_runs,
              'training_seeds': list(TRAIN), 'test_seeds': list(TEST),
              'configs': list(args.configs), 'profdata': profdata, 'workloads': {}}
    for name in args.workloads:
        work = root / name
        units = prepare(work, name, args.rounds)
        seeds = TEST + (TRAIN if has_pgo else ())
        expected = {seed: reference(name, seed, args.rounds) for seed in seeds}
        rec = {'checksums': expected, 'sources_sha256': {p.name: hashlib.sha256(p.read_bytes()).hexdigest()
               for p in sorted(work.glob('*.ult')) + [work / 'shared.hult']}, 'builds': {}}
        report['workloads'][name] = rec
        prefix = [args.driver] + (['--compiler', args.compiler] if args.compiler else []) + ['-j', str(args.jobs)]
        binaries = {}
        # Any unexpected instrumentation in a release binary is a failure.
        release_raw = work / "unexpected-profiles"
        release_raw.mkdir()
        release_env = dict(env, LLVM_PROFILE_FILE=str(release_raw / "run-%m-%p.profraw"))
        for config in args.configs:
            flags = list(CONFIGS[config])
            binary = work / (config + '.exe')
            entry = {'flags': list(flags), 'profile_use': 'pgo' in config, 'samples_ms': [], 'training_run_ms': [], 'training_build_ms': None,
                     'profile_merge_ms': None, 'profile_bytes': None}
            rec['builds'][config] = entry
            if 'pgo' in config:
                training = work / (config + '-training.exe')
                profile = work / (config + '.profdata')
                raw_dir = work / (config + '-raw')
                raw_dir.mkdir()
                _, entry['training_build_ms'] = command(prefix + flags + ['--profile-generate', '-o', training] + units, work, env, args.timeout)
                for seed in TRAIN:
                    for run in range(args.train_runs):
                        # A fresh directory per run prevents accidental merging with stale files.
                        raw = raw_dir / f'{seed}-{run}'
                        raw.mkdir()
                        train_env = dict(env, LLVM_PROFILE_FILE=str(raw / 'run-%m-%p.profraw'))
                        entry['training_run_ms'].append(checked_run(training, work, train_env, args.timeout, seed, expected[seed]))
                        if not any(p.stat().st_size for p in raw.glob('*.profraw')):
                            raise RuntimeError('Instrumented execution did not produce a raw profile')
                raw_files = sorted(raw_dir.rglob('*.profraw'))
                _, entry['profile_merge_ms'] = command([profdata, 'merge', '-o', profile, *raw_files], work, env, args.timeout)
                entry['profile_bytes'] = profile.stat().st_size
                flags += ['--profile-use', str(profile)]
            p, entry['build_ms'] = command(prefix + flags + ['-o', binary] + units, work, env, args.timeout)
            entry['executable_bytes'] = binary.stat().st_size
            # Preserve warnings (including stale/incomplete profiles) in the report.
            entry['build_stderr'] = p.stderr.decode(errors='replace')
            if entry['build_stderr'].strip():
                print(f'{name}/{config}: compiler stderr: {entry["build_stderr"][-1500:]}', file=sys.stderr)
            binaries[config] = binary
        # Warm each configuration on every held-out input; exclude these timings.
        for config, binary in binaries.items():
            for seed in TEST:
                checked_run(binary, work, release_env, args.timeout, seed, expected[seed])
        rng = random.Random(0)
        for _ in range(args.repeats):
            order = list(args.configs)
            rng.shuffle(order)
            for config in order:
                samples = [checked_run(binaries[config], work, release_env, args.timeout, seed, expected[seed]) for seed in TEST]
                rec['builds'][config]['samples_ms'].append(samples)
        if any(release_raw.iterdir()):
            raise RuntimeError("A measured release binary unexpectedly emitted a profiling file")
        for config, entry in rec['builds'].items():
            totals = [sum(sample) for sample in entry['samples_ms']]
            entry['median_pair_ms'] = statistics.median(totals)
            entry['min_pair_ms'], entry['max_pair_ms'] = min(totals), max(totals)
        for config, entry in rec['builds'].items():
            baseline = rec['builds'].get('O3')
            entry['speedup_vs_O3'] = (baseline['median_pair_ms'] / entry['median_pair_ms']) if baseline else None
            print(f'{name:10} {config:9} runtime(pair)={entry["median_pair_ms"]:9.3f} ms  '
                  f'build={entry["build_ms"]:9.2f} ms  exe={entry["executable_bytes"]:9} B' +
                  (f'  vs O3={entry["speedup_vs_O3"]:.3f}x' if baseline else ''), file=sys.stderr if args.json else sys.stdout)
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('driver', type=Path)
    parser.add_argument('--compiler', type=Path, help='Override Ultima compiler executable')
    parser.add_argument('--profdata', help='Matching llvm-profdata executable (required for PGO)')
    parser.add_argument('--workloads', nargs='+', choices=WORKLOADS, default=list(WORKLOADS))
    parser.add_argument('--configs', nargs='+', choices=CONFIGS, default=list(CONFIGS))
    parser.add_argument('--rounds', type=int, default=256)
    parser.add_argument('--repeats', type=int, default=7)
    parser.add_argument('--train-runs', type=int, default=1, help='Training runs per input seed')
    parser.add_argument('--jobs', type=int, default=4)
    parser.add_argument('--timeout', type=float, default=180, help='Per-process timeout in seconds')
    parser.add_argument('--json', action='store_true', help='Emit raw samples and metadata as JSON on stdout')
    args = parser.parse_args(argv)
    if not (1 <= args.rounds <= 10000 and 1 <= args.repeats <= 100 and 1 <= args.train_runs <= 20 and
            1 <= args.jobs <= 64 and args.timeout > 0):
        parser.error('rounds 1..10000, repeats 1..100, train-runs 1..20, jobs 1..64, timeout positive')
    if len(set(args.workloads)) != len(args.workloads) or len(set(args.configs)) != len(args.configs):
        parser.error('workload and configuration selections must not contain duplicates')
    args.driver = args.driver.resolve()
    if args.compiler:
        args.compiler = args.compiler.resolve()
    if not args.driver.is_file() or (args.compiler and not args.compiler.is_file()):
        parser.error('driver and compiler must be existing executable paths')
    with tempfile.TemporaryDirectory(prefix='ultima engine benchmark ') as folder:
        report = benchmark(args, Path(folder))
    if args.json:
        print(json.dumps(report, indent=2))
    return 0


if __name__ == '__main__':
    sys.exit(main())
