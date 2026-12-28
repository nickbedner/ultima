# Compilation performance baseline

`tools/benchmark_pipeline.py` measures compilation, not the execution speed of
compiled programs. It complements the existing specialized compiler arena,
cache, symbol, optimizer and engine-kernel benchmarks rather than replacing them.

## VS Code

Select **Ultima - Release** as the CMake configure preset and **Ultima - Compilation
Benchmark** as the build preset, then build. Python 3.8 or newer is required.
The `ultima_compile_benchmark` target is opt-in and is also available in other
configurations with Python installed. It does not run with an ordinary build
or with `ultima_check`.

The default report is `build-release/compile-baseline-Release.json`. Save a
copy before another run replaces it. The output panel displays process-time
medians and median absolute deviations (MAD). The report retains every sample,
including individual compiler stage timings, call counts, compile-time steps,
cache information and arena measurements.

## Workloads and scenarios

Five small, deterministic inputs cover startup, repetitive parsing, compile-time
execution, vector-only imports and the full mathematics library. The default
runs 23 applicable workload/scenario pairs at `-O2`, with one unrecorded warmup
round and five recorded rounds:

- `check`: no LLVM IR or native output (ABI queries may still require LLVM).
- `object`: uncached compile to a native object, no executable link.
- `executable`: uncached compile and link; the executable is not run.
- `header-cold` / `header-warm`: frontend checks with empty or prepopulated
  token caches, on the vector and full-math workloads.
- `object-miss` / `object-hit`: native object cache population and restoration,
  on the tiny and full-math workloads.

Each cache sample uses its own temporary directory. Cache population for warm
samples is outside the timed interval. The compiler must report the expected
cache status; cached object bytes must match the corresponding seed output.
Cold here means cold *Ultima cache*, not cold operating-system file cache.
All invocations disable token dumping. Each compile runs in a new process;
persistent workers and parallel build throughput are separate benchmarks.

## Compare compiler builds

Keep the previous compiler executable and its matching LLVM runtime/toolchain
available in a separate directory, then run:

```powershell
python tools/benchmark_pipeline.py build-release/Ultima.exe --baseline path/to/old/Ultima.exe --repeats 9 --output comparison.json
```

For a smaller frontend-only experiment:

```powershell
python tools/benchmark_pipeline.py build-release/Ultima.exe --modes check header-cold header-warm --output frontend.json
```

Both executables receive the same copies of all inputs and the same library
headers, with fixed source paths throughout the experiment. Jobs are shuffled
with a fixed seed. The report stores the compiler executable SHA-256, input
file hashes, platform, machine, logical CPU count, optimization level, and
sample counts. It does not fingerprint every external LLVM DLL or linker;
keep those versions and the machine configuration constant across comparisons.
Changing the library is deliberately a different workload fingerprint. Compare
reports only when their relevant inputs and settings match.

Process time includes startup, shutdown and pipe capture; compiler totals are
from the existing profile. `comptime` and `target_setup` are nested details,
not additive stages. Per-arena peak and cumulative mapped bytes are not process
RSS and must not be added to claim an overall peak. Inspect the full sample
distribution rather than interpreting differences within the measurement noise.
There are no machine-dependent pass/fail performance thresholds.

Keep the machine idle, use the same power profile, and save reports outside the
build directory if they need to survive a clean build. The generated files and
caches are removed automatically. A failed sample does not replace an earlier
report. The benchmark validates compile success and cache consistency; run the
native correctness suite separately.

Clean/incremental *compiler build* timing, process RSS, and persistent worker
throughput are not measured by this runner. They require separate measurements.

### Parser nominal declaration probe (Part 176)

`tools/benchmark_parser_nominal.c` isolates grammar work from semantic analysis,
LLVM, file reading and process startup. It generates 1,000 functions and parses
and disposes their ASTs repeatedly. Run it with modes `0` (long-name aliases and
updates), `1` (primitive declarations and updates), and `2` (enum, alias and
built-in enum declarations). The optional second argument is the repeat count
(default 60). The checksum validates the number of parsed statements.

On a POSIX shell with Clang, from the repository root:

```sh
clang -std=gnu2x -O2 -Iinclude tools/benchmark_parser_nominal.c src/frontend/*.c src/common/*.c -lm -o /tmp/ultima-parser-bench
/tmp/ultima-parser-bench 0 60
/tmp/ultima-parser-bench 1 60
/tmp/ultima-parser-bench 2 60
```

Copy the identical benchmark source into the preceding checkout and build it
with the same compiler and options. Alternate baseline and candidate run order
and compare medians of at least nine samples. Report CPU time for the parser
loop only; do not interpret it as end-to-end compiler wall time. Keep timing
thresholds out of correctness tests. Part 176 does not alter token kinds,
lexer cache format, or lexer source fingerprints.

### Semantic type-alias lookup (Part 177)

`tools/benchmark_semantic_aliases.c` creates 1,001 functions with local bindings
and ordinary calls. Each timed semantic analysis consumes a freshly parsed AST;
parsing and arena disposal are outside the timer. Modes 0, 1 and 2 contain zero,
12 scalar, and 256 scalar plus one enum alias, respectively. The optional second
argument is the repetition count (default 40). Analysis must succeed on every
iteration. No LLVM backend or linker is required.

```sh
clang -std=gnu2x -O2 -Iinclude tools/benchmark_semantic_aliases.c src/frontend/*.c src/semantic/*.c src/common/*.c -lm -o /tmp/ultima-semantic-bench
/tmp/ultima-semantic-bench 0 20
/tmp/ultima-semantic-bench 1 20
/tmp/ultima-semantic-bench 2 20
```

Build the identical benchmark in both checkouts using the same compiler and
flags. Alternate before/after order and compare multiple samples. In one Linux
Clang 17 -O2 run (seven samples per version, 20 analyses per sample), median
semantic CPU times in milliseconds were 43.093 / 48.497 (zero aliases),
46.542 / 45.208 (12 aliases), and 221.160 / 46.674 (257 aliases). The no-alias
control was noisy (ranges overlapped) and had a slower measured median; do not
claim an across-the-board improvement. The alias-heavy workload shows a clear
reduction. The index adds semantic arena storage at eight or more aliases; it
uses the existing index growth policy and is disposed with semantic storage.
No persistent cache or lexer changes are required. These figures are not
end-to-end compiler timings.

### Compile-time repeated aggregate initialization (Part 178)

`tools/benchmark_comptime_fill.c` measures CPU time between the existing
compile-time profile observer's begin/end notifications. It parses a fresh
AST for each analysis and checks the folded result and reports charged steps.
Modes 0, 1 and 2 fill a one-element scalar array, a 16,001-element scalar
array, and a 5,001-element record array (three scalar slots per record).
The second argument is the number of repetitions (default 200).

```sh
clang -std=gnu2x -O2 -Iinclude tools/benchmark_comptime_fill.c src/frontend/*.c src/semantic/*.c src/common/*.c -lm -o /tmp/ultima-comptime-fill
/tmp/ultima-comptime-fill 0 500
/tmp/ultima-comptime-fill 1 500
/tmp/ultima-comptime-fill 2 500
```

Compare identical sources and compiler flags in both checkouts, alternating
run order. In a Linux Clang 17 -O2 run with nine samples per version and 500
evaluations per sample, median evaluator CPU times (ms) were 2.706 / 2.754,
50.278 / 16.565, and 29.779 / 18.337 respectively. The small control is noisy
and essentially unchanged; the large arrays benefit from fewer copy calls.
Charged step totals were identical (5,000; 16,010,000; 15,020,500). This is
not a whole-compiler timing or a change to evaluator limits. The optimization
replicates only initialized, disjoint prefixes, with a bounded final copy;
initializer evaluation, slot charging and memory ownership are unchanged.

### Native type lowering (Part 179)

`tools/benchmark_native_types.c` measures repeated lowering of primitive,
nominal integer and SIMD types using the actual LLVM C API. It verifies each
returned handle against the warmed-up result. The modes 0, 1 and 2 exercise
scalar types, enum/distinct integer representations mixed with scalars, and
numeric SIMD/masks respectively. The second argument is the repetition count.
Use an LLVM development installation providing `llvm-config` and the C API:

```sh
clang $(llvm-config --cflags) -std=gnu2x -O2 -Iinclude -Isrc/backend \
  tools/benchmark_native_types.c src/backend/compiler_native_types.c \
  src/common/compiler_arena.c $(llvm-config --ldflags --libs core target --system-libs) \
  -o /tmp/ultima-native-types
/tmp/ultima-native-types 0 500000
/tmp/ultima-native-types 1 500000
/tmp/ultima-native-types 2 500000
```

Use the same benchmark source in both checkouts. In one Linux Clang 17 -O2
run using the LLVM 19 shared library, seven interleaved samples per version
(6,000,000 top-level calls per sample) yielded median CPU times in milliseconds
of 42.326 / 30.613 (scalar), 47.577 / 39.913 (nominal/mixed), and
90.508 / 78.831 (SIMD/masks). The nominal and SIMD samples had overlapping
ranges; these are local microbenchmarks, not whole-compiler speedups.
The optimization reuses the existing context-owned i32 and i64 handles,
uses specialized integer constructors for smaller types, and avoids nominal
representation checks for primitive types. No additional cache, arena
allocation or LLVM context lifetime is introduced. The existing native type
regression covers context isolation and all supported SIMD widths.

## Incremental compiler builds

The lexer cache fingerprint is a production `token.c` compile definition, not
a target-wide definition. Editing only `src/frontend/token.c` changes the
version and rebuilds the production lexer and the separate unversioned test
lexer; unrelated production objects keep their existing compile commands.
Edits to `include/token.h` still rebuild its actual dependents. The version
calculation and on-disk token-cache format are unchanged.

For a Ninja or Makefile build configured with `CMAKE_EXPORT_COMPILE_COMMANDS=ON`
and Python available, `lexer_build_definition_scope` checks the generated
compile database, including the current content fingerprint and unversioned
test lexer. It is included in the ordinary correctness suite. To inspect
incremental work, build once, edit a comment in `token.c`, then rebuild the
same target. Compare the number of compiled objects separately from CMake
regeneration and linking time. Restore the comment afterward.

## Cumulative comparison (Part 181)

The existing `--baseline` option now reports process and compiler totals,
individual stages, nested details and common per-arena counters. Each metric
contains both distributions, percentage change, speedup (null if either
median is zero), and a descriptive observed-range overlap flag. These flags
are not confidence intervals or a test of significance. Zero-duration stages
are not assigned infinite speedups. Arena categories missing on one side are
listed separately; no aggregate peak or overall speedup is calculated.

For VS Code, add `ULTIMA_BENCHMARK_BASELINE` to the active configure preset's
cache settings (or `cmake.configureSettings`), pointing to a preserved previous
Ultima executable with its matching toolchain and runtime still available.
Reconfigure, choose **Ultima - Compilation Benchmark**, and build. The paired
report is `build-release/compile-comparison-Release.json`; the original
baseline report is not overwritten. Remove or clear the cache setting to
resume ordinary single-compiler measurements.

If only saved reports are available, no compiler invocation is required:

```powershell
python tools/benchmark_pipeline.py --compare-reports old.json new.json --output comparison.json
```

The saved-report comparison requires identical report version, platform,
machine, Python version, CPU count, optimization level, repeat/warmup counts,
order seed, input hashes, and workload/scenario sets. It recomputes summaries
from the candidate samples of each input report and labels the result as
separate runs. Metadata equality cannot establish identical machine load or
external toolchains. Prefer the interleaved executable comparison when
possible. Input reports are never overwritten.

### Local cumulative frontend experiment

Part 175 versus Part 180, reconstructed compiler sources, Linux Clang 17
-O2, identical versioned lexer, identical inputs, nine interleaved samples
per compiler per case (162 measured samples total). The driver, parser,
semantic analyzer and profiler are real; an aborting native-backend test
substitute excludes ABI queries and all native output. Median process times
in milliseconds (not CPU times):

| Workload | Scenario | 175 | 180 |
|---|---|---:|---:|
| tiny | check | 3.308 | 3.355 |
| parser | check | 5.352 | 5.039 |
| comptime | check | 6.669 | 5.430 |
| vector | check | 5.210 | 5.408 |
| vector | header-cold | 6.017 | 6.868 |
| vector | header-warm | 4.735 | 5.000 |
| math | check | 16.726 | 15.104 |
| math | header-cold | 25.911 | 25.547 |
| math | header-warm | 17.822 | 14.714 |

All nine observed process-time ranges overlap. Results are mixed and do not
establish a cumulative speedup. Earlier targeted microbenchmarks measure
specific hot paths and must not be multiplied together. Native generation,
linking, object-cache scenarios, Windows/macOS and whole-process memory
remain unmeasured in this experiment. A final native regression run is still
required before ending the refactoring phase.
