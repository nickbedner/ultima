# Ultima editor: integration and release handoff

**State: 0.62.0 preview. Independent feature work is complete.** This is not
an assertion that the extension or native toolchain is production validated.
Keep the extension and compiler version numbers independent. Do not advertise
compiler-backed IntelliSense or managed native installation as validated until
the matching compiler implements and passes its integration contract.

## 1. Consolidate the actual checkout

- Apply the guarded extension patches in order and resolve conflicts against
  the current repository, never by replacing unrelated compiler files.
- Part 60 had a previously reported `extension.js` baseline discrepancy in
  the reconstruction. Compare the actual checkout with the reviewed Part 60
  activation/shutdown implementation; do not blindly overwrite the file.
- Review current language syntax, core SIMD, standard-library types, includes,
  attributes, and removed/changed features against grammar, snippets, fallback
  indexing and project templates. Treat the compiler as authoritative.
- Keep native IntelliSense experimental (`ultima.intellisense.compilerQueries`
  off by default) until native semantic acceptance is complete.

## 2. Reproduce source and package checks

From `editors/vscode` with Node.js 22+ and Python 3.10+:

```sh
npm test
python -m unittest discover -s test -p 'test_release.py'
python -m unittest discover -s test -p 'test_cmake_module.py'
python tools/release.py check
npm run package
python tools/release.py verify --archive dist/ultima-language-0.62.0.vsix
```

Run CMake integration tests on POSIX with the required toolchain. Inspect skips;
fixture compilers and static checks do not prove actual Ultima linking.
Official vsce packaging and GitHub-hosted CI must run successfully. Package
contains the extension only; native compiler assets are a separate release.
The exact universal VSIX must pass the artifact checksum and staging checks
on Windows, macOS and Linux. Cross-platform staging normalizes text CRLF only;
it rechecks runtime bytes, package identity and trust/capability fields.

## 3. Core compiler agent deliverables

- Implement the versioned `IDE-PROTOCOL.md` contract in the compiler, starting
  with legacy CLI compatibility, one-shot hover/definition and overlay support.
  Advertise only methods that have real native tests. Reuse the actual parser
  and semantic analyzer, preserve explicit resource ownership, and maintain
  UTF-16 IDE versus UTF-8 byte diagnostic coordinates.
- Run `node test/compiler-contract.js ide /absolute/path/to/Ultima` against
  the actual compiler. Exercise every additional advertised method separately;
  the smoke check does not certify those methods or workspace-wide rename.
- Implement the managed-toolchain release manifest documented in README.
  For every published target run `node test/compiler-contract.js release
  release.json <target> /path/to/assets` (one line) against actual release
  metadata and files. Verify native architecture, runtime/SDK dependencies,
  relocation and linking separately on the real host.
- Run the core native diagnostic suite, compile single and multi-unit starter
  projects, verify dependency files, run the results, and validate the
  allocation-free standard-library migration where relevant. Test CMake linking
  with actual Ultima objects and mixed-language ABI fixtures rather than mocks.

## 4. Real VS Code acceptance

Record results per actual OS/architecture and tested editor/compiler version.
At minimum Windows x64, Linux x64 and macOS arm64; test other targets if
published. Test the minimum supported VS Code version and current stable.
Use the isolated packaged-development-host suite (README), with
`ULTIMA_E2E_COMPILER` pointing to the trusted real compiler, and inspect skips.
The suite without a real compiler uses fixtures or skips native diagnostics;
passing it alone is insufficient.

On each supported platform, install the exact VSIX in a clean editor profile
and manually verify:

- Language mode, highlighting, indentation, formatting and snippets; navigation,
  completion, signatures, references and rename behavior (including unsaved files).
- Restricted Mode: no native execution or managed download without trust;
  local editing remains available. Verify untrusted/malformed inputs fail safely.
- Real diagnostics, native build/run, test execution and debugging (where
  supported); confirm unsupported platform behavior is documented.
- Compiler selection, a managed install/update/rollback using verified assets,
  runtime relocation, and CMake integration with the actual toolchain.
- Restart/cancellation, workspace closing and resource cleanup. Inspect lingering
  subprocesses, especially on Windows; profile editor startup and responsiveness
  rather than assuming improvements from unit tests.
- Native IntelliSense features against real compiler responses, including fallbacks
  and cache invalidation. Enable by default only after semantic acceptance.
- Smoke-test optional profiler/binary inspection backends on the platforms for
  which support is claimed. External tools must be present or fail clearly.

## 5. Publication policy

- Before 1.0, `vscode-v0.*` tags create GitHub prereleases only, after the unit,
  package and real editor jobs pass. Marketplace automation is deferred.
- Before tagging 1.0 or later, the maintainer records the native results above,
  resolves blockers or explicitly documents unsupported combinations, and
  confirms readiness by setting the repository Actions variable
  `ULTIMA_V1_RELEASE_APPROVED=true`. This is a human attestation, not automatic
  proof of native testing. Clear the variable if readiness is no longer true.
- Verify the Marketplace publisher identity and ownership (`zalrioth` is
  provisional). Follow the README protected environment and OIDC instructions.
  Marketplace automation additionally requires the existing explicit enable
  and publisher variables, and an approved 1.0+ release.
- Preserve the compiler's release channel (`vscode-v*` is extension-only).
  Do not reuse published version numbers or manually publish a preview as stable.

## Remaining blockers and ownership

The extension agent's final local checks cover the source unit suites, release
validation, and fixture-based archive/editor harness paths. Real vsce output,
GitHub execution, live VS Code behavior, native semantic integration, compiler
asset relocation and Marketplace deployment still require verification. The core
language agent owns compiler implementation and distribution; the repository
maintainer owns native platform testing, publisher registration and release
approval. Resume independent feature work only after integration or if a concrete
integration defect warrants a focused fix.
