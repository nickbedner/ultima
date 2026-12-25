# Changelog

## 0.41.0

- Inspect object file, section and explicit ELF symbol sizes, plus static decoded instruction counts.
- Compare optimization levels in a numeric read-only report.

## 0.40.0

- Inspect native object disassembly and full-LTO pre-link LLVM IR in immutable editor documents.
- Compare optimization levels in the VS Code diff editor with isolated compiler outputs.

## 0.39.0

- Add opt-in standalone executable benchmarks with warmups, repeated measurements, explicit local baselines and heuristic regression comparison.
- Add native compiler stage profiling for check and object compilation.

## 0.38.0

- Add opt-in CTest discovery and execution with exact-name selection and JUnit results.
- Configure named standalone test cases, literal stdin and expected stdout/stderr/exit status.

## 0.37.0

- Discover standalone `*.test.ult` programs in the VS Code Testing panel.
- Build and run isolated test executables with output, timeouts and native debug launch.

## 0.36.0

- Flag exact repeated unconditional leading includes and offer explicit cleanup while preserving header order.
- Accept native diagnostic tags for compiler-confirmed unnecessary or deprecated code.

## 0.35.0

- Complete relative header paths inside include strings.
- Suggest indexed workspace headers for supported unresolved-name diagnostics.

## 0.34.0

- Display standalone triple-slash documentation in hover, completion and signature help.
- Add a conservative function documentation generation command.

## 0.33.0

- Add context-aware selection and paste formatting with conservative boundary handling.
- Honor editor indentation options, with configurable operator spacing and trailing whitespace.
- Preserve line endings and limit formatting work for large or ambiguous source.

## 0.32.0

- Add whitespace-only closing-delimiter on-type formatting, context-aware auto-closing and standalone comment continuation.
- Default to two-space indentation while respecting editor and detected indentation settings.

## 0.31.0

- Add syntax-aware folding and nested selection expansion through LSP with local fallback.

## 0.30.0

- Add opt-in native CodeLens counts and validated Peek navigation for open source snapshots.
- Refresh on document and configuration changes; requery before navigation.

## 0.29.0

- Add opt-in native call and type hierarchy providers with validated source anchors.
- Keep original translation-unit context across hierarchy expansion and reject stale or unsafe results.
- Document alias and typedef relationships without inventing inheritance.

## 0.28.0

- Negotiate compiler-backed range-scoped inlay hints for inferred types and parameter names.
- Validate plain-text hint positions, refresh on overlay changes, and expose independent settings.

## 0.27.0

- Negotiate native root diagnostics, warning codes and related overlay locations.
- Offer validated active-document Quick Fixes, requerying before edits; preserve legacy compiler checks.

## 0.26.0

- Negotiate optional acknowledged compiler overlay deltas, with UTF-16 splices, closed-file removal, and full snapshot recovery.
- Serialize stateful queries and retain independent one-shot fallback; document dependency-aware compiler cache invalidation.

## 0.25.0

- Negotiate optional persistent native compiler sessions, with bounded NDJSON framing, full overlay snapshots, idle teardown and one-shot fallback.
- Reset native sessions on compiler/IntelliSense configuration changes.

## 0.24.0

- Negotiate compiler references, occurrence highlights and paired prepare/rename queries.
- Validate native rename edits against open document versions and identifier spans; refuse unsafe or incomplete edits.

## 0.23.0

- Extend experimental compiler query negotiation to completion, signature help and full semantic tokens, with strict response validation and per-method LSP fallback.
- Share semantic token validation with the VS Code provider; require matching compiler token legends.

## 0.22.0

- Add experimental native compiler hover/definition negotiation and a versioned overlay query contract. Existing syntax analysis remains the default.

## 0.21.0

- Add safe new-project generation, console and multi-file templates, and a Getting Started walkthrough.

## 0.20.0

- Add real VS Code Extension Development Host tests for language features, incremental edits, diagnostics and command registration.
- Gate GitHub release and Marketplace publishing on packaged extension tests on Windows, Linux and macOS.
- Keep the editor test runner and disposable workspace fixtures outside the VSIX.

## 0.19.0

- Select CMake configure presets using CMake itself, with isolated build directories.
- Opt-in compiler and matching sibling runtime cache injection.
- Configure, build and launch CMake executable targets with the native debugger.

## 0.18.0

- Ship reusable native Ultima CMake target and runtime modules, with depfile tracking and configuration-isolated objects.
- Support native static archives and C/C++ linking, plus Swift via a C ABI bridge and native archive.
- Add real CMake graph tests using an object-emitting test double and an opt-in real Ultima compiler smoke test.

## 0.17.0

- Add opt-in CMake backend, project configuration, target discovery, and build/run tasks.
- Use CMake File API executable artifacts and refuse failed or ambiguous launches.

## 0.16.0

- Infer unique declared return types for function, method and nominal callback calls, including chained calls.
- Support simple parenthesized pointer casts and callback parameter hints.
- Complete and highlight core SIMD named lanes and swizzles without fabricating source locations.
- Preserve conservative ambiguity handling; do not select overloads or check argument types.

## 0.15.0

- Infer simple nominal member receivers from indexed declarations and aliases.
- Complete and navigate fields and methods through dot, arrow and array access.
- Share member resolution with method parameter hints and semantic highlighting.
- Leave ambiguous or unsupported receiver shapes unresolved.

## 0.14.0

- Coalesce edits into UTF-16 incremental LSP updates; validate sequential ranges atomically.
- Cache closed header indexes with metadata validation, bounded LRU retention and watcher invalidation; reuse open document indexes without mutating them.

## 0.13.0

- Add bounded workspace symbol search through LSP and VS Code Ctrl+T, including unopened files and unsaved overlays.
- Reuse unchanged disk indexes and invalidate on workspace and file changes. Restricted Mode searches open documents only.

## 0.12.0

- Add managed compiler installation, stable release discovery, checksum validation and optional update checks.
- Preserve configured, local and PATH compiler precedence; do not remove prior installations.

## 0.11.0

- Add original extension icon, Marketplace metadata and publisher setup documentation.
- Add opt-in GitHub OIDC Trusted Publishing of the exact verified VSIX, with a protected environment and explicit publisher confirmation.

## 0.10.0

- Add cross-platform extension CI, official vsce packaging with a runtime allowlist, release validation and SHA-256 checksums.
- Publish separately tagged GitHub extension releases after successful tests; preserve the compiler release channel.

## 0.9.0

- Add UltimaBuild process tasks, build/run commands, profile selection and build problem matching.
- Save before command-driven builds, and run only after a successful process exit.
- Support explicit multi-unit projects, literal arguments and workspace trust.

## 0.8.0

- LSP references and occurrence highlights using declaration identity, with bounded open-file/include traversal.
- Conservative F2 rename for simple scalar locals with versioned edits and collision refusal.
- No compiler changes.

## 0.7.0

- Full-document LSP semantic tokens for declaration categories, lexical bindings, included symbols and builtins.
- Enable semantic highlighting by default for Ultima; preserve TextMate fallback.
- Coalesce cross-document refreshes, validate token ranges and bound token traversal.

## 0.6.0

- Route six VS Code language providers to the bundled LSP process by default.
- Synchronize open documents and unsaved edits, reject stale/cancelled responses.
- Add bounded startup/request timeouts, restart command, crash backoff and local fallback.
- Retain formatting, compiler diagnostics, debugger and workspace trust behavior.

## 0.5.0

- Standalone stdio language server with LSP framing, document synchronization and syntax-based navigation/assistance.
- Shared editor-independent include traversal; disk reads require explicit client trust.
- Existing VS Code providers remain active pending client migration.

## 0.4.0

- Hover and Go to Definition for syntax-indexed declarations and included headers.
- Exact source locations for simple local bindings, parameters and aggregate aliases.
- Explicit type-qualified enum member and struct constant navigation.
- Preserve ambiguous and conditional candidates; reject stale open-header snapshots.

## 0.3.0

- Syntax-based autocomplete for language vocabulary, declarations, parameters and simple locals.
- Bounded trusted include traversal with unsaved header support.
- Function signature help with nested-argument tracking.
- Restricted Mode uses current-file symbols only.

## 0.2.0

- Hierarchical Outline, breadcrumbs and Go to Symbol in File for Ultima declarations.
- Clickable file-relative includes in saved source and header files.
- Shared, versioned syntax index with no compiler dependency.
- Compile-time conditional branches are shown as conditional, not evaluated.

## 0.1.0

- Installable extension identity and packaging instructions.
- Workspace-aware compiler discovery with PATH fallback.
- Restricted Mode prevents automatic compiler execution.
- Snippets for implemented syntax, including aliases and core SIMD.
- Improved attribute, character literal and transitional math type highlighting.
- Existing native debugging, formatting and JSON diagnostics retained.
