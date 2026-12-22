# Instrumentation-based profile-guided optimization

PGO is an optional release-build mode. It records execution counts during a
representative workload and feeds those counts back to Clang's LLVM IR optimizer.
It does not change Ultima source syntax, or enable fast math or relaxed checks.
`--profile-compile` is unrelated: that option measures compiler timings.

## Train and rebuild (PowerShell)

Run from the same source directory and keep the translation-unit path spelling,
optimization level, LTO mode, CPU settings, and sources consistent across both builds.
Use the `llvm-profdata` installed with the configured Clang, and ensure its
compiler-rt profiling runtime is installed.

```powershell
UltimaBuild -O3 --profile-generate -j 8 -o game-training.exe main.ult physics.ult
$env:LLVM_PROFILE_FILE = "game-%m-%p.profraw"
.\game-training.exe
# Repeat with representative gameplay scenarios, exiting normally each time.
llvm-profdata merge -o game.profdata (Get-ChildItem -Name game-*.profraw)
llvm-profdata show --all-functions --counts game.profdata
Remove-Item Env:LLVM_PROFILE_FILE
UltimaBuild -O3 --profile-use game.profdata -j 8 -o game.exe main.ult physics.ult
```

Delete old raw profiles before starting a new training session. `%p` is the
process ID and `%m` distinguishes instrumented binaries. Avoid overwriting old
training data inadvertently; the profile runtime may merge counts in files
that already exist. Raw profiles are written on normal process exit; abnormal
termination can lose counts. The instrumented program has overhead and is not
intended for final performance measurements. Atomic counter updates are
requested to support multithreaded training; join worker threads and exit
normally before collecting the files.

On POSIX, set `LLVM_PROFILE_FILE='game-%m-%p.profraw'` in the environment of
each training run, then use `llvm-profdata merge -o game.profdata game-*.profraw`.

The single-unit driver supports the same flags:

```text
Ultima -O2 --profile-generate main.ult -o training.exe
Ultima -O2 --profile-use game.profdata main.ult -o game.exe
```

For manual separate compilation, `Ultima -c --profile-generate` emits native
instrumented objects. Link these with the matching Clang's `-fprofile-generate`
option and the ordinary Ultima runtime object. For `-c --profile-use file`, link
normally without `-fprofile-generate`. The profile-use build introduces no
instrumentation runtime dependency of its own. All Ultima translation units in
one training build should use the same options; external C or native objects
are not instrumented by Ultima's worker flags.

## PGO with full LTO or ThinLTO

Select the same LTO mode for training and profile use. For example, in
PowerShell:

```powershell
UltimaBuild -O3 --lto=thin --profile-generate -j 8 -o game-training.exe main.ult physics.ult
$env:LLVM_PROFILE_FILE = "game-%m-%p.profraw"
.\game-training.exe
llvm-profdata merge -o game.profdata (Get-ChildItem -Name game-*.profraw)
Remove-Item Env:LLVM_PROFILE_FILE
UltimaBuild -O3 --lto=thin --profile-use game.profdata --thinlto-cache build/backend-cache -j 8 -o game.exe main.ult physics.ult
```

Replace `--lto=thin` with `--lto` and omit `--thinlto-cache` to use full LTO.
Clang and LLD must be compatible with Ultima's LLVM library. With `-c`, either
mode emits bitcode (use `.obj` or `.o` filenames). When linking manually,
use the matching Clang/LLD with the corresponding `-flto=full` or
`-flto=thin`, `-fuse-ld=lld`, and the selected optimization level. Add
`-fprofile-generate` only when linking instrumented bitcode. The usual native
runtime and native link inputs still apply. `--lto` requires `-c` for the
single-unit compiler; use `UltimaBuild` for executable builds.

ThinLTO's linker-managed backend cache is supported, including profile-use
builds: Clang incorporates profile annotations into summarized bitcode,
which LLD uses for its own cache keys. Ultima's object and executable link
caches also support both PGO modes. Keep the indexed profile and toolchain
stable throughout a build, and retrain when changing LTO mode.
Do not mix old training data from different configurations. Debug metadata
can be requested with `-g`, subject to the existing debug-link restrictions.

## Implementation and boundaries

* PGO defaults to `-O2`, accepts `-O2` and `-O3`, and supports `-g` subject to
  the existing native debug-link restrictions. The external Clang must be
  compatible with the bitcode emitted by Ultima's LLVM library.
* Ultima emits verified, unoptimized LLVM bitcode into a private staging
  directory, with explicit target CPU/feature attributes and a unique source
  identifier per compilation unit. The configured Clang applies IR-level
  instrumentation or profile-use optimization before generating a native
  object or pre-link LTO bitcode (including a module summary for ThinLTO).
  With PGO the Clang pipeline owns pre-link optimization; Ultima does not
  first run its separate LLVM optimization pipeline. Temporary inputs are removed and the object is replaced only on
  success. On POSIX the generated objects use PIC.
* Full LTO and ThinLTO are supported, including the optional LLD ThinLTO
  backend cache. Object caching and incremental linking support PGO. Header
  caching and dependency files still work. PGO generation, profile use, native
  output, full LTO and ThinLTO use distinct request keys.
* Inline/naked assembly and explicit `@optimize(N)` are excluded from PGO
  units, just as in the initial LTO implementation; compile such units
  normally and link their native objects. `@inline`, `@noinline`, and `@cpu`
  continue to be expressed through the normal LLVM attributes. Do not use
  `CCC_OVERRIDE_OPTIONS` for PGO builds. Default Clang configuration files
  are disabled for the external PGO compilation and link commands.
* Missing or unreadable profile files are rejected. LLVM diagnoses invalid
  indexed profile formats. A structurally valid but stale or incomplete
  profile may only supply useful data for a subset of functions; inspect
  Clang warnings and regenerate profiles after source or toolchain changes.
* The compilation timing report includes the external optimization and code
  generation together in object generation. There is no claim of improved
  application performance without a representative benchmark.
* The current VS Code launch provider does not accept PGO build options;
  use the CLI and an externally built executable for debugging if desired.

PGO currently uses an additional Clang process per compilation unit. The
normal non-PGO compiler and build driver remain unchanged.

## Incremental PGO builds

The object cache hashes the indexed profile's full contents (not timestamps),
its path, PGO mode (atomic instrumentation or profile use), and existing
optimization, target, debug and LTO settings. PGO also fingerprints the configured
Clang's local file identity, size and timestamps, plus the process environment,
as in ThinLTO. A toolchain replacement that preserves all identity metadata
is unsupported. Keep compiler and profile inputs stable during a build.

```powershell
UltimaBuild -O3 --lto=thin --profile-use game.profdata --object-cache build/objects --thinlto-cache build/backend-cache --link-cache build/links --link-cache-stamp build/toolchain.stamp -j 8 -o game.exe main.ult physics.ult
```

The link-cache stamp must cover the native linker, SDK, implicit libraries,
Clang/LLD and the compiler-rt profiling runtime (for training builds). See
[incremental linking](parallel-build.md#incremental-linking). A profile is a
code-generation input, not a native linker object, and is not added to source
header depfiles. Build systems using depfiles should separately depend on the
profile. Link keys include the PGO mode and profile digest even if resulting
object bytes happen to match.

Cache lookups and publication revalidate the profile. UltimaBuild fingerprints
it before starting workers and checks again after compilation and before final
publication; a detected change aborts the build without replacing the previous
executable. This is not a filesystem snapshot or lock: do not modify or replace
profiles during builds (including replacing and restoring their original bytes).
An individual object compile that detects a changed profile will not store it
under the stale cache key. Existing cache eligibility restrictions still apply.
Successful cached compilations do not replay earlier Clang profile warnings.
Inspect a cold build when diagnosing stale training data.

## Measuring PGO

Use the [engine-kernel benchmark suite](engine-benchmarks.md) for reproducible native, LTO and PGO comparisons with held-out inputs and independent checksums.
