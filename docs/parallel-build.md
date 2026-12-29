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
- `--link-cache-dependencies`: Linux ELF or Windows COFF LLD; opt in to automatically
  hashing linker-discovered files in addition to the stamp.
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
rename after closing. On Linux, inotify wakes workers and the scheduler when
mailbox files appear, and pidfds wake the wait when a process exits. Windows
uses directory-change notifications and process handles. The watch is armed
before scanning the mailbox, including the first request; notifications are
hints, not a replacement for sequence and file validation. Diagnostics remain
on stdout/stderr. Idle workers detect the loss of their parent process.

Ordinary waits use a one-second defensive health check rather than a two-ms
polling loop. Linux kernels without pidfd support and the 64-worker Windows
wait-object boundary use a 100-ms process health check. Failed directory-watch
setup and other POSIX platforms retain the original polling fallback. Directory
notifications may wake other workers sharing that directory; request and
completion payloads still use files. No pipe transport is introduced here.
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

### Automatic link dependencies (Linux ELF and Windows COFF LLD)

```sh
UltimaBuild -Odev --link-cache build/link-cache --link-cache-stamp build/native-toolchain.stamp --link-cache-dependencies --library m -o game main.ult physics.ult
```

On Linux this optional mode selects ELF LLD (`-fuse-ld=lld`) and requests its private
link dependency file. After a successful link, the driver records the paths
and SHA-256 contents of the actual linker inputs, including startup objects,
resolved named libraries, linker scripts and their reported dependencies.
The generated worker objects are already hashed in the request key and are
not recorded by temporary filename. A warm hit validates every recorded file
and the published executable. No linker is started on a hit. A missing,
changed or unreadable dependency, malformed record, or missing output forces
another link. The variable-length `.uld` records contain the dependency list
and output digest together in one checksummed, atomically published file;
legacy `.ulc` records are unchanged and cannot be reused in this mode.

The stamp is still required. It now need not be updated merely because the
contents of an already discovered file change, but it must cover the driver,
linker and SDK configuration, search order, and changes that could select a
new file (for example adding a higher-priority library or changing symlinked
search directories). It must also cover dependencies LLD does not report.
Keep all inputs stable throughout each build. Ordinary Unix filenames are
supported, including spaces, `#` and `$`; do not use literal backslashes or
control characters in linker input paths. If LLD cannot produce the expected
dependency format, no automatic record is published. Source links, explicit
linker scripts/shared libraries and explicit thin archives retain the existing
bypass rules; named libraries may be resolved through scripts. If any reported
input is a thin archive, reuse is not enabled because external member objects
may not be reported.

On Windows, the same flag selects COFF LLD and requests a private `/reproduce:`
archive on a cache miss. The driver streams its ustar/PAX members, checks header
checksums and archive completeness, and compares each input's SHA-256 digest
against the bytes actually consumed by the linker. Worker objects and the
linker's generated embedded-manifest resource are not persisted as dependencies.
The archive is removed after linking; warm hits need neither it nor LLD.
Normal native libraries, including default libraries requested by COFF object
directives, are tracked when present in the archive. Executable/PDB pairs retain
the existing paired output digest and publication rules. ELF and COFF records
use distinct request-key domains. Use a native MSVC-target Clang/LLD driver.
COFF capture requires ordinary local drive-letter paths supported by the ANSI
Windows driver; UNC, extended/non-ASCII paths and unfamiliar archive formats
are outside the supported cache contract. A failed capture does not prevent a
successful executable from being published, but no new record is stored. The
private archive may be large and contains input bytes; keep the staging directory
local and private. The toolchain stamp contract above still applies, including
search-resolution changes and any inputs not captured by LLD. macOS Mach-O
dependency discovery remains unimplemented; the stamp-based cache is available.
Hashing native dependencies adds I/O; benchmark before enabling this mode for
large SDKs or archives.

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
On Linux or Windows with the corresponding LLD linker, additionally pass `--link-cache-dependencies` to
measure automatic dependency validation.

## Persistent compilation daemon sessions

`UltimaBuild --daemon-session` accepts sequential builds in one long-lived driver
process. Use the foreground Python client from the project directory:

```sh
python tools/ultima_daemon.py path/to/UltimaBuild
```

Enter one JSON array of normal build arguments per line (no shell quoting):

```json
["-j", "4", "-Odev", "-o", "game.exe", "main.ult", "physics.ult"]
["-j", "4", "-Odev", "-o", "game.exe", "main.ult", "physics.ult"]
```

The daemon implicitly enables persistent workers. Compatible idle workers are
retained across requests, while each process still handles at most eight units
in its lifetime. Changes to the exact compiler flags, job limit, compiler path
or compiler file SHA-256 discard the pool. The executable is checked again
before linking. PGO and compiler paths that cannot be hashed use ordinary
bounded workers. Failed requests discard the pool but the session remains
usable; output staging, caches, and executable publication are still per-build.

The working directory and environment are fixed at session startup. Restart
when changing toolchains or dependent DLLs/shared libraries, environment, or
working directory. EOF shuts down the session and removes its private worker
mailboxes. The stdin protocol is bounded, length-prefixed `ULTDAEM1` requests;
zero arguments ends the session. Compiler diagnostics remain visible on stdout
and stderr; the result marker is intended for trusted local compiler clients.
This foreground protocol remains available for debugging. Workers use the
same event-driven mailbox waits as one-shot persistent builds.

### Automatic daemon discovery (opt-in build command)

Use the automatic client in place of a direct `UltimaBuild` invocation. It
accepts the same normal build arguments and starts a background broker and
native session only if a compatible one is not already running:

```powershell
python tools/ultima_build.py path/to/UltimaBuild.exe -j 4 -Odev -o game.exe main.ult physics.ult
python tools/ultima_build.py path/to/UltimaBuild.exe -j 4 -Odev -o game.exe main.ult physics.ult
python tools/ultima_build.py path/to/UltimaBuild.exe --stop-daemon
```

Direct native invocations are unchanged. The client uses only Python 3 standard
library modules (Python 3.8 or newer). Rebuild the native driver after installing
this patch: the broker negotiates a randomized ready/result marker so ordinary
compiler output cannot accidentally be mistaken for a completion record.
Output is forwarded incrementally, with stdout and stderr merged; build exit
status is preserved. An interrupted client does not cancel an accepted build,
and a failed connection never automatically replays a submitted build.

Discovery is keyed by the resolved working directory, driver path and contents,
client script contents, Python executable path, and complete environment. The
key is a digest; environment values are not written to the discovery record.
Separate identities have separate sessions; clients with the same identity
serialize through an OS-released lock, including concurrent cold starts. Do
not run builds with different identities against the same output concurrently.
The driver and toolchain must stay stable during a build. Stop the matching
session before rebuilding the driver (especially on Windows, where the running
executable may be locked), changing environment or toolchain, or moving the
project. The existing compiler digest and flag checks still apply within each
session. A stale discovery record with no live owner is discarded; if a live
owner is unreachable, the client fails instead of spawning a competing broker.

The broker listens only on IPv4 loopback, uses a randomly generated per-session
secret and mutual HMAC-SHA256 challenge-response, and accepts bounded binary
messages (no pickle or shell evaluation). State is stored under
`~/.ultima-daemon` on Unix or `%LOCALAPPDATA%/Ultima/daemon` on Windows. The
optional `ULTIMA_DAEMON_HOME` override must be a private local directory; Unix
requires owner-only permissions and Windows relies on the directory's private
user ACL. Do not put state in a shared or synchronized folder. This is a
trusted local-user IPC mechanism, not a remote or encrypted build service.
Lock files intentionally remain after shutdown to prevent split lock ownership.
### Automatic daemon lifecycle

An automatic broker now retires after five minutes without a build. Set
`ULTIMA_DAEMON_IDLE_SECONDS` to an integer from 1 through 86400 before starting
it to change the timeout. The value is part of the environment identity;
changing it selects a different session. The timer starts after the last
build finishes, and an in-flight client or build is never expired. Idle
retirement closes the native request pipe and drains the worker pool before
removing discovery state. The foreground session is unchanged.

At most eight automatic brokers may hold slots in one state directory. The
limit is enforced with kernel-released locks even during concurrent starts.
The existing 64-worker maximum and eight-unit worker recycling still apply
per native session. A full broker directory rejects a new session rather than
killing an unrelated build. It does not impose a total memory or CPU budget.

Use `python tools/ultima_build.py --list-daemons` to list session IDs, their
observed status (`running`, `draining`, or `stale`), and working directories.
Use `python tools/ultima_build.py --stop-session SESSION_ID` to gracefully
stop an old identity without needing its original environment or driver path,
or to discard a stale discovery record. These commands operate only in the
selected private state directory. No PID is used to terminate a process.

A separate native lease survives abrupt broker death. A replacement with the
same identity refuses to start until the old native driver releases that
lease; retry explicitly after it has drained. On POSIX the guarded driver
ignores SIGPIPE so broken broker output cannot bypass native pool cleanup.
A submitted build is never automatically replayed. The lease is not shared
across different identities, direct builds, or the foreground session; avoid
concurrent builds targeting the same outputs across these boundaries.
Abrupt native-driver termination may leave isolated staging/mailbox files;
workers observe parent death, but automatic deletion of arbitrary project
staging directories is intentionally avoided. A stuck active build is not
forcibly timed out. The cap applies to new automatic brokers, not legacy
brokers or native processes draining after a broker crash. Stop existing
compiler build daemons before updating/rebuilding, especially on Windows.

### Direct compiler-worker IPC (Linux and Windows)

Linux persistent workers now use an inherited private Unix-domain socket pair.
No socket pathname, request file or completion file is created. The driver
uses a separate socket for each worker; its event wait observes only active
completion channels and process exits. Compiler diagnostics continue to use
stdout/stderr. The driver endpoints and the worker endpoint after startup are
close-on-exec, so later compiler subprocesses cannot retain them. Losing the
peer terminates an idle worker; in-flight compilation is not forcibly canceled.

The private protocol uses a versioned 20-byte header, bounded length-prefixed
paths, sequential request IDs and 12-byte completion frames. Partial reads are
handled; malformed frames, truncated messages, socket errors and failed
compilations retire the worker without publishing an executable. The driver
uses nonblocking writes; a path message that cannot fit the socket's available
buffer fails the request rather than blocking all other workers. Normal Linux
filesystem path lengths fit comfortably. Worker recycling and daemon isolation
are unchanged. Older kernels without pidfds retain a bounded process-exit check.

On Windows the driver uses a private duplex byte-mode named pipe per worker,
connected locally before launch, with an explicit child-handle allowlist. The
worker clears inheritance on its synchronous endpoint; the driver uses an
overlapped read with stable storage in each slot and waits for completion or
process shutdown. Broken pipes signal pending reads, and a one-second health
check covers unusual retained handles. One wait handle per slot supports all
64 workers. Request writes use a two-second total pending-write budget, after
which the driver cancels and drains the operation and retires the worker. The
pipe is not used for stdout/stderr; worker stdin is NUL on this transport.
There are no request/completion files. In-flight compilation is not canceled
merely because the driver exits. Windows Vista or later APIs are required.

Other platforms continue to use their existing mailbox transports.
On Linux and Windows, set `ULTIMA_WORKER_MAILBOX=1` before invoking the driver (or launching
a daemon) to use the previous protocol, including for older custom compiler
executables. Rebuild both the driver and compiler when installing this patch;
no automatic protocol downgrade or retry occurs after dispatch. Stop existing
daemons before updating either executable.
