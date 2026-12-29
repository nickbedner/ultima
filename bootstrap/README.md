# Self-hosting compiler

Ultima has two compiler implementations. The C compiler (`Ultima`) is the
production compiler and bootstrap seed. The compiler in this directory is
written in Ultima and supports a subset sufficient to compile itself.
A three-generation bootstrap passed on Windows with LLVM 23 on December 29,
2026. The compiler and nine positive fixtures produced identical LLVM IR
across all three generations. This does not establish full language parity,
identical native executable bytes, or validation on other operating systems.

## Compiler generations

| Stage | Built by | Executable (Windows) |
| --- | --- | --- |
| 0 | Clang | `Ultima.exe` |
| 1 | Stage 0 | `UltimaBootstrapIR.exe` |
| 2 | Stage 1 | `UltimaBootstrapStage2.exe` |
| 3 | Stage 2 | `UltimaBootstrapStage3.exe` |

LLVM, the runtime and small C host bridges remain dependencies. Stage 0 is
also the reference for language behavior and recovery.

## Build and verify

From the repository root, with the Windows `release-tests` preset and a
compatible LLVM development installation:

```powershell
python tools/bootstrap_checkpoint.py
```

The runner creates a fresh build directory, configures CMake, builds the
seed compiler and test dependencies, runs the bootstrap regressions, checks
the frontend and compiler source, then verifies the three generations.
It clears inherited `ULTIMA_BOOTSTRAP_*` settings. Use `--llvm-dir` for an
alternate LLVM installation, `--preset` for another configured preset,
`--config` for the build configuration, or `--output` for a new output folder.
The default preset is Windows-specific; the virtual memory implementation
currently supports Windows and Linux. A native compiler build requires LLVM
headers and libraries, not just an LLVM executable.

For an existing configured test build, individual targets are available:

```powershell
cmake --build build-release-tests --target ultima_bootstrap_self_check
cmake --build build-release-tests --target ultima_bootstrap_compiler_self_check
cmake --build build-release-tests --target ultima_bootstrap_stage2
cmake --build build-release-tests --target ultima_bootstrap_verify
```

Run bootstrap regression tests using `ctest --test-dir build-release-tests
-L bootstrap --output-on-failure --no-tests=error` (on one line), after
building the required test targets. The full `ultima_check` target also
includes the bootstrap tests. `ultima_bootstrap_stage2` is a standalone build;
verification generates its own Stage 2 and Stage 3, never falls back to the C
compiler and validates each generation before proceeding.

### Verification artifacts

The checkpoint stores `checkpoint.json` and numbered logs under
`build-bootstrap-checkpoints/<timestamp>/`. Its `verification/` directory
contains `progress.txt`, per-gate `logs/`, the generated compilers and IR.
The direct CMake verification target defaults to `bootstrap-verify/` in the
build directory. Set `ULTIMA_BOOTSTRAP_VERIFY_WORK_DIR` at configure time to
choose a new absolute output directory. Existing verification directories are
refused. Preserve logs on failures; the last unmatched `START` in `progress.txt`
identifies the failing gate.

`verified.txt` is written only after all 134 gates succeed: matching self IR
and nine fixture IR files across three generations, nine native fixture runs
per generation, and eight negative fixtures rejected in IR and executable
modes per generation. The checkpoint wrapper independently checks the gate
sequence and hashes. Its own synthetic tests can run without LLVM:

```sh
python tests/test_bootstrap_checkpoint.py
```

## Compile a program

The standalone compiler currently takes its input and output settings through
environment variables (rather than command-line arguments). Build it with:

```powershell
cmake --build build-release-tests --target ultima_bootstrap_ir
$env:ULTIMA_BOOTSTRAP_SOURCE = (Resolve-Path tests/bootstrap_compile_fixtures/good.ult).Path
.\build-release-tests\bootstrap-ir\UltimaBootstrapIR.exe
Remove-Item Env:ULTIMA_BOOTSTRAP_SOURCE
```

With neither output variable set, the compiler prints verified modeled LLVM
IR to stdout. Diagnostics go to stderr. Use a byte-preserving redirection
mechanism when saving IR on Windows.

| Variable | Purpose |
| --- | --- |
| `ULTIMA_BOOTSTRAP_SOURCE` | Source file path |
| `ULTIMA_BOOTSTRAP_OBJECT` | New native object output path |
| `ULTIMA_BOOTSTRAP_EXECUTABLE` | New executable output path |
| `ULTIMA_BOOTSTRAP_LINKER` | Absolute Clang-compatible linker driver path |
| `ULTIMA_BOOTSTRAP_RUNTIME` | Absolute path to `src/runtime.c` |
| `ULTIMA_BOOTSTRAP_HOST_LIBRARY` | Optional absolute bootstrap host archive path |
| `ULTIMA_BOOTSTRAP_LLVM_LIBRARY` | Optional absolute LLVM-C library path |

Object and executable output modes are mutually exclusive. Executable mode
requires the linker and runtime settings; the optional libraries must both be
set or both omitted. The libraries are needed for compiling the compiler
itself. On Unix the LLVM library directory is included in runtime search paths;
on Windows the corresponding DLL must be available. Output paths must not
already exist; executable linking uses a staging directory, explicit process
arguments (no shell), and non-replacing publication. Staging may remain after
abrupt process termination. POSIX publication requires hard links.

For example, to generate and run a Windows executable:

```powershell
$env:ULTIMA_BOOTSTRAP_SOURCE = (Resolve-Path tests/bootstrap_compile_fixtures/good.ult).Path
$env:ULTIMA_BOOTSTRAP_EXECUTABLE = Join-Path $PWD.Path 'bootstrap-test.exe'
$env:ULTIMA_BOOTSTRAP_LINKER = 'C:/LLVM-dev/bin/clang.exe'
$env:ULTIMA_BOOTSTRAP_RUNTIME = (Resolve-Path src/runtime.c).Path
.\build-release-tests\bootstrap-ir\UltimaBootstrapIR.exe
if ($LASTEXITCODE -eq 0) { .\bootstrap-test.exe }
Remove-Item Env:ULTIMA_BOOTSTRAP_SOURCE,Env:ULTIMA_BOOTSTRAP_EXECUTABLE,Env:ULTIMA_BOOTSTRAP_LINKER,Env:ULTIMA_BOOTSTRAP_RUNTIME
```

Expected output is `bootstrap compiled` followed by `12`. Use the actual path
to your Clang installation. On Linux use the equivalent environment settings
and executable paths without `.exe`.

Exit codes: 0 success, 1 partial analysis, 2 compilation failure, 3 invalid
input or output configuration, 4 arena failure, 5 output I/O failure, 6 link
or publication failure. A partial analysis is not a successful compile.

## Architecture and ownership

| Modules | Responsibility |
| --- | --- |
| `arena`, `source`, `files` | Fixed-capacity page-backed memory and source/include ownership |
| `lexer`, `token_stream`, `parser_cursor`, `ast` | Tokens, locations and syntax storage |
| `program`, `declaration`, `type`, `record`, `expression`, `statement`, `function`, `enum_callback`, `operator` | Grammar |
| `collect`, `symbols`, `resolve_types`, `semantic_types`, `layout`, `physical_layout`, `split_layout` | Canonical declarations, types and physical layouts |
| `signatures`, `overloads`, `bindings`, `expression_types`, `statement_types`, `flow_types` | Function and expression analysis |
| `scalar_values`, `constant_scalar`, `constant_eval`, `globals` | Constant and static storage validation |
| `unit` | Retained compilation-unit state and transactional checking |
| `llvm_c`, `llvm_backend`, `llvm_native`, `llvm_types` | LLVM C API, target discovery, module ownership and ABI verification |
| `llvm_functions`, `llvm_globals`, `llvm_scalar` | Symbol registration and instruction lowering |
| `compile_ir`, `compile`, `check` | Whole-unit compilation and standalone entry points |
| `file_host.c`, `native_host.c`, `link_host.c` | File, native initialization and process bridges |

The driver uses a fixed 64 MiB arena. The arena owns source bytes, tokens,
ASTs and semantic tables. Nodes have stable addresses; unused AST reservations
are reclaimed before loading subsequent files. Rewind invalidates later
allocations. Unit and function sessions must be closed in reverse allocation
order; only one function's local semantic state is retained at a time.
The backend uses that state for type conversions, overload selection, local
storage and expression lowering. LLVM owns its own context, module, messages
and object buffers; the compiler must release those through the matching API.

`boot_unit_check` is the disposable semantic checker. `boot_unit_open` and
`boot_unit_close` retain and release unit state; `boot_function_open` and
`boot_function_close` manage function-local sessions. `boot_compile_ir` and
`boot_compile_object` verify the complete module before exposing output.
Failed lowering rolls back partial bodies and the driver returns diagnostics
rather than exposing an incomplete module. Native layouts are checked against
LLVM target data. Modeled IR uses little-endian 32/64-bit pointer layouts and
is useful for deterministic comparison, not cross-compilation.

## Supported subset and limitations

The compiler supports integer and boolean arithmetic, ordinary branches and
loops, direct calls, integer casts, raw pointers, fixed and borrowed arrays,
records, scalar constants, global storage, string/character literals and
basic runtime printing. Bounds and checked arithmetic use the existing
runtime. Struct and union definitions require a terminating semicolon.
Parsing or semantic recognition does not imply lowering support for every
construct. Known limitations include floating-point lowering, indirect calls,
unions, views, external aggregate calling conventions, persistent and
thread-local storage lowering, and features beyond the verified subset.
The C compiler remains authoritative for unsupported features. Native macOS
bootstrap support and full language parity remain outstanding.
