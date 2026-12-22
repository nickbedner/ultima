# Native parallel builds

`UltimaBuild` is a companion executable built by the same CMake presets as
`Ultima`. It schedules independent `.ult` translation units using separate
compiler processes, then links their native objects into one executable.
There is no shared frontend or LLVM context between workers.

```powershell
UltimaBuild -Odev -j 8 --object-cache build/object-cache -o game.exe main.ult physics.ult graphics.ult audio.ult
```

Run from your project directory. The output directory and the cache's parent
must already exist. Use headers (`.hult`) containing declarations to share
interfaces, and define each externally visible function/global in exactly one
translation unit. Exactly one unit must define `i64 main()`. Do not pass a
source separately if it is already included as a unity-build implementation.

## Options

- `-j N`: maximum concurrent compiler processes, 1 to 64. Default is the
  lesser of eight and the reported logical processor count. `-j 1` is serial.
- `--persistent-workers`: opt in to bounded multi-request compiler processes.
  See [Persistent worker scheduling](#persistent-worker-scheduling).
- `-o path`: required final executable path.
- `-Odev`, `-O0`, `-O1`, `-O2`, `-O3`, `-Os`, `-Oz`, `--cpu name`, and
  `--features list`: forwarded to all workers. Redundant token dumps are
  suppressed for build-driver workers.
- `--object-cache directory` and `--object-cache-stats`: forward the existing
  opt-in object cache to all workers. Unchanged units can restore objects,
  while changed units recompile. Existing cache eligibility rules apply,
  including bypass for inline or naked assembly.
- `--header-cache directory` and `--header-cache-stats`: forward the existing
  optional header cache. Create the header-cache directory first.
- `--link path` and `--library name`: repeatable inputs to the final native
  link, in their command-line order. External C sources are compiled by Clang
  during that final link, not by the parallel worker pool.
- `--runtime-source`: link the runtime source instead of its precompiled object.
- `-g`: emit native debug information, forwarding the flag to all workers
  and the final link. Windows links automatically publish a PDB using LLD;
  macOS still requires external debug linking. See [Native debug information](debug-info.md).
- `--lto`: use full LLVM LTO at `-O2` (default) or `-O3`. Workers emit
  bitcode and the driver selects LLD. See [LTO](lto.md).
- `--lto=thin`: use ThinLTO instead, with the selected `-j` backend job limit.
  Optional `--thinlto-cache directory` enables LLD backend object caching.
- `--link-cache directory` and `--link-cache-stamp file`: enable optional
  incremental linking. Both options are required together. See
  [Incremental linking](#incremental-linking) for the toolchain stamp contract.
- `--compiler path`: explicitly override the configured Ultima executable,
  for testing or use with another compatible local build. The override must
  understand the same CLI and match the configured runtime and native ABI.

`UltimaBuild` is an executable-build command, not an object-only or check-only
command. The existing single-unit `Ultima` interface is unchanged. It remains
available for per-unit dependency files, profiling, and custom build systems.

## Scheduling and publication

Each worker receives its own object filename in a unique staging directory
beside the requested executable. Workers keep the original working directory,
so relative includes and object-cache fingerprints behave as in ordinary
compilation. When any worker exits successfully, another unit can start
without waiting for the oldest worker. Input order determines the final link
order, not completion order. The linker runs once after all workers succeed,
unless an enabled incremental link record validates the existing output.

On an observed compilation failure, no more workers are launched; already
running workers are reaped before cleanup. No link is attempted. A failed
link also leaves the previous executable untouched. A successful link is
published by same-filesystem replacement of the final executable. Existing
non-executable files, directories, and symbolic links are refused as output
paths, and known source, linker-input, compiler and runtime aliases are
rejected. Use a dedicated output directory. The driver assumes inputs and
toolchains remain stable throughout a build, and does not protect against
hostile concurrent filesystem modifications.

Separate invocations can share a cache and working directory. Use distinct
final output paths; simultaneous builds of the same destination are not
coordinated (the last successful publication can win). Child diagnostics are
streamed to the parent's console and may interleave. A forced termination can
leave a staging directory behind; it is safe to remove after its workers have
stopped. Normal success and failure clean up the driver's temporary objects.

## Persistent worker scheduling

```powershell
UltimaBuild -Odev --persistent-workers -j 8 --object-cache build/object-cache -o game.exe main.ult physics.ult graphics.ult audio.ult
```

The default remains one compiler process per unit. With this option, a worker
compiles up to eight independent requests before retiring. The driver dispatches
one unit at a time to available workers and immediately assigns another unit when
it observes a successful completion, without waiting for a preassigned batch.
A worker that reaches its request limit is shut down and replaced if work remains.
Each request creates fresh compilation arenas, parser and semantic contexts,
LLVM context, module, target machine and object-cache request. Process startup
and LLVM target registration are reused; profiling and diagnostics are reset.

The private, versioned protocol uses length-prefixed request files and sequenced
completion records in the private staging directory. Files are published by
rename after closing and polled with a short sleep when idle. Diagnostics remain
on stdout/stderr. Idle workers detect the loss of their parent process.
A failed request or unexpected worker exit stops new dispatch; already-running
requests are drained and the previous executable is preserved. The compiler
cannot recover from a fatal diagnostic within a process. Workers do not persist
across builds, and custom compiler overrides must implement the matching private
live-worker protocol. The old private batch entry point remains for compatibility.
PGO, LTO, debug and cache flags are forwarded unchanged.

The driver reports how many compiler processes it launched. To measure the
trade-off, run the existing benchmark twice with identical arguments, once
with and once without `--persistent-workers`. The option is also available
on the benchmark script. No performance improvement is assumed from process
count alone.

## Incremental linking

```powershell
UltimaBuild -Odev -j 8 --object-cache build/object-cache --link-cache build/link-cache --link-cache-stamp build/native-toolchain.stamp -o game.exe main.ult physics.ult graphics.ult
```

Create the stamp file before enabling this mode. **The stamp is a build-system
contract, not an automatically discovered SDK fingerprint.** Its contents must
change whenever an implicit link input changes: linker or C driver installation,
startup objects, default system libraries, SDK, compiler configuration files,
linker plugins, or libraries/dependencies referenced inside native object or
archive directives. A build system can write a version or digest of the complete
pinned native toolchain/dependency manifest. For a manually managed installation,
update the file after every toolchain or implicit dependency change. If you cannot
track these inputs, leave incremental linking disabled. Do not use a constant
stamp across toolchain upgrades. A missing/unreadable stamp causes a normal link.

Once all workers succeed, the driver hashes the ordered native object contents,
precompiled runtime contents, and explicit relocatable objects or regular
archives supplied through `--link`. It also hashes the stamp contents, working
directory, requested output path, process environment, and the configured C
driver's path, identity, size and timestamps. The C driver itself is not fully
content-hashed; its installation is also covered by the stamp. No environment
strings are written to disk. Paths and the order of explicit link inputs matter.
For PGO, the key additionally includes the instrumentation/profile-use mode and
the indexed profile content digest and path. The stamp must cover the configured
compiler-rt profiling runtime as well as the usual implicit linker inputs.
Keep the profile unchanged throughout the build. See [PGO caching](pgo.md#incremental-pgo-builds).
The staging filenames do not participate in the key. For LTO builds,
the ordered worker bitcode contents replace native object contents and the
link fingerprint includes the LTO mode and optimization level.

A matching 104-byte `.ulc` record validates both the request and the SHA-256
digest of the existing executable. Windows debug link records use a distinct
request key and a combined digest of the executable and PDB. A hit skips the
linker and does not rewrite either file. Missing or modified output, changed inputs, or an invalid record
cause a normal link. Cache records are published atomically after a successful
staged executable publication. Failed builds do not replace a successful output
or publish a new record. If inputs change during linking, the record is not
published; as before, inputs must remain stable during a build. Cache failures
are nonfatal. The records are checksummed, not authenticated; use a trusted
local cache directory. No executable bytes are saved in the link cache, so a
missing executable is relinked rather than restored.

The first version bypasses reuse for `--runtime-source`, external C sources,
`--library` options, thin archives, linker scripts, shared libraries, and
unrecognized file formats. This avoids silently assuming untracked dependencies
are unchanged. An explicit self-contained regular `.a`/`.lib` archive is eligible
subject to the stamp contract. The link cache is independent of `--object-cache`;
using both skips more work. Statistics are printed when link caching is enabled:
`Link cache: hit`, `miss`, `stored`, `not stored`, or `bypass`. Cache directories
are local, are not automatically evicted, and can be deleted when not in use.
Use distinct final output paths for simultaneous builds.

## Scope and limits

This is a bounded local process scheduler, not a project-file format, remote
build system or dependency-graph scheduler. Every invocation schedules the
supplied source list, including object-cache hits. By default it relinks. Source
changes during a build are not supported. Native OS command-line/path limits
still apply, in particular to very large Windows link commands. The first
implementation does not use linker response files or capture per-worker logs.
The CMake toolchain provides the native Clang driver and the prebuilt runtime.

## Benchmarking

```powershell
python tools/benchmark_parallel_build.py path/to/UltimaBuild.exe --units 16 --jobs 1 2 4 8 --repeats 5
```

The benchmark generates independent translation units and measures complete
executable builds with caching off, cold caches, and warm caches. It validates
program output on every sample and reports medians, not speedup guarantees.
Add `--link-cache-stamp path/to/stamp` to compare warm object-cache builds with
warm object-plus-link-cache builds under the same toolchain stamp contract.
