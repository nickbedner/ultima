# Link-time optimization (LTO)

Full LLVM LTO is an explicit release-build option. It allows LLVM to optimize
across separately compiled Ultima translation units, including cross-unit
inlining, constant propagation and dead-code elimination. Ordinary builds are
unchanged. No fast-math flags or new language-level assumptions are enabled.

```powershell
UltimaBuild -O3 --lto -j 8 -o game.exe main.ult physics.ult graphics.ult
```

`--lto` defaults to `-O2` when no optimization level is specified. Only `-O2`
and `-O3` are accepted in this first version. It is not a fast development mode;
LTO shifts additional optimization and machine-code generation into linking.
Actual runtime, object size, and build time depend on the program and toolchain.

## Toolchain

Install a Clang driver and LLD linker compatible with the LLVM library used to
build Ultima, preferably from the same LLVM release. The build driver uses its
configured C compiler and passes `-flto=full -fuse-ld=lld` and the chosen `-O`
level. The platform's normal native SDK, startup objects and libraries must
still be installed. There is no silent fallback to non-LTO if LLD is unavailable
or cannot read the bitcode; a failed link preserves the last successful output.
Native x86-64 and ARM64 targets follow the existing native-only target policy.

## Compilation and linking

Each worker performs normal parsing, semantic checking, compile-time evaluation
and native data-layout selection. It runs `lto-pre-link<O2>` or
`lto-pre-link<O3>` via LLVM and writes the resulting module as LLVM bitcode,
not native instructions. LLD reads those modules together and emits native
machine code. The driver checks the worker files' bitcode magic before linking.

Custom build systems can use object-only compilation directly:

```powershell
Ultima -O3 -c --lto math.ult -o math.obj
Ultima -O3 -c --lto main.ult -o main.obj
clang -O3 -flto=full -fuse-ld=lld main.obj math.obj path/to/ultima-runtime.obj -o game.exe
```

On POSIX platforms also link `-lm`, as the ordinary Ultima driver does. Use
compatible CPU/feature settings across compilation units (especially when
passing vectors by value). `UltimaBuild` forwards a uniform set of settings to
all workers. LTO functions carry explicit target CPU/feature attributes;
`@cpu` functions retain their existing `noinline` boundary. Regular `@inline`
and `@noinline` are supported. Optimized user functions retain `no-builtins`.

The single-unit compiler accepts `--lto` only with `-c` (not `--check` or its
single-unit executable mode). Use `UltimaBuild` for LTO executables, even if
there is only one translation unit. Output extensions are not changed: a
`.obj` from `-c --lto` contains bitcode and requires an LTO-aware linker.
The existing precompiled runtime remains native, as do explicit native object
and archive inputs. External C sources supplied via `--link` or
`--runtime-source` are compiled by Clang with the LTO and optimization flags
in this mode, rather than with the ordinary unoptimized source-link defaults.

## Initial restrictions

Units containing inline assembly or naked assembly are rejected in LTO mode.
The existing native compiler protects naked functions from analysis of their
handwritten returns and protects volatile assembly from elimination in its
machine-code pipeline. Those safeguards have not yet been extended to a second
link-time optimization pipeline. Explicit per-function `@optimize(N)` is also
rejected, so the selected local optimization policy is not silently overridden
by LTO. To use these features in an LTO executable, compile the corresponding
units normally with `Ultima -c`, then pass their native objects with `--link`
to the driver, leaving those units out of the LTO source list. Use headers for
shared declarations. Such native code is opaque to link-time IR optimization.

Distributed LTO, LTO archives as direct bitcode inputs
with automatic dependency tracking, and a link-time pass tuning interface are
not implemented. External native library directives remain the responsibility
of the caller and linker. No cross-compilation is introduced.

## Caching

Object cache fingerprints distinguish bitcode from native objects and separate
`-O2` from `-O3`. Cache hits restore bitcode bytes and optional dependency files
just as for native objects. Incremental link caching accepts worker-produced
LLVM bitcode (raw or Darwin wrapper), hashes those bytes, and includes the
LTO mode and level in the link key. It uses the existing executable digest
and atomic publication checks. The user-managed toolchain stamp must cover
LLD, its LLVM backend and all other implicit dependencies. Existing bypass
rules apply to named libraries, external source and unrecognized link inputs.
The caches are trusted local storage, not a remote build protocol.

```powershell
UltimaBuild -O3 --lto -j 8 --object-cache build/objects --link-cache build/links --link-cache-stamp build/toolchain.stamp -o game.exe main.ult physics.ult
```

## ThinLTO

Use `--lto=thin` instead of `--lto` for summary-guided cross-module
optimization and parallel native backend compilation. Both accept `-O2`
(default) and `-O3`; conflicting modes are rejected. The same restrictions
on assembly and per-function `@optimize` apply. For example:

```powershell
UltimaBuild -O3 --lto=thin -j 8 --object-cache objects --thinlto-cache backend-cache -o game.exe main.ult physics.ult graphics.ult
```

The `-j` worker count also bounds LLD's ThinLTO backend parallelism. The
optional `--thinlto-cache directory` is valid only with `--lto=thin`; LLD
manages this directory and its pruning policy. Its parent must exist. This is
a separate cache from the Ultima object cache and executable link records.
An incremental link hit skips LLD altogether; it need not populate the backend
cache. Changed inputs can invalidate other modules' imported code, so a change
in one translation unit does not guarantee exactly one backend cache miss.
Keep the cache private and local to a trusted toolchain installation.

Workers run LLVM's `thinlto-pre-link<O2>` or `thinlto-pre-link<O3>` pipeline.
The LLVM C API's ordinary bitcode writer does not expose a summary writer.
On cache misses, Ultima passes its optimized bitcode to the configured Clang
using the minimal `-O0 -flto=thin` IR-input pipeline to emit the summary and
module hash. This is an additional process and minimal pass pipeline, not
another O2/O3 optimization. Default Clang configuration files are disabled
for this step, and `CCC_OVERRIDE_OPTIONS` is unsupported. Clang and LLD must
be compatible with the compiler's LLVM library; using the same LLVM release
is strongly recommended. Serialization failures preserve existing output and
clean up staging files. ThinLTO embeds a working-directory/source identifier
for module-local symbol identity. The bitcode is machine-local and may expose
source paths. No general LLVM cross-target build support is introduced.

The Ultima object cache separates native, full-LTO and ThinLTO entries and
includes configured Clang file identity/metadata and environment for ThinLTO
serialization. As with the existing LLVM identity policy, keep toolchain files
and their dependent libraries stable during a build. Clear local object and
backend caches if manually replacing dependent toolchain components without
changing the main binaries. Incremental link records include the ThinLTO mode,
optimization level and worker count; maintain the existing toolchain stamp.
Backend cache location does not change the executable fingerprint.

Manual builds can also use `Ultima -O3 -c --lto=thin source.ult -o source.obj`
and link the resulting `.obj` files using the matching Clang/LLD with
`-flto=thin -fuse-ld=lld`. Use `.obj` or `.o` for link inputs: passing a `.bc`
filename to Clang may cause it to recompile IR rather than passing bitcode
straight to LLD. Use the appropriate platform linker flags to configure its
backend cache and jobs. The usual native runtime and link inputs still apply.

## Verification

CTest registers real-Ultima object, cache, rejection, cross-unit, CPU-dispatch,
incremental-link and failure tests, plus native Clang worker/LLD tests on POSIX.
Link tests skip with CTest return code 77 only when a standalone Clang/LLD LTO
probe fails. A failure to compile or link actual Ultima bitcode after that probe
succeeds is a test failure, not a skip.

## Debug information with LTO

Use `-g` with either LTO mode at `-O2` or `-O3`. Debug metadata is finalized
before the pre-link passes, preserved by bitcode serialization and lowered at
the final link. On Windows the driver publishes a companion PDB. Debug and
non-debug cache keys remain distinct. Cross-module inlining and elimination
can limit stepping and variable availability. The ordinary LTO restrictions
remain in force; see [Native debug information](debug-info.md).

## Profile-guided optimization with LTO

Both LTO modes support `--profile-generate` and `--profile-use file`.
Clang performs PGO and the corresponding pre-link pipeline together.
Ultima object and executable link caches support both PGO modes;
LLD-managed ThinLTO backend caching is also supported. Train and rebuild with
the same LTO mode, target settings and optimization level. See
[Profile-guided optimization](pgo.md#pgo-with-full-lto-or-thinlto).
