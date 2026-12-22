#!/usr/bin/env python3
"""Measure native Ultima optimization levels without third-party packages."""
import argparse
from pathlib import Path
import random
import statistics
import subprocess
import tempfile
import time


def timed(command, work):
    start = time.perf_counter()
    process = subprocess.run(command, cwd=work, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, check=True)
    return (time.perf_counter() - start) * 1000, process.stdout


def benchmark(compiler, source, work, repeats, runs):
    levels = ["default", "-Odev", "-O0", "-O1", "-O2", "-O3", "-Os", "-Oz"]
    compile_times = {level: [] for level in levels}
    run_times = {level: [] for level in levels}
    objects = {level: work / (level + ".obj") for level in levels}
    programs = {level: work / (level + ".exe") for level in levels}
    opts = {level: [] if level == "default" else [level] for level in levels}
    for i in range(repeats):
        order = levels[:]
        random.Random(i).shuffle(order)
        for level in order:
            elapsed, _ = timed([compiler, *opts[level], "-c", source,
                                "-o", objects[level]], work)
            compile_times[level].append(elapsed)
    for level in levels:
        timed([compiler, *opts[level], source, "-o", programs[level]], work)
    expected = None
    for i in range(runs):
        order = levels[:]
        random.Random(i + 100).shuffle(order)
        for level in order:
            elapsed, output = timed([programs[level]], work)
            if expected is None:
                expected = output
            elif expected != output:
                raise RuntimeError(f"{source.name}: differing output at {level}")
            run_times[level].append(elapsed)
    print(f"\n{source.name}: {expected.decode().strip()}")
    print(f"{'level':<10} {'compile ms':>12} {'object B':>10} {'exe B':>10} {'run ms':>12}")
    for level in levels:
        print(f"{level:<10} {statistics.median(compile_times[level]):12.2f} "
              f"{objects[level].stat().st_size:10d} {programs[level].stat().st_size:10d} "
              f"{statistics.median(run_times[level]):12.2f}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler", type=Path)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--runs", type=int, default=3)
    args = parser.parse_args()
    if args.repeats < 1 or args.runs < 1:
        parser.error("repeat and run counts must be positive")
    root = Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix="ultima-opt-") as directory:
        work = Path(directory)
        for name in ("benchmark.ult", "benchmark_array.ult"):
            benchmark(args.compiler.resolve(), root / "examples" / "optimization" / name,
                      work, args.repeats, args.runs)


if __name__ == "__main__":
    main()
