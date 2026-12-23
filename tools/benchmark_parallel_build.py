"""Measure end-to-end serial/parallel executable builds, cold and warm."""
import argparse
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('driver', type=Path)
parser.add_argument('--units', type=int, default=16)
parser.add_argument('--jobs', type=int, nargs='+', default=[1, 2, 4, 8])
parser.add_argument('--repeats', type=int, default=5)
parser.add_argument('--level', choices=['Odev','O0','O1','O2','O3','Os','Oz'], default='Odev')
parser.add_argument('--persistent-workers', action='store_true', help='Measure bounded multi-request compiler processes')
parser.add_argument('--link-cache-stamp', type=Path, help='Caller-managed implicit native toolchain fingerprint')
parser.add_argument('--link-cache-dependencies', action='store_true', help='Measure automatic ELF/COFF LLD dependency validation')
args = parser.parse_args()
stamp = args.link_cache_stamp.resolve() if args.link_cache_stamp else None
if args.link_cache_dependencies and stamp is None: parser.error('--link-cache-dependencies requires --link-cache-stamp')
if stamp is not None and not stamp.is_file(): parser.error('link cache stamp must be an existing file')
if not 1 <= args.units <= 128 or args.repeats < 1 or any(not 1 <= j <= 64 for j in args.jobs):
    parser.error('units must be 1..128, jobs 1..64, repeats positive')
driver = args.driver.resolve()
with tempfile.TemporaryDirectory(prefix='ultima-parallel-benchmark-') as directory:
    work = Path(directory)
    units = []
    declarations = []
    for i in range(args.units):
        name = f'unit_{i}.ult'
        units.append(name)
        declarations.append(f'u32 calculate_{i}(u32 v);')
        # Large enough to exercise compiler work rather than only startup.
        body = ''.join(f'  v = v * (u32){2*k+1} + (u32){k};\n' for k in range(1, 201))
        (work / name).write_text(f'u32 calculate_{i}(u32 v) {{\n{body}  return v;\n}}\n')
    (work / 'main.ult').write_text('\n'.join(declarations) + '\ni64 main() {\n  u32 v = 1;\n' +
        ''.join(f'  v = calculate_{i}(v);\n' for i in range(args.units)) + '  print(v);\n  return 0;\n}\n')
    value = 1
    for _ in units:
        for k in range(1, 201):
            value = (value*(2*k+1)+k) & 0xffffffff
    cache = work / 'cache'
    output = work / 'program.exe'

    def sample(jobs, cached, link_cached=False):
        command = [str(driver), '-'+args.level, '-j', str(jobs), '-o', str(output), 'main.ult', *units]
        if args.persistent_workers:
            command.append('--persistent-workers')
        if cached:
            command += ['--object-cache', str(cache), '--object-cache-stats']
        if link_cached:
            command += ['--link-cache', str(work / 'link-cache'), '--link-cache-stamp', str(stamp)]
            if args.link_cache_dependencies:
                command.append('--link-cache-dependencies')
        start = time.perf_counter()
        p = subprocess.run(command, cwd=work, capture_output=True, text=True, timeout=180)
        elapsed = (time.perf_counter()-start)*1000
        if p.returncode:
            raise RuntimeError(p.stdout[-3000:]+'\n'+p.stderr[-3000:])
        p2 = subprocess.run([str(output)], cwd=work, capture_output=True, text=True, timeout=20)
        if p2.returncode or p2.stdout.strip() != str(value):
            raise RuntimeError(f'Unexpected output: {p2.stdout!r} {p2.stderr!r}')
        return elapsed, p.stderr.count('Object cache: hit'), p.stderr.count('Object cache: miss, stored'), 'Link cache: hit' in p.stdout

    print('Worker mode:', 'dynamic bounded persistent workers' if args.persistent_workers else 'one process per unit')
    for j in args.jobs:
        uncached = [sample(j, False)[0] for _ in range(args.repeats)]
        cold, warm, warm_link = [], [], []
        for _ in range(args.repeats):
            if cache.exists(): shutil.rmtree(cache)
            t, hits, stored, _ = sample(j, True)
            if hits or stored != len(units)+1: raise RuntimeError('Expected a cold cache for every unit')
            cold.append(t)
            t, hits, _, _ = sample(j, True)
            if hits != len(units)+1: raise RuntimeError('Expected warm hits for every unit')
            warm.append(t)
            if stamp is not None:
                if (work / 'link-cache').exists(): shutil.rmtree(work / 'link-cache')
                sample(j, True, True)  # Publish a fresh link record.
                t, hits, _, link_hit = sample(j, True, True)
                if not link_hit or hits != len(units)+1: raise RuntimeError('Expected warm object and link hits')
                warm_link.append(t)
        print(f'jobs={j:2}  uncached={statistics.median(uncached):8.2f} ms  cold={statistics.median(cold):8.2f} ms  warm={statistics.median(warm):8.2f} ms' +
              (f'  warm link={statistics.median(warm_link):8.2f} ms' if warm_link else ''))
