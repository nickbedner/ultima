# Incremental object compilation

Ultima can optionally reuse native object files for unchanged compilation units.

```powershell
Ultima -Odev -c math.ult -o math.obj --object-cache build/object-cache --object-cache-stats --depfile math.d
```

The cache directory is created if its parent exists. The option is restricted to
object compilation (`-c`, without `--check`). It does not cache executable linking
or automatically schedule a project build by itself. The companion
[UltimaBuild driver](parallel-build.md) forwards this option to parallel workers.
Existing invocations that omit
`--object-cache` behave as before. Cache I/O is best effort: a missing, unreadable,
invalid, or unwritable entry falls back to normal compilation.

## Cache identity and invalidation

The SHA-256 request fingerprint covers the root source bytes, source path,
working directory, optimization level, native target triple, explicit CPU and
feature settings, and the effective CPU name/features when using `--cpu native`.
It also covers the loaded compiler executable's contents and file identity, and
local filesystem metadata (identity, size, high-resolution modification/change
or creation times) of the loaded LLVM image. Changes in the compiler build,
ordinary LLVM upgrades, or settings select a new request fingerprint. If the
loaded images cannot be identified, caching is bypassed. This is deliberately a
local-machine cache; it is not a portable or remote build cache. In particular,
replacing LLVM while preserving its file metadata is not a supported operation.

A cache bundle contains the active dependency manifest and the object bytes,
with a SHA-256 checksum covering the entire bundle. Each dependency stores its
exact path, physical file identity, byte length, and SHA-256 source digest.
Every recorded dependency is revalidated by contents on a lookup; timestamps
alone are not used to validate source files. The compiler captures source bytes
from the open streams that it actually parses, rather than reopening a header
later and guessing which version was consumed. Before publishing, it revalidates
all snapshots. The root include-guard reopen and duplicate include aliases are
also observed, so changes to hard links or symbolic links cannot silently change
include-guard behavior. Only active file-scope conditional includes are tracked.
As with normal builds, keep source files and the toolchain stable while a
compilation is in progress.

The filename is the request fingerprint plus `.uoc`. Each root/settings request
retains one dependency snapshot; if a header changes, recompilation replaces that
request's old bundle. Different root contents or compilation settings use separate
entries. There is not yet automatic eviction or a global content deduplication
store. Delete the cache directory when you want to reclaim its disk space.

## Hits, misses and output safety

On a hit, Ultima reads the root file and validates the recorded dependencies,
then restores the object without lexing, parsing, semantic analysis, compile-time
execution, LLVM IR generation, optimization, or object generation. Requested
`--depfile` rules are regenerated for the new output path. Output files are
restored using exclusive temporary siblings and atomic replacement, not hard
links to the cache. Avoid using cache-entry paths as object/depfile destinations.
Source/output aliases are rejected in cache mode. Concurrent processes may share
a cache directory, but must use distinct output and depfile destinations.

Cache writes publish a complete checksummed bundle using atomic replacement.
Parse, semantic, code-generation, and dependency-file failures do not publish a
new entry. Corrupt, truncated, malformed, or too-large bundles are treated as
misses. The cache is bounded to 64 MiB per bundle, 262,144 dependency records,
and 1 MiB per path; these are cache eligibility budgets, not language limits.
The cache stores native machine code: use a private, trusted cache directory.
Checksums detect accidental corruption; they are not authentication or protection
against someone who can deliberately alter the cache and its checksums.

## Interaction with existing options

- `--object-cache-stats` reports `hit`, `miss`, or `bypass`, with `stored` when
  publication succeeds. `--profile-compile=json` additionally reports
  `object_cache.status`, `stored`, `lookup_ms`, and `store_ms`. A hit reports zero
  calls for skipped compilation stages. Cache timing is an additional detail in
  the total wall time, not a replacement for the existing phase fields.
- The redundant legacy token dump is disabled in cache mode. Explicit
  `--dump-tokens` bypasses object caching so the requested token output is still
  produced. `--header-cache` may be used on misses. When both cache statistics
  are requested, a hit reports zero header-token-cache activity.
- Units containing inline or naked assembly bypass the object cache for now:
  LLVM's assembler may read external files (for example `.incbin` or `.include`)
  that the Ultima header dependency tracker cannot observe. All other native
  compilation behavior remains unchanged.
- Cache hits do not replay the historical debugging prints or compilation
  diagnostics from the original build. Successful normal compilation is the
  prerequisite for publication.

## Profile-guided optimization

Both `--profile-generate` and `--profile-use file` support object caching.
The PGO mode, indexed profile contents and path, external Clang installation
metadata, and environment are included in the fingerprint. Profile changes
are checked before reuse and cache publication. Keep the profile and toolchain
stable throughout compilation. Profile inputs are not included in header
dependency files; add them explicitly to build-system dependencies. See
[PGO caching](pgo.md#incremental-pgo-builds).

## Benchmarking

```powershell
python tools/benchmark_object_cache.py path/to/Ultima.exe --repeats 7 --level O2
```

The runner compares uncached builds, cold misses, and validated warm hits with
identical code generation and token-dump settings. It reports internal compiler
wall time and whole-process time, verifies byte-identical output objects, and
uses only its own temporary directories. `--json` includes individual samples.
