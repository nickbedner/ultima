# Engine-kernel optimization benchmarks

`tools/benchmark_engine_pgo.py` compares ordinary optimization, LTO and PGO on six
small deterministic kernels, each built as three Ultima translation units with
an included header. This is a synthetic workload suite, not a benchmark of a
complete game engine or a claim that PGO is always faster.

| Workload | Operations per round | Focus |
|---|---:|---|
| entities | 2,048 | Array-of-struct updates, hot/cold branches |
| terrain | 4,096 | Three-scale integer lattice hashing and thresholding (not a full noise/meshing pipeline) |
| physics | 2,048 | Single-precision gravity, floor collision, velocity clamping (not a physics solver) |
| audio | 1,024 | Two-channel sample mixing, clamping and checksum (not realtime audio I/O) |
| dispatch | 4,096 | Skewed indirect callback selection |
| pool | 4,096 | Fixed-capacity free-list allocation/release churn (not a system allocator) |

## Run on Windows or Linux

Use a built `UltimaBuild` and the matching LLVM toolchain, including LLD,
compiler-rt's profile runtime and `llvm-profdata`. The driver must be built
with the matching compiler configuration. From the repository root:

```powershell
python tools/benchmark_engine_pgo.py path/to/UltimaBuild.exe --profdata path/to/llvm-profdata.exe --jobs 8 --rounds 256 --repeats 7
```

The default compares seven configurations: `O2`, `O3`, `full`, `thin`, `pgo`,
`full-pgo` and `thin-pgo`. The last five use `-O3`, with the corresponding
LTO and/or profile-use flags. Each PGO configuration is trained separately
at its own optimization level and LTO mode. For a smaller experiment:

```powershell
python tools/benchmark_engine_pgo.py path/to/UltimaBuild.exe --profdata path/to/llvm-profdata.exe --workloads entities dispatch --configs O3 thin thin-pgo --rounds 512 --repeats 11
```

No `llvm-profdata` is necessary for configurations without PGO. Use
`--compiler path/to/Ultima.exe` if the driver cannot find its usual compiler.
Add `--json` to export raw samples, executable sizes, compilation and training
costs, profile sizes, checksums, source hashes, options and platform metadata.
In PowerShell, redirect stdout to a file; human progress summaries go to stderr.

```powershell
python tools/benchmark_engine_pgo.py path/to/UltimaBuild.exe --profdata path/to/llvm-profdata.exe --json > engine-results.json
```

## Methodology

* All configurations use identical source files and round counts. The source
  paths stay fixed across training and profile use; raw profiles live in new
  directories for each training run. No object, link or backend cache flags
  are passed: reported build times are uncached and include process startup
  and native linking. Only one build per configuration is measured.
* Training uses input digits `1`, `2`, `3`; warmup and timed runs use held-out
  digits `7`, `8`. The program reads a digit at runtime via `getchar` so seed
  values are not compiler constants. The inputs are distinct, not a substitute
  for real gameplay distributions. `--train-runs` controls repeats per seed.
* Each sample sums the elapsed wall-clock time of two separately launched
  processes (one per held-out input), including initialization, printing and
  startup. Each executable is warmed up first. Configurations are shuffled in
  a fixed reproducible order per repetition to reduce ordering bias. Reported
  results are median pair time, min/max, and speedup versus `O3` if selected.
* Every training, warmup and measured execution must produce the correct
  independent Python checksum. Physics and audio reference calculations use
  integer units for exactly representable binary fractions. The runner fails
  on wrong checksums, missing profiles, nonzero exit or timeout, and on an
  unexpected raw profile from a release executable. Checksums are regression
  signals, not proof of program equivalence.
* Instrumented execution, profile merging and training build times are reported
  separately in JSON, not included in release execution speed. Do not compare
  training execution against optimized binaries as a performance result.
* Increase `--rounds` until process startup is negligible compared to execution
  (the Python oracle also becomes slower). Use several repetitions, minimize
  other system activity, compare on the same machine/toolchain, and inspect
  the dispersion and compiler warnings before interpreting small differences.
  Executable bytes include format overhead and are not just machine-code bytes.
* The suite uses baseline CPU settings, single-threaded kernels, and no fast
  math. It does not measure GPU work, real asset loading, allocator syscalls,
  cache-hit compilation, or game-engine thread scaling. All build artifacts and
  profiles are removed on completion; JSON contains the results.

The CTest smoke cases validate output rather than asserting a performance
threshold. They are not performance measurements.
