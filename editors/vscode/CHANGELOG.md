# Changelog

## 0.62.0

- Complete the independent extension consolidation and document the native integration/release acceptance gates.
- Revalidate packaged runtime files, manifest trust settings and archive metadata before cross-platform editor tests.
- Label pre-1.0 GitHub releases as previews; require explicit integration approval for stable tags and defer Marketplace publication until stable release.

## 0.61.0

- Consolidate core compiler integration milestones and add explicit offline release-bundle verification and native IDE smoke checks.
- Share capability negotiation between the editor and the conformance probe; reject malformed one-shot UTF-8 and UTF-16 surrogate-splitting ranges.
- Keep experimental native queries opt-in and the existing LSP fallback available.

## 0.60.0

- Link tool, testing, diagnostic, build-task, debug-build and compiler-download cancellation to extension shutdown.
- Bound subprocess output storage and stream debug build output within the same capture budget.
- Make persistent compiler response accumulation amortized linear and force-stop disconnected language-server processes.
- Allow bounded cleanup time before extension deactivation completes.

## 0.59.0

- Defer twelve command-only tooling groups until first use; preserve existing commands and shared per-group state.
- Centralize command registration, failed initialization cleanup and live webview panel ownership.
- Document activation and ownership boundaries for maintenance.

## 0.58.0

- Bisect compilation or executable correctness regressions using a fixed source workload, historical compiler and builder, explicit runtime expectations, and isolated worktrees.
- Reuse the performance bisection lifecycle and stop on inconclusive trials.

## 0.57.0

- Bisect compiler performance budgets across a first-parent Git history using isolated detached worktrees, a fixed workload and repeated captures.
- Validate both endpoints and report inconclusive measurements rather than guessing a culprit.

## 0.56.0

- Capture compatible compiler profile snapshots from a headless CLI and inspect historical timing trends in a secure interactive dashboard.

## 0.55.0

- Export versioned per-unit compiler profiles, compare historical snapshots and enforce timing budgets in CI.
- Reject incompatible source sets, flags, environments and stage schemas; report compiler identity changes.

## 0.54.0

- Profile each configured translation unit independently without caches or linking.
- Rank compiler totals and top-level stage timings, separating overlapping detail timings and reporting workload imbalance.

## 0.53.0

- Compare native build wall times, cache statistics, speedup and parallel efficiency across worker counts with isolated cache pairs.
- Reverse the second trial order, report ranges and require confirmation before running the sweep.

## 0.52.0

- Review cyclic include groups, distinct direct coupling, transitive source volume and rebuild exposure.
- Separate unconditional and conditional cycle groups, and never modify includes automatically.

## 0.51.0

- Inspect saved native-build include graphs and translation-unit rebuild impact.
- Export bounded syntax-based dependency graphs as Graphviz DOT.
- Report conditional and incomplete paths explicitly without running the compiler.

## 0.50.0

- Measure isolated first and repeated native builds with compiler cache counters.
- Keep bounded per-workspace build timing history and compare matching configurations.

## 0.49.0

- Explore linker map section, contribution and symbol weights in separate interactive treemaps.
- Check explicit JSON size budgets in VS Code or CI, with optional baseline growth limits.

## 0.48.0

- Inspect ELF LLD and PE MAP linker reports; rank explicit section, object, archive and symbol sizes where available.
- Compare two maps by exact names, without estimating missing PE symbol sizes.

## 0.47.0

- Inspect regular GNU/BSD/COFF archives and select individual native members without extracting to the workspace.
- Analyze selected objects and archive members by architecture, listing potential duplicate definitions and matched/unmatched strong linker names.

## 0.46.0

- Inspect native ELF, PE/COFF and thin Mach-O binaries without executing them.
- Check two relocatable objects for exact strong linker-name matches and header differences.

## 0.45.0

- Run Linux Valgrind Memcheck on selected native executables and save completed reports.
- Import Memcheck and AddressSanitizer/LeakSanitizer text reports and navigate validated workspace source locations.

## 0.44.0

- Measure Linux peak resident memory using GNU time, save and compare reports.
- Import Valgrind Massif snapshots and rank detailed heap allocation paths.

## 0.43.0

- Open folded CPU call stacks or Linux perf CPU-clock samples in an interactive flame graph.
- Compare normalized profile shares, zoom into call paths, and highlight matching frames without executing profile content.

## 0.42.0

- Prepare isolated profiling executables at selectable optimization levels, with debug symbols on Windows and Linux.
- Record user-mode CPU samples and call graphs with Linux perf, or Instruments Time Profiler traces on macOS.
- Save native traces and bounded reports in fresh user-selected directories; document manual Windows recording.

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
