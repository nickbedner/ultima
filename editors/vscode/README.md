# Ultima (VS Code)

Ultima is a systems programming language. This extension provides syntax and
semantic highlighting, formatting, compiler diagnostics, completion, signature
help, hover, definitions, references, limited local rename, build/run tasks
and native debug launches. The bundled language server uses syntax-based
analysis; it is not yet backed by compiler type resolution.

Member completion, hover, definitions and method parameter hints support simple
nominal aggregate variables, parameters, fields, globals, aliases, pointer and
array access chains. Semantic highlighting uses the same conservative resolver.
Unique declared function and method return types, nominal callback calls and
parenthesized simple pointer casts are also recognized. Core numeric SIMD
values with 2, 3 or 4 literal lanes (including explicit aliases) offer named
lanes and prefix-filtered swizzles, with hover but no fake source definition.
Unknown or ambiguous receiver types are left unresolved. Overload resolution,
argument type checking, general casts/expressions, legacy implicit vector names,
wide SIMD member access, views and complex local declarations are not inferred.

## Release status and maintainer handoff

Version 0.62.0 concludes independent extension development. It is a preview,
not a validated 1.0 release. The bundled syntax-based LSP remains the default;
compiler-backed IntelliSense is opt-in until real native integration passes.
See `editors/vscode/RELEASE-READINESS.md` in the source repository for
remaining integration work, the platform checklist, and publication gates.

## Editing assistance

Ultima defaults to two-space indentation and enables `editor.formatOnType`.
Editor settings and indentation detection can override these defaults. VS Code
handles opening-bracket indentation and bracket-pair splitting; a local on-type
provider aligns a line-leading `}`, `)` or `]` to the matching opening line.
It changes only leading spaces/tabs, does not reformat expressions, and skips
ambiguous, mismatched or oversized prefixes (256 Ki UTF-16 units, 512 nested
openers). Explicit document and selection formatting use the options below.

Brackets and quotes auto-close outside strings and comments. Enter continues
nonempty standalone `//` or `///` comments; an empty comment or trailing inline
comment is not continued. An opening bracket followed by a trailing comment
also indents the next line. These features work without a compiler or server,
including in Restricted Mode. Disable on-type alignment with
`"[ultima]": { "editor.formatOnType": false }` in VS Code settings.

## Formatting conventions

**Format Document**, **Format Selection** and format-on-paste share the same
brace-aware formatter. Paste formatting defaults to enabled for Ultima; set
`"[ultima]": { "editor.formatOnPaste": false }` to disable it. Selection/paste
formatting uses preceding source to establish indentation. It skips a boundary
line if the unselected portion contains code; an end at column zero is
exclusive. Leading/trailing whitespace on eligible boundary lines may change.
No newline is inserted, removed or converted by formatting. Incomplete quoted
literals in the scanned prefix cause formatting to be skipped conservatively.

Formatting honors the tab size and insert-spaces options supplied by VS Code,
including detected indentation and settings applied by an EditorConfig
integration. Ultima does not parse `.editorconfig` itself. For example:

```json
{
  "[ultima]": {
    "editor.tabSize": 4,
    "editor.insertSpaces": true,
    "editor.formatOnPaste": true
  },
  "ultima.format.spaceAroundOperators": true,
  "ultima.format.trimTrailingWhitespace": true
}
```

The two Ultima settings apply to document, range and paste formatting, not
on-type closing-delimiter alignment. The formatter retains its existing
syntax-based operator spacing and brace-based indentation, and does not
reflow expressions. Work is bounded to 1 Mi UTF-16 units, 20,000 lines,
16,384 units per scanned line, 512 brace levels and 2 Mi units of replacement text. Formatting is local,
works in Restricted Mode and requires no compiler or language server.

## Structural navigation

Code folding and Expand/Shrink Selection work by default, including in
Restricted Mode and unsaved files. Use VS Code's **Fold**, **Unfold** and
**Expand Selection** / **Shrink Selection** commands (also available from the
command palette). Folding uses balanced brace, parenthesis and bracket groups,
adjacent full-line comments and adjacent single-line includes. Selection expands
through tokens, delimiter contents, declarations, lines and the whole document.
The existing Outline and breadcrumbs navigate declarations. The bundled LSP
provides both features with a local fallback; no native compiler or disk access
is needed. Unclosed groups may participate in selection but are not folded.
Limits: the shared 1 MiB source analysis budget, 5,000 folding ranges, 128
selection cursors and 64 nested token levels for selection expansion.

## Install

Install the `.vsix` from a release using **Extensions > ... > Install from VSIX**,
or `code --install-extension ultima-language-0.62.0.vsix`. Open a `.ult` or
`.hult` file; the language mode is **Ultima**. Highlighting, snippets and
formatting work without a compiler. Diagnostics and native debugging require
an independently installed compiler and a trusted workspace.

For development, open this directory in VS Code and press F5. To test and
package locally (Node.js 22+ and Python 3.10+ required):

```sh
npm test
npm run package
```

The extension has no runtime npm dependencies. The publisher ID `zalrioth`
is provisional until the owner verifies Marketplace ownership. Do not publish
under that ID unless it belongs to you. The extension does not bundle the
compiler, LLVM, or a native debugger.

## Create a project

Open the command palette and run **Ultima: New Project**. Choose a console or
multi-file application, an existing local parent directory and a new folder
name. Existing files and directories are never merged or overwritten. The
wizard creates `src/`, `.vscode/settings.json`, `.gitignore` and a README;
the multi-file template also creates `math.ult` and `math.hult`. Both use
explicit translation units and native Development builds, not CMake. No
compiler is downloaded and no build or Git command runs automatically.
Open the new folder (not just its source file) to use its build settings.
The command requires a trusted local window; remote/virtual windows are not
supported. If a filesystem failure interrupts creation, partial files may
remain in the newly created folder for inspection.

The **Get started with Ultima** walkthrough is available from VS Code's
Getting Started page. **Ultima: Open Compiler Settings** opens the compiler
path setting. A matching UltimaBuild is required for native builds; set
`ultima.debug.builderPath` if it is not discovered beside the compiler.

## Extension releases

`npm run package` stages an explicit runtime allowlist in a temporary folder,
uses a version-pinned Microsoft `vsce` CLI (downloaded via npx), validates the
VSIX, and writes `dist/ultima-language-<version>.vsix` and its SHA-256 checksum.
The same universal package is used on Windows, macOS and Linux; compiler tools
remain separate. `npm run release:check` validates the manifest and changelog
without network access.

The repository workflow `.github/workflows/ultima-vscode.yml` tests extension
changes on all three operating systems and packages a downloadable Actions
artifact. To publish a GitHub Release, commit the manifest and matching changelog
entry, then push an extension-only tag from the repository root:

```sh
git tag -a vscode-v0.62.0 -m "Ultima VS Code 0.62.0"
git push origin vscode-v0.62.0
```

The tag must match `package.json`. The release job runs only for pushed extension
tags after tests, packaging and the three editor jobs pass. Pre-1.0 tags produce
GitHub prereleases. For 1.0 and later the maintainer must explicitly confirm
native integration acceptance using the repository variable
`ULTIMA_V1_RELEASE_APPROVED=true` (see the source checklist); this variable is
an approval, not an automated certification. It does not change the repository's latest
compiler release and does not overwrite existing releases. Marketplace publication
is a separate, disabled-by-default job, gated on an approved 1.0+ release. GitHub Actions must be enabled and permitted to create
releases. For future versions, change the manifest version and add the corresponding
changelog heading before creating a new tag. No publisher secret is needed for
GitHub releases.

## VS Code Marketplace (maintainer setup)

The provisional extension identifier remains `zalrioth.ultima-language` to
preserve installed extension identity. Confirm that you own the publisher before
publishing; if you cannot obtain it, choose your own publisher in `package.json`
**before** the first Marketplace release. Changing it produces a different
extension ID and existing VSIX installations will not update automatically.

1. Create or verify your publisher at [Marketplace publisher management](https://marketplace.visualstudio.com/manage/publishers/).
2. In GitHub repository settings, create the `vscode-marketplace` environment.
   Require a reviewer where available, restrict deployment to protected
   `vscode-v*` tags, and protect creation/update of those tags with a ruleset.
3. In the publisher's Trusted Publishing settings, create a policy with repository
   owner `nickbedner`, repository `ultima`, workflow `ultima-vscode.yml`, and
   environment `vscode-marketplace`. If the repository moves, update the workflow's
   repository guard, manifest URLs and policy together. Private-repo policies may
   require first use within 48 hours.
4. In **repository** Actions variables (not secrets), set
   `ULTIMA_MARKETPLACE_PUBLISHER` to the exact verified publisher ID, and set
   `ULTIMA_MARKETPLACE_ENABLED` to `true` only when ready. Marketplace CI also
   requires `ULTIMA_V1_RELEASE_APPROVED=true` and a 1.0 or later version.
5. Push a new matching extension tag. After the three-platform tests, verified
   VSIX packaging and GitHub release succeed, approve the Marketplace deployment.
   The job uploads the same VSIX rather than rebuilding it, using a short-lived
   OIDC credential. No PAT or stored Marketplace secret is required.

To disable publishing, remove `ULTIMA_MARKETPLACE_ENABLED` or set it to `false`.
Normal pull requests and branch builds never publish. If only the Marketplace
job fails, resolve the error and re-run failed jobs rather than recreating the
GitHub release or changing an already-published version. Marketplace publication
is irreversible for a given version; do not reuse published version numbers.
Alternatively upload the verified VSIX manually in publisher management.
See [Microsoft's publishing guide](https://code.visualstudio.com/api/working-with-extensions/publishing-extension).

## Live diagnostics

1. Build Ultima with your normal CMake preset (for example, Release + Tests).
2. Open `editors/vscode` in VS Code and press **F5** to launch the Extension
   Development Host. If you already installed the extension, reload that VS Code
   window after updating its files.
3. In the Extension Development Host, open the Ultima project or any `.ult` file.
4. Add an error such as `i32 value = true;`. After a short delay, the expression
   is underlined and an entry appears in **View > Problems**.
5. Fix the error: the diagnostic clears automatically.

In Restricted Mode native checks are disabled. The extension checks **unsaved edits** by passing a temporary UTF-8 copy of the
current editor buffer to `Ultima --check`. It doesn't build an executable and
removes temporary files after each check. A new edit cancels an older check.

## Locating Ultima

By default the extension looks for the compiler in these directories, in order:

- `build-release-tests/Ultima.exe`
- `build/Ultima.exe`
- `build-release/Ultima.exe`
- `build-relwithdebinfo/Ultima.exe`

It also supports the corresponding `Ultima` filename on macOS and Linux. The search starts in the owning VS Code workspace (or the source directory
for a loose file), then a development checkout when applicable, and finally
the executable directories on PATH. An explicit override takes precedence. If the compiler is elsewhere, set its path in VS Code settings:

```json
{
  "ultima.diagnostics.compilerPath": "C:/Users/you/Documents/Projects/ultima/build-release-tests/Ultima.exe"
}
```

`"${workspaceFolder}/build-release-tests/Ultima.exe"` also works if the project
root is your workspace folder. After a missing-compiler or process error, open
**View > Output > Ultima** for details.

## Settings and commands

- `ultima.diagnostics.enabled`: enable automatic checking (default `true`).
- `ultima.diagnostics.compilerPath`: optional absolute or relative executable
  path (default empty, meaning auto-discover).
- `ultima.diagnostics.debounceMs`: typing delay (default 350 milliseconds).
- **Ultima: Check Current File**: run a check immediately from the Command Palette.

## Language server

The bundled Node.js language server starts automatically on the first navigation or
assistance request, using the VS Code extension host runtime (no separate Node.js
installation or compiler is needed). Outline, include links, completions, signatures,
hover, definitions and semantic highlighting use LSP by default. Formatting, compiler diagnostics and native
debugging remain in the extension host. Full document snapshots are synchronized
before requests, including unsaved headers. Restricted Mode disables disk reads for
header assistance; granting trust restarts the server with updated permissions.

If startup or a request fails, the existing local providers remain available.
After a crash or timeout the next eligible request retries after a bounded backoff.
Use **Ultima: Restart Language Server** to restart immediately, and inspect **View >
Output > Ultima Language Server** for startup and failure messages. Non-file virtual
schemes (other than untitled documents) use the local providers. This server is not
an external executable resolved from project settings.

## Semantic highlighting

Enabled by default for Ultima with theme-dependent colors. Declared types, functions,
methods, parameters, locals, fields, constants and enum members use standard semantic
token categories. Unresolved names, strings and comments retain TextMate highlighting.
Included symbols use the same trusted header traversal as navigation. Open-document
changes refresh other documents after a short debounce; external disk changes are
read on the next request. Disable via `[ultima]` → `editor.semanticHighlighting.enabled`
if desired. Syntax-based only: no receiver type inference, complex local declarations,
compile-time branch evaluation or compiler overload resolution.

## Limitations

- This version shows only errors the current compiler emits. For now, Ultima
  usually stops at its first error.
- VS Code uses the bundled syntax-based LSP server by default; compiler-backed
  semantic analysis is not implemented.
- The extension translates UTF-8 byte columns to VS Code UTF-16 positions and
  supports Windows CRLF source files. The compiler's source spans are currently
  single-line ranges.

## Structured diagnostics

The extension now invokes `Ultima.exe --check --diagnostic-format=json` and
reads one versioned JSON object from stdout. Source errors are mapped from
one-based UTF-8 byte positions to VS Code UTF-16 ranges. It no longer parses
terminal carets or relies on the English wording of error messages.

**Rebuild the Ultima compiler before reloading the updated extension.** An
older `Ultima.exe` cannot understand the new JSON option. If a check fails,
see View > Output > Ultima for details. `ultima.diagnostics.compilerPath` can
select the new compiler explicitly.

Human-readable `Ultima.exe --check file.ult` diagnostics are unchanged.
Currently the compiler reports the first error per file; the JSON structure
supports an array for future multiple diagnostics.

## Debug Ultima programs

Build both `Ultima` and `UltimaBuild` with a current CMake preset, then reload
(or reinstall) this extension in the VS Code window where you edit Ultima
programs. Install a native debugger extension in that same VS Code extension
host:

- Windows: Microsoft C/C++ (`ms-vscode.cpptools`). Debug builds need Clang,
  LLD and the Windows SDK configured as usual for Ultima; the driver produces
  an executable and a matching PDB.
- Linux: CodeLLDB (`vadimcn.vscode-lldb`). The executable contains DWARF.
- macOS: CodeLLDB for **externally built** executables only; automatic debug
  executable linking is not yet supported by Ultima on macOS.

Open a saved `.ult` translation unit containing `main`, select **Ultima: Debug
Active File** in Run and Debug, and press F5. Alternatively run **Ultima: Debug
Current File** from the Command Palette. When launching without a launch.json,
choose **Ultima (Native)** if VS Code asks for a debugger. The extension saves
open documents, builds with `UltimaBuild -g -O0`, and hands off to the native
debugger only on success. Output is streamed to **Output > Ultima Debug**.
The default executable is `.ultima-debug/<source-basename>.exe` (Windows) or
`.ultima-debug/<source-basename>` (Linux), beside the source. On Windows the
PDB is beside the executable. F9 breakpoints are enabled in both `.ult` and
`.hult` files. F10/F11 stepping, call stacks, threads, variables, memory and
register inspection are supplied by the installed native debugger, subject to
its capabilities and the compiler's debug metadata. A breakpoint may be
unverified if the line does not contain executable instructions.

The repository's root `.vscode/launch.json` includes **Ultima: Debug Example**,
which builds `examples/debugger_demo.ult`. Set a breakpoint in `advance` to
inspect its `point*` parameter, `previous` local and `updates` global.
The existing CMake compiler-debugging configurations are unchanged. The F5
configuration in `editors/vscode/.vscode/launch.json` still runs the extension
itself in an Extension Development Host, rather than debugging an Ultima program.

### Multi-file projects

Add an entry to your own `.vscode/launch.json`:

```json
{
  "version": "0.2.0",
  "configurations": [
    {
      "name": "Debug game",
      "type": "ultima",
      "request": "launch",
      "sources": ["${workspaceFolder}/main.ult", "${workspaceFolder}/physics.ult"],
      "program": "${workspaceFolder}/.ultima-debug/game.exe",
      "cwd": "${workspaceFolder}",
      "args": [],
      "jobs": 8,
      "optimization": "O0",
      "stopAtEntry": false
    }
  ]
}
```

Use an explicit list of `.ult` translation units, not `.hult` headers. This
also allows starting F5 while viewing an included header. `cwd` is the
program's working directory (for example, the directory containing game assets),
not the compiler's working directory. Build paths are relative to the selected
workspace folder (or the source directory when no folder is open). The build
path variables `${workspaceFolder}`, `${file}`, `${fileDirname}`,
`${fileBasename}` and `${fileBasenameNoExtension}` are supported. The native
adapter handles VS Code substitution in program arguments.

`buildArgs` accepts `--cpu`, `--features`, `--link`, `--library`,
`--object-cache`, `--header-cache`, `--link-cache`, `--link-cache-stamp`,
`--object-cache-stats`, `--header-cache-stats` and `--runtime-source`. Supply
options and their values as separate array entries. Cache directories and
native toolchain stamps follow the normal driver requirements. Output and
compiler selection are controlled by the launch configuration and extension
settings. For LTO debugging, set `"optimization": "O2"` or `"O3"` and include
`--lto` or `--lto=thin` in `buildArgs`. With ThinLTO you may also supply
`--thinlto-cache` followed by its directory. For a custom build or
macOS debug executable, set `"build": false`, supply an explicit `program`,
and optionally specify a VS Code `preLaunchTask`.

The compiler is selected using `ultima.diagnostics.compilerPath` and the
existing build-folder search. By default the companion driver is looked up
next to the selected compiler; override it with `ultima.debug.builderPath` if
necessary. The driver and compiler should come from the same release.

Debug builds wait for all worker processes to finish, rather than killing only
the driver and leaving compiler children running. The extension prevents
concurrent automatic debug builds in the same extension host. Do not build the
same executable simultaneously in multiple windows or while it is in use.
Optimized builds may show unavailable variables or non-linear stepping. Ultima
currently supplies C-compatible debug descriptions, not an Ultima-specific
expression evaluator. Native debugger installation and interactive stepping
must be verified in a real VS Code host; the Node regression tests exercise
configuration and process behavior without requiring that host.

## Document navigation

Open the Explorer **Outline** view or use **Go to Symbol in Editor** (`Ctrl+Shift+O` / `Cmd+Shift+O`). Ultima provides functions and prototypes, structs and unions, fields, methods, constants, enum members, aliases, callback types, and file-scope storage declarations. Breadcrumbs use the same document symbols.

Ctrl-click (Cmd-click on macOS by default) the quoted path in a complete `include "file.hult";` statement to open its target. Relative paths use the including file's directory, not the workspace root. Absolute paths are supported where unambiguous. Links are available in file-backed documents, including unsaved changes to existing files; missing targets are handled by VS Code.

Navigation is syntax-only, does not launch the compiler, and works in Restricted Mode. Both branches of file-scope `@comptime if` appear with conditional labels; the editor does not evaluate compile-time conditions. Incomplete or invalid source may yield a partial outline. This is not a cross-file semantic symbol index; see the syntax-based definition provider below. Rename is limited to simple scalar locals; see below. Include links use lexical path normalization and do not follow compiler-specific future search paths.

## Autocomplete and parameter hints

Type normally or press Ctrl+Space to request suggestions. Type `@` for attributes.
Core types, keywords, builtins, declared symbols, function parameters and simple
local declarations are suggested. Trusted file-backed documents also see symbols
from directly and transitively included Ultima files, preferring open unsaved
buffers. Include traversal is limited to 32 distinct files, 1 MiB per source
and 2 MiB of included text per request. Restricted Mode uses current-file
symbols only. No compiler is launched.

Type `(` or `,` in a known function call (or invoke Trigger Parameter Hints) to
see its signature and active argument. Nested delimiters and quoted commas are
ignored when counting arguments. Both compile-time branches remain syntax-only
candidates. Simple lexical scopes are recognized; loop initializer variables,
complex local declaration forms, callback calls and typed receiver/member
completion are not yet supported. No type inference or compile-time evaluation
is performed. Suggestions may be partial for incomplete code. Legacy vector and
matrix types are not offered as core builtins; source-declared aliases are
suggested when available.

## Hover and definitions

Hover over a recognized name for its declaration/signature and origin. F12 or
Go to Definition navigates to the identifier in the current file or a reachable
header. Peek Definition can show multiple candidates, including prototypes and
conditional declarations. Simple locals, parameters, struct aliases and explicit
type-qualified enum members/struct constants are supported. Unsaved headers are
preferred over disk copies. Restricted Mode uses current-file symbols only.
Builtin names have a category hover but no source destination.

This is lexical navigation, not compiler resolution: unrelated translation units,
instance member types, complex local declarations, callback targets, overload
resolution and compile-time evaluation are not supported. Ambiguous candidates
are returned together; incomplete or unsupported syntax may produce partial or
incorrect results. These providers never launch the compiler.

## Standalone language server (experimental)

Launch from this directory with `node server/main.js` (stdio, no npm dependencies).
Configure an LSP client to use the `ultima` language ID for `.ult` and `.hult`.
The server implements a subset of LSP 3.17: initialization/shutdown, full-text
synchronization, UTF-16 positions, document symbols and links, completion,
signature help, hover, definitions, full-document semantic tokens, references, document highlights and limited rename. Open unsaved documents are supported.
Set `initializationOptions.trustedIncludes` to `true` only for a trusted
workspace to allow bounded include traversal and local header reads; the
default is false. This option is fixed for the lifetime of the server.
The server never launches a compiler. It does not yet provide diagnostics or
formatting. VS Code uses this server for navigation
and assistance, with in-process providers as fallback. Run `npm test` for protocol and editor regression tests.

## References and local rename

- Shift+F12 finds uniquely resolved syntax references in the current document, its include closure, and up to 16 additional open/included documents (2 MiB source budget). No whole-workspace scan. Each candidate is resolved using its own includes; ambiguous or conditional targets are omitted. Results are incomplete for unsupported syntax and unopened dependent sources.
- Symbol occurrence highlighting uses the same resolution in the current document. Highlights are neutral (not read/write classifications).
- F2 supports simple scalar local variables in ordinary straight-line functions only. It refuses globals, parameters, aggregate members, nested blocks, calls, complex declarations, reserved names and possible collisions. The server returns versioned same-document edits; VS Code validates their ranges and old spelling before returning a WorkspaceEdit. It does not modify files directly.
- References and rename require the bundled language server; on failure no speculative edits or text-search fallback are produced. In Restricted Mode, included-header traversal remains disabled.
- Syntax-only results are not compiler-verified. Searches are bounded to 50,000 tokens and 256 same-spelling candidates per file.

## Building and running

Open a trusted local workspace with Ultima and its matching UltimaBuild companion installed.
Use **Ultima: Build** (`Ctrl+Alt+B` / `Cmd+Alt+B`) or **Ultima: Build and Run**
(`Ctrl+Alt+R` / `Cmd+Alt+R`). These commands save open files before building;
Build and Run starts the program only after the build process reports success.
No native debugger extension is needed to run. Both processes use integrated
VS Code task terminals, with separate arguments rather than a shell command.
Cancel through **Tasks: Terminate Task** (forced termination may leave driver
staging files; wait for compiler workers to stop before deleting them).

**Ultima: Select Build Configuration** selects Development (`-Odev`, default),
Debug (`-g -O0`, Windows/Linux), or Release (`-O3`) for the workspace folder.
Ordinary macOS executable builds are attempted; native debug linking remains
unsupported in this compiler snapshot. macOS and Windows have not been verified here.

By default, the active saved `.ult` is the only translation unit. The output is
a hidden/profile-specific executable beside that source, e.g.
`.ultima-development-main.exe` on Windows. With explicit project sources, the
default is `.ultima-development-project` (plus `.exe` on Windows) in the root.
Add generated executables to your project's ignore rules if desired.

For multi-unit projects, put settings such as these in `.vscode/settings.json`:

```json
{
  "ultima.diagnostics.compilerPath": "${workspaceFolder}/toolchain/Ultima.exe",
  "ultima.build.sources": ["src/main.ult", "src/math.ult"],
  "ultima.build.configuration": "Development",
  "ultima.build.jobs": 8,
  "ultima.build.program": "build/game.exe",
  "ultima.build.cwd": "assets",
  "ultima.build.args": ["--level", "test level"],
  "ultima.build.buildArgs": ["--persistent-workers", "--object-cache", "build/objects"]
}
```

Adjust names for your OS; the compiler and builder paths may be omitted if
automatic discovery finds them. Create output and cache parent directories as
required by UltimaBuild, and the run working directory, before building.
Use `ultima.debug.builderPath` for a non-companion builder location. Relative
paths are workspace-relative. The supported path variables are
`${workspaceFolder}` and (for single-file tasks) `${file}`, `${fileDirname}`,
`${fileBasename}`, `${fileBasenameNoExtension}`. Project tasks intentionally do
not depend on the active file. Run arguments are literal; arbitrary VS Code
variable/command substitutions are not supported in arguments. The extra build
options use the existing debugger allowlist, plus `--persistent-workers` and
`--link-cache-dependencies`; LTO requires Release.

**Tasks: Run Build Task** (`Ctrl+Shift+B` / `Cmd+Shift+B`) also discovers a build
task for the current file or configured workspace project when the tools are
available. Configure a default task with VS Code's **Tasks: Configure Default
Build Task** command. Example explicit project task in `.vscode/tasks.json`:

```json
{
  "version": "2.0.0",
  "tasks": [{
    "type": "ultima",
    "target": "build",
    "label": "Ultima: Project",
    "group": { "kind": "build", "isDefault": true },
    "problemMatcher": "$ultima-build"
  }]
}
```

For a fixed single-file task add `"source": "src/main.ult"`. Task-only builds
follow VS Code's task save settings; use the Ultima commands to explicitly
save all open files. Source diagnostics in the text format are matched in
Problems; other compiler/linker messages remain in the task terminal.
Build/run commands are serialized within one extension host. Avoid simultaneous
manual tasks, debugger builds, or external builds to the same output.
### Mixed-language CMake projects (0.17+)

The extension can drive an existing CMake project without replacing its build
scripts. Choose **Ultima: Select Build Backend** → `cmake` in a trusted workspace
with a root `CMakeLists.txt` (or set `ultima.build.cmake.sourceDirectory` for a
nested project). Native UltimaBuild remains the default; the compiler's own
CMake project is not selected automatically. For example:

```json
{
  "ultima.build.backend": "cmake",
  "ultima.build.cmake.generator": "Ninja",
  "ultima.build.cmake.target": "game",
  "ultima.build.cmake.configureArgs": ["-DMY_PROJECT_OPTION=ON"],
  "ultima.build.configuration": "Development",
  "ultima.build.jobs": 8,
  "ultima.build.args": ["--level", "test level"]
}
```

Install CMake (3.15+ recommended) and the required generators and compilers.
Development maps to `RelWithDebInfo`, Debug to `Debug`, Release to `Release`.
The default binary directory is `.ultima-build/cmake/<configuration>`; add
`.ultima-build/` to your project's ignore rules. To reuse an existing build
folder set `ultima.build.cmake.buildDirectory`; the cache must belong to this
project and changing generators requires a fresh build directory. Set
`ultima.build.cmake.cmakePath` for a non-PATH CMake executable.

**Ultima: Configure CMake** generates the project and requests a client-specific
CMake File API codemodel. **Ultima: Select CMake Target** lists targets in the
selected configuration, with the count of `.ult` and `.hult` sources explicitly
reported by CMake. Build and Build and Run configure first, then build via
`cmake --build`; Build and Run selects and builds one executable target (choose
it explicitly if multiple exist), reads the artifact path from the codemodel,
and launches only after success. For already configured projects Ctrl+Shift+B
also discovers a build-only CMake task. Run uses `ultima.build.cwd` and `args`;
`program`, `sources` and `buildArgs` are native-backend settings, not CMake flags.
No compiler lookup is required to drive CMake unless automatic toolchain injection is enabled. Target discovery is limited to
512 targets, 4 MiB per metadata file and 32 MiB of metadata total. Do not run simultaneous build tools
against the same binary directory.

This does not register Ultima as a first-class CMake language. Use the bundled
native target modules below, or your own custom commands/imported objects,
with suitable C ABI declarations. C, C++ and Swift are handled
by the project's configured compilers, not the extension. Custom command inputs
not listed in target sources may be absent from the codemodel. Cross-target execution, CMake Tools state synchronization and automatic CMake F5 builds are
not implemented; use the dedicated CMake debug command below or configure an external executable with `build: false`.
**Configure presets (0.19+):** use CMake 3.21+ and **Ultima: Select CMake
Configure Preset** to choose from CMake's available configure presets (including
`CMakeUserPresets.json`). CMake handles inheritance, conditions, environment
and toolchain settings during configure. The extension deliberately passes `-B`
and `-DCMAKE_BUILD_TYPE` to override the preset's binary directory and build
configuration; by default it uses `.ultima-build/cmake/preset/<preset>/<configuration>`.
Clear `ultima.build.cmake.generator` when selecting a preset. The preset's
other cache values apply unless explicitly overridden by `configureArgs`.
Build uses `cmake --build <directory>`, not a build preset. Preset environment
variables are not automatically carried into subsequent builds or debugger
launches; projects requiring them must arrange their environment separately.
Only simple ASCII preset names (letters, digits, underscore, dot, plus, hyphen,
starting with a letter, digit or underscore) are listed/supported. Explicit
build directories should not be shared by incompatible presets.

**Compiler/runtime configuration:** set `ultima.build.cmake.autoToolchain` to
`true` to inject the compiler found by the existing compiler discovery logic
and, if present, its sibling `ultima-runtime.obj`. This is opt-in because it
can override values supplied by a preset. Explicit `-DULTIMA_COMPILER=...`
in `configureArgs` disables injection; explicit runtime settings are preserved.
The injection clears unused runtime cache entries to avoid retaining an old
runtime when switching compilers. With the bundled module use
`ultima_add_runtime(rt)` to consume `ULTIMA_RUNTIME_OBJECT` or
`ULTIMA_RUNTIME_SOURCE`; explicit `SOURCE` or `OBJECT` arguments still win.
A sibling runtime is a convention, not proof of ABI compatibility. Check that
compiler, runtime and native linker agree. When disabling injection or switching
to project-owned toolchain settings, use a fresh build directory or clear the
previous cache variables manually. No compiler/runtime is downloaded by CMake.

**Debugging mixed-language targets:** select Debug or Development, select an
executable target (or use the only executable), and run **Ultima: Debug CMake
Target**. The extension saves files, configures, builds the exact target, then
reads the executable from the refreshed CMake File API reply. Failed/canceled
builds never launch the debugger. Install Microsoft C/C++ on Windows or
CodeLLDB on Linux/macOS. The native adapter handles breakpoints and stepping;
actual debug information depends on your project's flags and compiler support.
The existing F5/Ultima debug configuration is unchanged.

The existing live Ultima diagnostics are independent of CMake flags. Keyboard
shortcuts remain Ultima-editor-specific; use the Command Palette or build
tasks from C, C++ or Swift files.


### Native Ultima targets in CMake (0.18+)

Copy both `cmake/Ultima.cmake` and `cmake/UltimaCompile.cmake` from this
extension into your project's `cmake/` directory (they are also included in
the VSIX). Keep both files together. They are independent of VS Code and do
not require Node.js. Use CMake 3.21+ and a Ninja, Ninja Multi-Config or
Makefiles generator with a matching native compiler/toolchain.

```cmake
cmake_minimum_required(VERSION 3.21)
project(Game LANGUAGES C CXX)
include(cmake/Ultima.cmake)

# Set via -DULTIMA_COMPILER=/absolute/path/to/Ultima if not on PATH.
# Supply the runtime from the same compiler build/release, once per final link.
ultima_add_runtime(ultima_rt OBJECT "${ULTIMA_RUNTIME_OBJECT}")

# Directly add native Ultima translation units to an existing C/C++ target.
add_executable(game main.cpp)
ultima_target_sources(game SOURCES gameplay.ult physics.ult)
target_link_libraries(game PRIVATE ultima_rt)
```

Configure and build (paths are examples; Windows may use `.exe`):

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DULTIMA_COMPILER=/path/to/Ultima \
  -DULTIMA_RUNTIME_OBJECT=/path/to/ultima-runtime.obj
cmake --build build --parallel
```

A simple C ABI example, `gameplay.ult`:

```c
extern i32 c_double(i32 x);
i32 ultima_square(i32 x) { return c_double(x * x); }
```

`main.cpp`:

```cpp
#include <cstdint>
extern "C" std::int32_t ultima_square(std::int32_t x);
extern "C" std::int32_t c_double(std::int32_t x) { return x * 2; }
int main() { return ultima_square(3) == 18 ? 0 : 1; }
```

Use exact matching ABI types and C linkage. Do not define an Ultima `main`
if the host already provides one. The compiler cannot validate C ABI
compatibility across separate translation units. See the compiler's
external-functions documentation for supported ABI types. Never pass C++
objects or Swift-native types directly through this interface.

For a reusable static archive (including Swift consumers):

```cmake
# Enable C or CXX in project() even for a Swift application.
ultima_add_library(gameplay SOURCES gameplay.ult)
target_link_libraries(gameplay PUBLIC ultima_rt)
# game is a normal C, C++ or Swift executable target.
target_link_libraries(game PRIVATE gameplay)
```

Swift projects should use an imported C module/bridging header declaring the
same native functions and link the static archive. Do not attach generated
Ultima objects directly to a Swift target: CMake's Swift rules can omit
external objects. A Swift project may enable `C Swift` and use `-I` pointing
to the directory containing a C module map, then `import` that module.

`ultima_add_runtime(rt SOURCE /path/to/ultima/src/runtime.c)` is an alternative
when C is enabled and the matching runtime's relative include tree is intact.
The runtime uses C23 and the Unix math library where needed. The module does
not ship or download the compiler, runtime or standard library. For an existing
in-tree compiler executable target, pass `COMPILER Ultima` to either source
function; CMake then tracks and builds the compiler target first. Otherwise
`COMPILER` or `ULTIMA_COMPILER` is an explicit executable path, with PATH lookup
as the final fallback. Optional `DEPENDS` accepts existing literal extra files.

Each `.ult` is compiled using `-c`, `-o` and `--depfile`. Headers are tracked
by the compiler's depfile, not guessed by the editor. `.hult` files should
be included, not separately compiled. Objects have target/source-specific
names and configuration-specific directories; changes to the compiler,
flags, source, or discovered header dependencies trigger recompilation.
Debug uses `-O0 -g`, Release `-O3`, MinSizeRel `-Os`, RelWithDebInfo
`-Odev -g` and other/empty configurations `-Odev`. Partial outputs are
removed on compiler failure or missing depfile. The module leaves `.ult`
files in the CMake codemodel for extension target discovery.

Limitations: native host ABI only, no `enable_language(Ultima)`, Visual Studio
or Xcode generator support, generated source paths, shared-library targets,
LTO/PGO, universal macOS binaries, or cross-compilation. Explicitly match architectures, CRT, toolchain,
and runtime versions, particularly on Windows; the module cannot validate
object ABI compatibility at configure time. Use the native CMake backend from
0.17 for editor orchestration. `ultima_target_sources` must be called in the
consumer's declaring directory. Do not build simultaneously in the same
binary directory. The modules' graph tests use a test double; to run the real
compiler ABI smoke test on a POSIX host, set `ULTIMA_TEST_COMPILER` to a built
Ultima executable and run `python -m unittest discover -s test -p test_cmake_module.py`
from `editors/vscode`.


## Managed compiler installation (0.12+)

Open a trusted local Ultima file. If no compiler is found, the extension offers
to find one, or use **Ultima: Install Compiler** from the Command Palette.
**Ultima: Check for Compiler Updates** checks the stable managed channel and
**Ultima: Managed Compiler Status** displays the selected managed version.
Set `ultima.toolchain.checkForUpdates` in user settings to `true` for an update
check on extension activation. Network access is otherwise initiated by the
user. Every installation/update requires confirmation. Nothing is added to PATH.

Compiler resolution order is unchanged except for a final managed fallback:
explicit `ultima.diagnostics.compilerPath` (even if invalid), owning workspace
builds, extension checkout builds, PATH, then the managed compiler. The
companion `UltimaBuild` is selected beside the compiler unless explicitly
configured. Managed binaries are stored in extension global storage, not in
the checkout. Old versions are retained to avoid disrupting running builds
or other VS Code windows; manual cleanup is possible after closing all editors.
The installer never silently falls back to an older release on checksum failure.

### Compiler release contract (proposed for the core compiler maintainer)

The supplied compiler snapshot does not publish binary packages yet. The
following version-1 contract must be implemented on the compiler release side
before managed installation works against real releases. It is independent
of `vscode-v*` extension releases. The extension queries the public
`nickbedner/ultima` GitHub repository, up to 150 recent releases, and selects
the highest stable compatible `vMAJOR.MINOR.PATCH` or `ultima-vMAJOR.MINOR.PATCH`
tag (drafts and prereleases excluded). Supported extension-host targets are
`win32-x64`, `win32-arm64`, `linux-x64`, `linux-arm64`, `darwin-x64`, and
`darwin-arm64`; each requires its own published assets. Architecture is that
of the VS Code extension host, including a remote host if it has local storage.

For a compiler release, publish `ultima-toolchain-<target>.json` and the files
it names as individual release assets. GitHub's release asset `digest`
must contain a SHA-256 hash for every file and the manifest itself. Example
structure (replace sizes/hashes with the actual byte counts and hashes):

```json
{
  "schema": 1,
  "version": "0.12.0",
  "target": "win32-x64",
  "files": [
    {
      "asset": "ultima-win32-x64.exe",
      "path": "bin/Ultima.exe",
      "size": 123456,
      "sha256": "<64 lowercase hex digits>",
      "executable": true
    },
    {
      "asset": "ultimabuild-win32-x64.exe",
      "path": "bin/UltimaBuild.exe",
      "size": 123456,
      "sha256": "<64 lowercase hex digits>",
      "executable": true
    }
  ]
}
```

On Linux/macOS use `bin/Ultima` and `bin/UltimaBuild`. Include all required
runtime objects, libraries, headers, standard library files and other
redistributable files at their actual relative paths; the example is only the
minimum file shape, not a complete compiler bundle. The core release producer
must smoke-test the installed layout, including native link and platform SDK
requirements. Compiler releases need not match the extension version.

Assets must have unique names and safe relative ASCII paths; no links,
archives, shell scripts run by the installer, or path traversal. Limits:
100 files per target, 256 MiB per file, 1 GiB total, 256 KiB manifest.
Downloads are HTTPS-only with restricted GitHub redirect hosts; hashes and
sizes must agree with the manifest and GitHub release metadata before the
new selection is committed. Each file is buffered in memory individually.
Checksums detect corruption, not compromise of the trusted release publisher.
Proxy-only networks may need to configure a compiler manually; no proxy-specific
support is provided by the installer. No compiler is executed by the installer.

## Workspace symbol search

Use Ctrl+T (Cmd+T on macOS), or Go to Symbol in Workspace, to search types,
functions, globals, aliases, constants and aggregate members. Search accepts
case-insensitive prefixes, substrings, qualified names and subsequences.
Unsaved open documents replace disk results, and untitled documents are included.
Trusted local workspace folders are indexed on demand; no compiler is launched.
Restricted Mode and the local fallback search open documents only.

The in-memory disk index reuses unchanged file metadata and refreshes on
file events or after a one-second snapshot lifetime. Hidden directories,
node_modules, common build/output directories and discovered symlinks are skipped.
Search is intentionally bounded (32 roots, 4096 source files, 24000 directory
entries, 32 MiB source, 1 MiB/file, 60000 indexed symbols, 250 results, and a
cooperative two-second scan deadline). Large workspaces may return partial
results; this is not a compiler-resolved cross-workspace reference index.

## IntelliSense performance

The bundled client sends coalesced incremental document edits when smaller than a full snapshot. Retained client snapshots are capped at 8 MiB of UTF-16 payload; larger or evicted snapshots use full synchronization. The server caches closed-file header indexes (128 entries, 4 MiB of source bytes, least recently used eviction) and checks filesystem metadata on each hit. Open documents reuse their versioned analysis; unsaved buffers take precedence. Watcher events clear the header cache. The current parser still reparses changed documents on demand; this is incremental synchronization, not an incremental compiler parser.


## Real VS Code integration tests

The fast `npm test` suite uses Node.js only. To exercise the actual extension
host, use Node.js 22+ (CI uses 24) and Microsoft's test-electron runner:

```sh
npm install --no-save --package-lock=false --ignore-scripts @vscode/test-electron@3.1.0
npm run test:e2e
```

On headless Linux, use `xvfb-run -a npm run test:e2e`. The runner downloads
VS Code Stable by default. Set `ULTIMA_E2E_VSCODE_VERSION` to an explicit
version, or `ULTIMA_E2E_VSCODE_EXECUTABLE` to an existing desktop executable.
The harness uses a disposable workspace and isolated user/extension directories,
with third-party extensions disabled. It tests both language associations,
Outline, include navigation, completion, signature help, hover, definitions,
semantic tokens, references, unopened workspace symbols, unsaved edit sync,
server restart, local rename and formatting. It also checks build/debug command
and debugger contribution registration, but does not launch a native debugger.

On macOS/Linux the diagnostics smoke test uses an executable test double for
the compiler JSON protocol. On Windows it is skipped unless you supply a real
compiler via `ULTIMA_E2E_COMPILER` (absolute executable path); this variable
also enables native compiler diagnostics on other platforms. No native builds,
linking or adapter breakpoints are exercised by this suite.

To test the packaged runtime locally, first run `npm run package`, then
`python test/e2e/stage.py dist <new-directory>` and set
`ULTIMA_E2E_EXTENSION_PATH` to that directory before `npm run test:e2e`. The
CI matrix tests this exact verified VSIX content in development-host mode,
not a Marketplace installation. Packaging and all three editor jobs must
pass before release publication. Test tooling is never bundled into the VSIX.

## Experimental native IntelliSense

The current compiler's diagnostic interface is not a symbol-query API.
`ultima.intellisense.compilerQueries` (off by default) enables an experimental
local compiler adapter for hover, go-to-definition, completion, signature help
full-document semantic highlighting, references, occurrence highlights and paired
rename operations (when individually advertised). It uses the same
compiler discovery as diagnostics, requires workspace trust, and sends open
local Ultima document snapshots to the selected local compiler process. No
network is used. Older compilers, unsupported queries and failed requests
fall back to the existing language server. Restart Language Server also
clears capability negotiation. See [IDE-PROTOCOL.md](IDE-PROTOCOL.md) for the
proposed compiler-agent contract. The compiler must implement it separately;
the standalone LSP server and unadvertised IDE features remain syntax-based.
The core integration handoff and source-repository conformance commands are
collected at the end of [IDE-PROTOCOL.md](IDE-PROTOCOL.md). They share the
editor capability and installer manifest validation; a real compiler and
platform release assets are required for native acceptance.
Native results are validated before reaching editor providers; unsupported or
incomplete native read-only results preserve the existing LSP fallback. A
compiler-advertised rename operation that fails or returns incomplete analysis
is refused rather than silently replaced with a heuristic edit. Native rename
can edit only open local Ultima documents, and cross-file edits must stay in
one trusted workspace folder. The compiler must prove that no required edits
are missing (including closed files) or return unavailable. The existing
conservative local rename remains available when the native pair is not advertised.

When an opted-in compiler additionally advertises `sessionTransport: ndjson-v1`,
IntelliSense reuses one native compiler process instead of launching one per
query. This is a transport extension, not a change to semantic analysis. With
`sessionOverlays: delta-v1`, the editor sends an acknowledged full snapshot
first, then only changed overlays, UTF-16 splices and closed-file removals
when smaller. Other session-capable compilers still receive full snapshots.
A concurrent query uses the independent one-shot interface; a failed
acknowledgement discards the worker and falls back to a full one-shot query. The compiler is responsible
for validating and bounding its retained frontend caches. Transport failures
fall back to the existing one-shot protocol; an idle worker exits after 30 seconds.
Changing IntelliSense or diagnostics settings, restarting the language server,
or disposing the extension stops the worker. No native session is started for
compilers that do not advertise the transport.

### Native diagnostic queries and Quick Fixes

With experimental compiler queries enabled, live checks first try the
compiler's advertised `diagnostics` method. The existing `--check` path
remains the fallback for older compilers, unavailable results, untitled
files and busy native sessions. Native diagnostics include codes, four
severities and related locations in open overlays. Only the checked file
is published; other open files are checked independently. Changes to open
Ultima overlays reschedule checks for other opted-in documents.
Compiler-supplied Quick Fixes appear in the lightbulb menu; they are never
automatically applied. Only edits to the active document are supported.
Selecting a fix rechecks the compiler and refuses stale or changed results.
Closed dependency changes are checked by the compiler on each query;
external disk edits do not automatically trigger editor checks.

### Native inlay hints

With `ultima.intellisense.compilerQueries` enabled and a compiler advertising
`inlayHint`, the editor can display inferred types and argument parameter names
inline. Both `ultima.intellisense.inlayHints.types` and
`ultima.intellisense.inlayHints.parameters` default to true, and can be toggled
independently; VS Code's `editor.inlayHints.enabled` controls overall display.
Hints are read-only plain text, requested for the editor's visible range,
and refreshed on open Ultima overlay or relevant setting changes. Unavailable
or invalid compiler results produce no hints rather than guessed types.
The supplied compiler snapshot does not yet implement this optional protocol.

### Native call and type hierarchy

With `ultima.intellisense.compilerQueries` enabled and a compatible compiler,
use **Show Call Hierarchy** or **Show Type Hierarchy** from the editor context
menu. Call hierarchy shows direct callers and callees with call sites in the
original translation unit. Type hierarchy navigates explicit alias and
typedef declaration relationships, not inheritance. The compiler must advertise
the matching prepare and expansion methods. Open the relevant source/header
files first: this initial implementation only accepts locations in supplied
open snapshots. Reopen the hierarchy after editing or changing settings.
No graph is guessed when native analysis is unavailable. See IDE-PROTOCOL.md;
the supplied compiler snapshot does not yet implement these methods.

### Native CodeLens

With experimental compiler queries enabled and a compiler advertising
`codeLens`, reference and distinct caller counts appear above declaration
lines. Counts explicitly cover open source snapshots in the current translation
unit, not the entire project. Click a count to refresh and peek at the matching
source locations. The extension never runs compiler-provided commands.
`ultima.intellisense.codeLens.references` and
`ultima.intellisense.codeLens.callers` both default to true; VS Code's
`editor.codeLens` controls overall visibility. Unsupported compilers produce no
native lenses; ordinary reference navigation remains available.

## Documentation comments

Use contiguous standalone `///` lines immediately above a declaration. Plain text, `@param name description`, and `@return` (or `@returns`) are supported. Documentation appears in syntax-based hover, completion and signature help, including trusted included headers. Native compiler responses retain priority when enabled. Documentation is not interpreted as executable or trusted Markdown.

```ultima
/// Adds two values.
/// @param a First value.
/// @param b Second value.
/// @return Their sum.
i32 add(i32 a, i32 b) { return a + b; }
```

Place the cursor in a supported function or method declaration and run **Ultima: Generate Function Documentation**. The command inserts editable placeholders and refuses existing documentation, ambiguous declarations or unsupported parameter shapes. Comments are associated with their own declaration; prototype comments are not automatically merged with definitions.

### Include assistance

Inside a quoted `include` path, type a forward slash or request completion to
see matching directories and `.hult` files relative to the including source.
Suggestions only scan trusted local workspace directories (or the containing
directory for a loose file), skip symlinks and use bounded directory reads.
For exact `unknown identifier` and `unknown function` diagnostics, Quick Fix
can suggest matching top-level declarations from indexed headers in the same
workspace folder. Suggestions are syntax-based, not proof that a header will
resolve an error; choose a candidate explicitly. Existing includes, known
local names, conditional declarations and internal declarations are excluded
where the bounded index can identify them. The action rechecks the header and
document version before inserting one include at the start of the file.
No automatic source edits, system header discovery, or compiler changes.

### Include cleanup and unnecessary code

Exact repeated standalone `.hult` includes in the leading unconditional header
block receive a hint and an explicit Quick Fix. Ultima's parser tracks file
identity and includes a file once per translation unit. **Ultima: Organize
Includes (Remove Exact Repeats)** previews the count and asks for confirmation
before removing repeated lines. It never sorts includes, removes first
occurrences, normalizes paths, touches conditional includes, or runs on save.
The scan stops at the first non-simple directive and is limited to 256 Ki UTF-16
units and 512 directives. Disable hints with `ultima.diagnostics.duplicateIncludes`.
Native diagnostics may additionally tag compiler-confirmed unnecessary or
deprecated code (including unused includes and dead code). Those require the
experimental compiler protocol; no syntax-only unused-symbol guesses or
automatic unused-header removal are performed.

## Testing panel

Create a saved file named `math.test.ult` in a trusted local workspace:

```c
i64 main() {
  i64 sum = 2 + 2;
  if (sum != 4) {
    return 1;
  }
  return 0;
}
```

Open the VS Code Testing view to discover, run or debug it. Each file is a
standalone executable with its own `main`; this is an editor convention, not a
new language attribute or compiler test framework. Exit code zero passes,
nonzero or timeout fails, and compilation errors are reported separately.
Test output is available in the Testing view. Named cases and optional CTest
registrations are described below.

Tests use the existing compiler and UltimaBuild discovery, but not the
application's build sources, CMake target, output or arguments. Configure
`ultima.testing.buildArgs`, `ultima.testing.args`, `ultima.testing.jobs`
(default 4), `ultima.testing.buildTimeout` (60 seconds), and
`ultima.testing.runTimeout` (15 seconds) independently. Tests run sequentially
from the owning workspace root, are built in unique temporary directories,
and require saving dirty files before launch. The controller discovers at most
512 files across local roots, excludes common generated directories, and
refreshes on file creation/deletion or explicit refresh. Set
`ultima.testing.enabled` to false to disable discovery for a folder.

Debug one test at a time with Microsoft C/C++ on Windows or CodeLLDB on Linux.
Debug builds on macOS are not supported by the current compiler integration.
Debugger launches are not scored as pass/fail; run the test normally for a
result. Debug executables are retained until session termination. Interrupted
editor sessions may leave temporary files. Process cancellation terminates the
POSIX process group; on Windows only the direct process is guaranteed to stop.
Output capture is capped at 128 KiB per process. No shell or interactive stdin
is used. No test runs automatically on discovery.


### Named test cases and CTest

Set `ultima.testing.cases` in workspace settings to provide independent cases
for a standalone test (keys use workspace-relative forward-slash paths):

```json
{
  "ultima.testing.cases": {
    "tests/math.test.ult": [
      { "name": "sum", "args": ["sum"], "stdin": "2 3\n", "stdout": "5\n" },
      { "name": "invalid", "args": ["bad"], "exitCode": 1, "stderr": "invalid\n" }
    ]
  }
}
```

Cases appear as separate Testing panel entries. Unconfigured files retain the
single default test. Case arguments override global test arguments; stdin is
literal UTF-8 and closed after writing. An omitted expected stream is not
checked; an empty string expects no output. CRLF is normalized to LF but all
other whitespace is exact. A truncated capture cannot satisfy a stream check.
Each case is compiled independently. Debugging a case with configured stdin
is not supported. Expected exit codes range from 0 to 255.

To discover existing CMake tests, first configure and build the project, then set:

```json
{
  "ultima.testing.ctestBuildDirectory": "build",
  "ultima.testing.ctestConfiguration": "Debug"
}
```

CTest 3.21+ is required (override `ultima.testing.ctestPath` if needed).
The build directory must contain CTestTestfile.cmake and resolve within the
trusted workspace. Clear the directory setting to disable discovery. Refresh
Testing after reconfiguring CMake. The extension does not build CTest targets;
use your existing build workflow first. CTest controls fixtures, working
directories and environment; selecting a test can also execute its fixtures.
Results are read from a fresh bounded JUnit report and fixture failures are
not counted as passes. CTest debugging is not supported. The overall run
uses `ultima.testing.runTimeout` (including fixture execution). The combined
512-item discovery cap applies to cases and CTest registrations. CTest JSON
and JUnit report size are limited to 2 MiB each.

### Coverage integration status

The supplied compiler exposes PGO instrumentation, not source line/branch
coverage. PGO counts are not interchangeable with source coverage. A future
coverage profile needs an explicitly selected instrumented build mode, isolated
per-run reports with source paths and executable line/branch mappings, and a
verified merge strategy for multiple tests. No coverage percentages are
reported or inferred from test pass/fail results in this release.

## Benchmarks and compiler profiling

Create a standalone `*.bench.ult` with an ordinary `main` and a representative workload. Run **Ultima: Run Benchmark** with that file active, or pick a benchmark from the workspace. The extension saves source files, builds once using UltimaBuild in a temporary directory, then runs two warmups and seven measured fresh processes by default. Release (`-O3`) is the default configuration. The Ultima Performance output channel reports separate build time, median/min/max and all samples. Return zero for successful execution. A failure, cancellation or timeout prevents comparison and baseline storage.

Use **Save as Baseline** after a successful run to store its measurements in local VS Code workspace state (up to 128 entries). Future runs compare medians against that baseline using a configurable 10% threshold; they never overwrite it without explicit selection. Matching keys include host, source path, compiler and builder file metadata, configuration, arguments and sample settings. Source contents may change intentionally. Changes in runtime libraries, system load, power state and environment are not tracked; this is a heuristic, not a statistical performance guarantee. Measurements include process startup, shutdown and captured output, not just the workload. Use sufficiently long, reproducible workloads, minimize printing, and repeat comparisons on an idle machine. There is no automatic CI failure or per-function sampling profiler.

**Ultima: Profile Compiler** profiles the saved active `.ult` file using the compiler's `--profile-compile=json` interface. Select semantic checking or object compilation. Output includes compiler total, process wall time, individual stages, overlapping detail, compile-time budget units and the raw record (including available arena statistics). It uses the selected optimization profile but does not inherit project build/cache flags or link the executable. Compiler-side support for version-1 profiling is required.

Settings under `ultima.benchmarks`: `configuration`, `samples`, `warmups`, `regressionPercent`, `jobs`, `buildTimeout`, `runTimeout`, `args`, `buildArgs`. Commands require a trusted local workspace and explicit invocation. They do not modify the compiler or existing build outputs. On Windows cancellation guarantees direct-child termination only, as for standalone tests.

## Generated code inspection

Open a saved `.ult` file in a trusted local workspace and run **Ultima: Inspect Native Assembly**, **Ultima: Inspect LLVM IR (Pre-link)**, or **Ultima: Compare Generated Code**. Select optimization levels. The commands save open files and compile the active translation unit alone in a private temporary directory, without linking or running the program. Native disassembly uses `-c` and `llvm-objdump -d`; it shows machine instructions and bytes in the object, not compiler assembly source or the final linked executable. All seven documented optimization levels are available. LLVM IR uses `-c --lto` and `llvm-dis`, so only `-O2` and `-O3` are supported by this compiler snapshot. The result is **full-LTO pre-link IR**, not ordinary non-LTO IR or post-link IR. LTO restrictions (including inline/naked assembly and per-function `@optimize`) apply.

Install LLVM tools compatible with the compiler's LLVM version, or configure `ultima.inspection.llvmObjdumpPath` and `ultima.inspection.llvmDisPath`. Empty settings search beside the compiler and then absolute PATH directories. Explicit paths are authoritative. The commands use default native target options; they do not inherit project CMake, CPU, feature, debug, PGO, cache or link flags. Compare mode shows a read-only VS Code diff; outputs are snapshots, not live source mappings. Open source edits invalidate in-flight results; external disk changes are not tracked. The per-process timeout defaults to 120 seconds (`ultima.inspection.timeout`), capture is limited to 2 MiB and artifacts to 64 MiB. At most 16 generated documents are cached; close some to make room if all are open. Temporary artifacts are removed after completion. Windows process cancellation guarantees direct-child termination only.


### Object metrics

Run **Ultima: Inspect Object Metrics**, or select `metrics` in **Ultima: Compare Generated Code**, to inspect native objects at any supported optimization level. Uses the same compiler, `llvm-objdump` discovery, trust, temporary artifacts and cancellation rules as native disassembly. The report includes physical object file bytes, logical TEXT/DATA/BSS section sizes, per-section sizes, explicit ELF function/object symbol sizes, and decoded instruction row counts grouped by disassembly labels. COFF and Mach-O symbol sizes are unavailable in this output and are not inferred. A zero ELF symbol size may mean unspecified. Section types are reported by LLVM; BSS sizes need not occupy disk bytes and symbol aliases may overlap. Static counts include decoded padding instructions, exclude data directives and undecodable rows, and are not dynamic instruction counts or exact function boundaries. Comparing levels produces signed numeric differences and section size changes in one immutable text document. This measures standalone native objects before linking; it does not predict executable size, speed, or linker dead stripping. Unsupported object layouts or missing tables are rejected. The same 2 MiB capture/report limit applies.

## Native CPU profiling

Run **Ultima: Prepare Profiling Executable** on a saved `.ult` file, select an optimization level (normally `O3`) and choose a parent folder. A fresh `ultima-profile-*` directory contains the executable and any generated debug information (including a PDB on Windows when the compiler supports it). The standalone build uses `UltimaBuild` with `-g` on Windows and Linux; the supplied compiler cannot automatically link a debug build on macOS. For multi-file, CMake, or mixed-language projects, build your normal executable with debug symbols externally instead.

Run **Ultima: Profile Native Executable** and select the executable and a parent folder. The workload runs from the selected workspace root, with `ultima.profiling.args` passed as literal arguments. No shell, administrator elevation, automatic installation, or system-wide recording is used.

- **Linux:** install a compatible `perf` with access to user-mode CPU-clock events. The extension records at 99 Hz by default with DWARF call stacks and saves `perf.data` and `report.txt`. The report shows self overhead and sampled call graphs, not exact invocation counts or wall-clock percentages. The recording must finish before the configurable deadline (30 seconds by default); a timeout or cancellation discards the incomplete capture. `perf` caps sample data at 96 MiB; the extension rejects files above 128 MiB. A size limit can shorten recording. Keep the original executable and symbols for subsequent decoding. Kernel permissions, missing symbols, and unsupported events can limit results.
- **macOS:** install Xcode Instruments and select the correct Xcode developer directory. The extension calls `xcrun xctrace record` with the Time Profiler template and time limit, then exports the trace table of contents. Open the saved `profile.trace` bundle in Instruments for hotspots and call trees. Trace bundle size is not capped; the recording duration is capped. Instruments may require permissions or signing.
- **Windows:** automatic ETW recording is deliberately not implemented. Prepare a profiling executable with symbols, then use Visual Studio's CPU Usage profiler or Windows Performance Recorder and Windows Performance Analyzer (Windows Performance Toolkit). Select CPU usage, start your own recording, run the executable, stop the recording you started, and inspect CPU Usage (Sampled) with the matching PDB. Do not stop an unrelated recording. The extension never starts or stops WPR.

Settings under `ultima.profiling`: `duration` (1–120 s), `frequency` (Linux, 1–499 Hz), `args`, `perfPath`, `jobs`, `buildTimeout`. Reports are shown in **Ultima Native CPU Profile** and saved next to the trace. A valid recording is retained when report export fails or exceeds the 2 MiB output limit. Canceling or failing a build/record removes its fresh output directory. Cancellation uses the shared process runner; independently detached processes and Windows compiler descendants may survive cancellation. No native profiling action runs automatically.

## CPU flame graphs and profile comparison

Run **Ultima: Open CPU Flame Graph** to select folded stacks (`root;caller;leaf 42` per line), CPU-clock `perf script` text, or on Linux a native `perf.data` recording from the previous profiling command. Text imports work on all platforms; export Instruments or Windows traces to compatible folded stacks with an external tool first. For explicit Linux text export: `perf script -i perf.data -F tid,time,event,ip,sym,dso > profile.perf`. The parser accepts CPU-clock samples, with leaf-first frame lines or an inline frame. It counts events, not sample periods, and rejects unsupported formats or truncated decoder output. Perf symbols are grouped by symbol and module basename (different modules with the same basename or unresolved symbols can merge).

**Ultima: Compare CPU Profiles** selects a baseline and a current profile. Use the same workload, input, event, sampling configuration and units for both recordings. Width is the average of the two normalized inclusive shares; red indicates an increase, blue a decrease, gray unchanged. The table lists complete stack weights and percentage-point changes. A change in share is not a measurement of elapsed time or speedup. Click or keyboard-activate a frame to zoom; use Parent or Reset zoom to navigate and Highlight to find names. The display is root at the bottom, aggregated, not a chronological timeline.

Imports require trusted local workspaces and explicit file selection. Limits: 8 MiB decoded text, 128 MiB perf data, 10,000 distinct stacks, 20,000 tree nodes, 128 frames per stack; narrow/deep graph frames may be hidden until zoomed. Native trace decoding has a 30-second deadline. Files are never changed and no webview network requests or file resources are allowed. Binary perf decoding requires Linux perf (`ultima.profiling.perfPath` or PATH).

## Memory profiling

**Ultima: Profile Peak Memory** runs a selected native executable on Linux using `/usr/bin/time` (GNU time, not the shell builtin). It uses the selected workspace as working directory, `ultima.profiling.args`, and the existing recording deadline. The workload must exit successfully; canceled/failed runs do not produce comparison reports. A new `ultima-memory-*` directory contains `time.txt` and `memory.json`. Peak RSS is measured in GNU time KiB and reported in bytes; it includes resident non-heap memory and is not total allocated bytes or the sum of concurrent process-tree RSS. The workload is not rebuilt automatically; use Prepare Profiling Executable or your normal project build. No shell or elevation is used. macOS and Windows automated recording are not supported.

**Ultima: Open Memory Profile** imports a saved `memory.json` or a Valgrind Massif text report on any platform. Generate a heap report externally, for example `valgrind --tool=massif --massif-out-file=massif.out ./program` (install Valgrind yourself). Use matching Massif settings, particularly stack/page accounting, when comparing runs. The report gives the largest recorded total (useful heap + allocator overhead + measured stacks), and up to 20 leaf allocation paths at the detailed snapshot with the largest useful heap. Grouped below-threshold allocations remain grouped; this is not allocation frequency or cumulative traffic. The largest recorded total and largest detailed useful-heap snapshot may differ. Massif sampling can miss short peaks; its numbers are not RSS. Tree/counter inconsistencies or unsupported formats are rejected.

**Ultima: Compare Memory Profiles** selects baseline and current files and reports absolute and percentage changes for matching backends. RSS reports must have matching working directories and arguments; Massif reports must have matching time units. Executables may differ intentionally. The extension cannot verify identical inputs, environment, allocator or profiler settings; use reproducible workloads. No automatic regression threshold, CI failure or baseline overwrite. Imports require a trusted local workspace and are limited to 8 MiB, 10,000 snapshots, 50,000 tree rows per snapshot and depth 128. All reports appear in the Ultima Memory Profile output channel; imported files are never modified.

## Memory error inspection

**Ultima: Run Memcheck** runs a user-selected executable under Linux Valgrind (install it separately; configure `ultima.profiling.valgrindPath` if needed). Use **Ultima: Prepare Profiling Executable** first for a standalone debug-symbol build, or select your own existing project executable. The command uses `ultima.profiling.args` and `ultima.profiling.duration` (30 seconds by default), full leak checking, origin tracking, no child tracing, and error exit code 97. It does not change the normal build or enable instrumentation in the compiler. Select an output parent folder; the completed text report is saved in a new `ultima-memcheck-*` directory. A nonzero target exit is reported separately; 97 alone is not proof of a detected memory error. Incomplete or canceled runs are discarded. Valgrind can be very slow; increase the deadline if necessary. The file read limit is 8 MiB, not a hard bound on Valgrind's disk output while running.

**Ultima: Open Memory Error Report** imports existing Memcheck text and symbolized AddressSanitizer/LeakSanitizer text reports on any platform. This does not compile with ASan or add sanitizer support to Ultima. Reports are summarized in the Ultima Memory Errors output channel. After viewing the summary, select a recognized source frame from the Quick Pick to open its file and line. Absolute paths must refer to existing files under the selected trusted local workspace; relative paths resolve against that workspace root (not recursively by basename). Cross-machine paths are not remapped. Only known source file extensions are accepted. Line/column positions are checked against the current document but can be stale if source changed after recording. ASan columns may be byte-based rather than editor UTF-16 positions.

Imports are bounded to 8 MiB, 1,000 recognized findings, 20,000 recognized frames and 500 navigation candidates (2,000 filesystem lookups). Only recognized text headings and symbolized source frames are extracted, not every possible Valgrind or sanitizer format. Mixed-process Memcheck reports are rejected. A missing summary is labeled incomplete, and a present summary is not proof of memory safety. The raw report remains authoritative. Custom arena or virtual-memory allocators may require explicit Valgrind client annotations to detect intra-arena violations. No automatic execution or diagnostic modification occurs on import.


### Native binary inspection

**Ultima: Inspect Native Binary** opens an existing local ELF, PE/COFF or thin Mach-O file and reports LLVM object headers, ordinary symbols, direct dynamic dependencies and available import/export metadata in the Ultima Binary Inspection output channel. It uses the existing `ultima.inspection.llvmObjdumpPath` and `ultima.inspection.timeout` settings. No compiler is required if llvm-objdump is configured or available on PATH. The selected binary and dependency loader are never executed. Only direct metadata is shown, not resolved library locations or transitive dependencies. Stripped binaries may lack ordinary symbols. The tool output is shown without demangling so linker spellings are preserved.

**Ultima: Check Object Interoperability** compares a consumer relocatable object against one provider relocatable object. It checks format, machine, bitness, byte order and Mach-O CPU subtype, then compares strong undefined symbol names against externally defined nonweak symbols. Unmatched names may be supplied by other libraries; matching names do not prove link success or ABI compatibility. Weak, common, absolute and local definitions are excluded where identifiable. No signature, calling convention, layout, visibility, relocation or dependency verification is performed. Archives, universal Mach-O, LLVM bitcode and COFF bigobj are not supported. The comparison parser fails closed on unfamiliar table rows.

Both commands require a trusted local workspace and explicit file selection; the selected files may be outside that workspace. Reports are limited to 4 MiB per LLVM invocation, files to 512 MiB, and a changed binary detected during inspection invalidates its result. LLVM tools must be installed separately.

### Static archive and multi-object inspection

**Ultima: Inspect Static Archive** inventories a regular `.a` or `.lib` archive (GNU, BSD extended names, or COFF name tables), then offers a native member to inspect with LLVM. Cancel the member picker to retain the inventory. Duplicate member names are distinguished by ordinal. Archive names are never used as filesystem paths; the chosen member is copied to a private temporary directory and removed afterward. Thin archives, bitcode, COFF import records/bigobj and universal Mach-O are not analyzed; unsupported members are identified in the inventory. No code is executed.

**Ultima: Analyze Native Objects and Archives** accepts up to 16 files and 128 native relocatable objects/members, groups by exact architecture header, and reports potential duplicate external nonweak definitions plus matched and unmatched strong undefined names, with the originating member or object. It does not model archive extraction order, COMDAT/coalescing, visibility, weak/common/absolute definitions or ABI compatibility. Duplicate candidates are not necessarily linker errors. If any member is unsupported, the complete analysis is refused. Limits: 128 MiB per archive, 512 members, 100,000 symbol occurrences, 4 MiB report, and the existing inspection timeout for the entire analysis. Both commands require a trusted local workspace. LLVM discovery uses the configured llvm-objdump path or the workspace root/PATH; listing alone needs no LLVM tool.

### Linker maps

Run **Ultima: Inspect Linker Map** or **Ultima: Compare Linker Maps** in a
trusted workspace. Select UTF-8 maps produced by ELF `ld.lld -Map=app.map`
(or pass `-Wl,-Map,app.map` through Clang with `-fuse-ld=lld`) or Windows
`LINK`/`lld-link /MAP:app.map`. These commands import existing maps; they do
not change build flags, run linkers, execute binaries, or open referenced
paths. GNU BFD and Apple ld maps, and nonstandard rows such as linker-script
expressions, are not supported.

ELF reports list output section extents, summed input contributions by object
and archive, coverage by output section, and explicit nonzero symbol sizes.
These rankings are separate: padding, metadata, BSS, overlapping extents and
aliases can prevent them from equaling unique bytes or on-disk file size. PE
reports show section lengths and symbol addresses, not inferred symbol sizes
or per-object byte totals. Compare maps of the same format; paths/names must
match exactly to be considered the same contributor. Use consistent build
paths and linker options. Reports rank at most 100 entries per category;
inputs are capped at 16 MiB and 150,000 rows.

### Size treemaps and regression budgets

**Ultima: Open Size Treemap** opens an existing supported map in a local,
resource-isolated webview. Click a rectangle or its table entry to drill into
sections, archives, objects and explicit symbols; use Parent or Reset to
navigate back. Search highlights names at the current zoom level. Rectangle
area is proportional to the reported bytes in the selected measure. ELF LLD
has three independent views: output section extents, input contribution sums,
and explicit symbol size sums (including aliases). Symbol weights are not
subdivisions of input contribution bytes. PE MAP only provides section extents.
None of the views represents unique byte ownership or executable file size.
Zero-sized entries are omitted. Identical paths/names are grouped; the
current view shows at most 199 leading entries and a drillable remainder when
there are more than 200 children. The full tree is bounded to 20,000 nodes and
4 MiB serialized data; use the existing text report for larger maps.

**Ultima: Check Size Budgets** selects a current map and an explicit JSON
budget file, plus a baseline map when a growth limit is configured. Example:

```json
{
  "maxSectionExtentBytes": 2000000,
  "maxSectionGrowthBytes": 65536,
  "sections": { ".text": 1000000 },
  "archives": { "libgame.a": 300000 },
  "objects": { "libgame.a(player.o)": 40000 }
}
```

Each key is optional; at least one limit is required. All values are
nonnegative integer bytes. Named limits require exact names present in the
current map (including paths); missing names or unavailable PE object/archive
metrics are configuration errors, not passing zero-byte budgets. Growth is
current minus baseline section extent sum; compare equivalent build settings
and the same map format. The output channel shows every pass/fail. This
command never modifies builds or automatically fails a normal build.

For CI, run from the extension directory (Node.js required):

```sh
node size-explorer.js budget.json current.map baseline.map
```

Omit the baseline if no growth limit is configured. Exit status 0 means all
limits pass, 1 means at least one is exceeded, and 2 means invalid inputs or
configuration. Limits apply to linker-reported extents and contribution sums,
not the executable's physical file length. Budget files are bounded to 64 KiB
and 256 limits. Editor commands require a trusted workspace and explicit local
file selection. Neither command executes or modifies the selected binaries or
maps. No network resources are used.

### Build performance history

Run **Ultima: Measure Build Performance** in a trusted local workspace to build
the configured native translation units (or the active `.ult` file) twice. The
first build uses empty private object/header caches; the repeated build uses the
same caches and a different executable output. Both link, and neither executable
is launched. Normal outputs and configured cache paths are not used. Configured
link caches are intentionally omitted, and ThinLTO uses a private cache if enabled.
The configured native optimization, worker count and non-cache build flags are
preserved. CMake is not supported by this measurement command. Each build uses
`ultima.benchmarks.buildTimeout`.

The **Ultima Build Performance** output shows elapsed wall time, explicit object
cache hit/miss/bypass/store counters and header-token hits/misses/writes. Missing,
truncated or incomplete counters are unavailable rather than treated as zero.
Header counts are token-cache lookups, not translation units. A hit rate excludes
bypasses. OS filesystem caches are not flushed and dependency edits outside the
translation units are not tracked by this measurement; keep sources and headers
unchanged while measuring. The compiler remains responsible for dependency
validation. Wall time includes process startup, linking and output publication.

**Ultima: Show Build Performance History** displays up to 64 completed paired
measurements per workspace, grouped by host, compiler/builder file metadata,
source paths, optimization, worker count and non-cache flags. Source edits may
be compared across measurements. Only matching groups are compared; percentages
are descriptive, not statistical tests. Tool metadata is not a content digest.
No data is uploaded. The command does not automatically profile ordinary builds.

## Compilation dependency inspection

Run **Ultima: Inspect Compilation Dependencies** to list the direct and transitive
includes of the configured `ultima.build.sources` (or the active `.ult` file if
none are configured). The report lists affected translation units per dependency,
conditional-only paths, file sizes and source-volume indicators (file bytes times
number of affected translation units). These are syntax-based estimates, not
measured header parse times, exact compiler depfiles, or guarantees of rebuilds.
Both compile-time branches are included; alternate compiler configurations may
select different paths. The scan uses saved disk contents, does not save or
execute source, and leaves build outputs and caches untouched.

**Ultima: Export Dependency Graph (DOT)** opens an unsaved Graphviz DOT document.
Save it as a `.dot` file if desired and render using an external Graphviz tool
(e.g. `dot -Tsvg dependencies.dot -o dependencies.svg`). Box nodes are translation
units, ellipse nodes are dependencies, note nodes are excluded or unavailable
files, and dashed edges are conditional include directives.

Only trusted local native-build workspaces are supported. External includes and
symlinked paths are excluded. Limits: 128 translation units, 1024 distinct paths,
8192 directives, 1 MiB per source, 16 MiB of total source, and a cooperative
five-second scan deadline. Incomplete results are marked partial. This is not an
atomic snapshot of all files and does not model compiler file-identity guards for
hard links, syntax errors, or every compile-time construct. CMake targets and
unsaved editor changes are not analyzed.

**Ultima: Review Header Coupling** uses the same bounded saved-source graph to
report cyclic strongly connected components (including self-includes), separate
cycles made of syntactically unconditional directives from additional or expanded
conditional groups, and rank headers by affected translation units, distinct
direct includers/includes, and unique transitive source bytes. Duplicate directives
are counted once for coupling; a closure excludes the header itself and counts
shared downstream files once. These are review indicators, not measured costs or
predicted savings. Conditional branches may be mutually exclusive, and even an
unconditional cycle is not necessarily a compiler error under include-once semantics.
Partial scans may miss paths or split cycle groups. Each ranking and cycle list
shows up to 100 entries. No includes are removed, reordered, or modified. Confirm
refactoring opportunities using real compiler depfiles, timing measurements, and tests.

**Ultima: Measure Compilation Scalability** compares native UltimaBuild worker
counts of 1, powers of two, and a final ceiling (the minimum of configured jobs,
translation units, available logical CPUs and 16). At least two units and two
workers are required. After confirmation, two trials per count run in ascending
then descending order. Each trial builds twice: initially with empty private
compiler caches, then using those same caches. Build output is never executed,
normal caches are not used, link caching is excluded, and temporary files are
removed after each pair. The existing benchmark build timeout applies per build.
The report shows both samples, mean and range, speedup versus one worker, and
speedup divided by worker count (relative efficiency, not CPU utilization). It
reports the fastest observed count separately for first and repeated builds.
No settings are changed or history written. Source units, explicitly linked
objects and compiler/builder metadata are checked across the sweep, but headers,
implicit libraries and external changes are not comprehensively monitored.
Wall time includes startup and linking; OS caches are not flushed. Two samples
are not a statistically reliable optimum, and per-unit workload or compiler-stage
bottlenecks are not measured. Run on a quiet machine and confirm with repeated
measurements. Trusted local native builds only.

**Ultima: Profile Translation Units** profiles the configured native `ultima.build.sources` (or the active
`.ult` file) in sequence using `--profile-compile=json -c --no-token-dump`. After saving and explicit
confirmation, it compiles each source once into a unique temporary output, then removes that output.
It requires a trusted local workspace and a compiler supporting version-1 object profiles, but no
UltimaBuild executable. Development, Debug and Release optimization, debug information, CPU/features
and LTO selection are preserved. Caches, workers, linking and runtime/library arguments are omitted.
LTO measures pre-link bitcode generation only, not final LTO optimization or linking. CMake is unsupported.
The existing benchmark build timeout applies per unit; the limit is 256 local workspace units.

The output ranks units by compiler-reported total and reports individual process wall times, shares
of summed compiler totals, and largest unit / mean as a workload imbalance indicator. Stage totals
list active unit counts and the three largest contributors; detail timings overlap top-level stages
and must not be added to them. One serial sample per unit is not a measured parallel critical path,
CPU utilization or reliable speedup prediction. OS caches are not flushed. Source and compiler file
metadata are checked throughout; headers are not tracked. Keep all inputs stable. Invalid, incomplete
or failed profiles abort the report; no history, build settings, ordinary output or configured caches
are modified. Temporary outputs are cleaned up on success or failure.

**Ultima: Export Translation Unit Profile** saves the most recent successful
**Profile Translation Units** result as version-1 JSON. Select a new local file;
existing files are never overwritten. The latest result is held in memory until
another successful capture or extension restart. Export snapshots to preserve
history. No source text is included, but relative source names and compiler flags
are included; review before sharing. Machine and compiler identities are hashes
of local metadata, not cryptographic proof of identical hardware or binaries.

**Ultima: Compare Translation Unit Profiles** selects baseline and current JSON
files and ranks signed compiler-stage and per-source timing changes. The source
path set, configuration, flags, environment fingerprint and stage schemas must
match. A changed compiler fingerprint is reported, not rejected, so compiler
regressions can be measured. The source contents may differ; headers are not
tracked. Single serial samples are noisy; repeat on a quiet machine before
interpreting a regression. Stage detail may overlap and is not summed.

**Ultima: Check Compiler Profile Budgets** validates an explicit JSON budget:

```json
{
  "version": 1,
  "maxTotalMs": 2000,
  "maxTotalGrowthMs": 100,
  "stages": { "parse": 400 },
  "units": { "src/main.ult": 250 },
  "stageGrowthMs": { "parse": 40 }
}
```

Use actual stage names from your snapshot. All limits are milliseconds; growth
limits require a compatible baseline. Unknown names and empty budgets are errors.
CLI (from `editors/vscode`):

```sh
node profile-history.js compare baseline.json current.json
node profile-history.js check budgets.json current.json baseline.json
```

Exit status: 0 success, 1 budget exceeded, 2 invalid input or incompatible
comparison. Absolute budgets do not need a baseline. CI must obtain snapshots
from a matching environment; this command validates existing captures, not a
headless compiler measurement runner. No files or settings are modified by
comparison or budget checks. Imports are bounded to 8 MiB and 256 units.

**Ultima: Open Compiler Performance Dashboard** opens 1–32 exported version-1
profiles, ordered by capture date. Choose overall compiler total, process wall time,
individual stages or individual translation units. The chart uses equally spaced
samples and a zero baseline; the table compares each sample to the first and
marks changes in compiler identity relative to the preceding capture. Profiles must
have compatible environments, flags, configurations, source sets and stage schemas.
Overlapping detail timings are excluded. No external resources are loaded.

Headless CI capture (run only with a trusted compiler and trusted project):

```json
{
  "version": 1,
  "root": ".",
  "compiler": "build/Ultima",
  "configuration": "Release",
  "sources": ["src/main.ult"],
  "buildArgs": [],
  "timeoutSeconds": 120
}
```

From the repository root (adjust compiler and source paths; use `Ultima.exe` on Windows):

```sh
node editors/vscode/profile-capture.js capture.json current.json
node editors/vscode/profile-history.js check budgets.json current.json baseline.json
```

The root is relative to the current working directory; compiler and source paths
are relative to that root. Only explicit sources are profiled. Capture uses the
same serial object profiler as the editor, no cache or linking, and never runs the
produced object. Output must not exist, and its parent must exist and support hard
links. Temporary artifacts are removed; interrupted processes may leave temporary
directories. Exit 0 means capture succeeded, 2 means capture failed or was canceled.
CI growth comparisons require matching environment fingerprints (use the same
runner or a stable dedicated machine); ephemeral hosted runner hostnames can differ.
Header contents are not independently tracked, and timings include system noise.

### Bisect compiler performance regressions

The headless `profile-bisect.js` CLI searches a first-parent Git commit range for
an adjacent, measured passing/failing boundary. It builds each tested revision
once in a fresh detached worktree, then profiles the same saved workload with
the current extension's capture implementation. It never switches the original
checkout or runs the generated workload executable. Git and all historical build
tools must be installed. Only run with trusted repositories, historical commits,
Git filters and build commands: a worktree is **not** an execution sandbox.

Example `bisect.json` (adjust the compiler output path, workload and build commands
for your platform and toolchain; use `.exe` for Windows):

```json
{
  "version": 1,
  "repository": ".",
  "good": "known-good-tag",
  "bad": "HEAD",
  "build": [
    ["cmake", "-S", ".", "-B", "build", "-DCMAKE_BUILD_TYPE=Release"],
    ["cmake", "--build", "build", "--config", "Release"]
  ],
  "compiler": "build/Ultima",
  "workload": {
    "version": 1,
    "root": "../fixed-benchmark-project",
    "sources": ["src/main.ult"],
    "configuration": "Release",
    "timeoutSeconds": 120
  },
  "budget": {"version": 1, "maxTotalGrowthMs": 25},
  "trials": 3,
  "buildTimeoutSeconds": 600
}
```

From the repository root:

```sh
node editors/vscode/profile-bisect.js bisect.json > bisect-result.json
```

Paths for `repository` and `workload.root` are relative to the CLI's working
directory. `compiler` must resolve to a regular file inside the temporary worktree.
Build commands are explicit argument arrays executed from that worktree without a
shell. Configure external SDK dependencies yourself; submodules are not initialized
by this tool. The workload must contain its discovered headers (including both
compile-time branches), with no external or aliased include paths. Dependency scans
are bounded to 128 roots, 1,024 files, 8,192 edges, 16 MiB and five seconds. A source
fingerprint is checked before and after every capture; it cannot detect transient
edits reverted between checks or dependencies the syntax index does not discover.
Keep the workload and measurement environment stable during the entire search.

The good endpoint supplies a real median-total sample as the reference for growth
budgets. Every trial must pass to classify a revision as good, and every trial
must fail to classify it as bad. The good endpoint must pass and the bad endpoint
must fail. A mixed result, compilation failure or incompatible stage schema stops
as inconclusive. The search is limited to 1,024 first-parent steps and 1, 3 or 5
trials per tested revision (default 3); `buildTimeoutSeconds` applies to each
build command. The JSON report includes measured commits, timing and individual
budget checks, and the workload fingerprint. Progress is written to stderr.
Exit codes: 0 for an adjacent measured boundary, 1 for inconclusive, 2 for invalid
input, cancellation, Git or cleanup errors.

Binary search assumes the regression is monotonic on the first-parent chain.
It does not prove an earliest regression if there are intervening fixes or
independent regressions. It measures serial compiler totals, not complete build
or runtime performance. OS caches are not flushed. On cancellation, temporary
worktrees are removed; if Git removal fails, the retained path is printed for
manual recovery. On Windows, a canceled build may leave descendant processes
running. No Git branches, index entries or working files in the original checkout
are intentionally changed, but explicitly supplied build commands are arbitrary
trusted code and must not modify that checkout.

### Compiler correctness bisection (trusted CLI)

Use the same fixed source workload and first-parent commit range as performance
bisection, but test compilation success or an executable's actual behavior:

```json
{
  "version": 1,
  "repository": "/path/to/ultima",
  "good": "known-good-tag",
  "bad": "known-bad-tag",
  "build": [["cmake", "-S", ".", "-B", "build", "-G", "Ninja"], ["cmake", "--build", "build"]],
  "compiler": "build/Ultima",
  "builder": "build/UltimaBuild",
  "workload": {"version": 1, "root": "/path/to/reproducer", "sources": ["main.ult"], "configuration": "Release"},
  "mode": "run",
  "expect": {"args": [], "stdin": "", "stdout": "42\n", "exitCode": 0},
  "trials": 3,
  "buildTimeoutSeconds": 600,
  "runTimeoutSeconds": 15
}
```

Adjust compiler/builder paths (including `.exe` on Windows) and build commands
for the historical revisions. Run from a trusted terminal:

```sh
node editors/vscode/correctness-bisect.js correctness.json
```

`compile` mode omits `expect` and tests whether UltimaBuild exits successfully
and creates a fresh executable. A normal nonzero builder exit is a bad result;
this can also represent a linker or toolchain failure, not just a compiler bug.
`run` mode requires successful compilation and then checks the executable's
exit code (default 0), optional exact stdout/stderr (CRLF normalized), optional
arguments and stdin. Signals count as bad in run mode. Timeouts, spawn failures,
truncated output, missing executable and compilation failures in run mode are
inconclusive. Mixed trial outcomes are also inconclusive. No arbitrary extra
build flags or shared caches are passed by the correctness runner. Historical
build commands and generated programs are arbitrary trusted code, not sandboxed;
programs run from the fixed workload directory. Use a self-contained reproducer
that does not write to sources or depend on changing runtime data. Source/header
fingerprints are checked before and after each trial, but external runtime data
are not fingerprinted. Both endpoints must consistently classify as expected.
The output JSON uses the same boundary, assumption and exit-code conventions as
performance bisection. A reported boundary is not proof of a monotonic regression
or its root cause. Windows process cancellation has the same descendant-process
limitations as the performance runner.

### Extension architecture (maintenance)

`extension.js` activates editing, navigation, language services, compiler diagnostics,
build/debugging, toolchain management and testing. `tooling.js` lists the
command-only analysis groups; their modules expose factories returning explicit
command handlers. `command-groups.js` registers these handlers lazily and owns
their subscriptions. Factories must be synchronous, must not register commands
themselves, and must add each resource to the supplied subscription list as it
is acquired. Keep shared state inside a group (e.g. the latest translation-unit
profile and its export command). CLI entry points remain independent of VS Code.

This defers tool initialization, not all transitive imports or all background
work. Keep providers that are required before a command (including document
formatting, testing discovery and compiler diagnostics) on the eager path.
Closed profiling panels are removed from the group's resource list. The shutdown scope below covers in-flight cancellation and resource bounds;
not every running native process is guaranteed to terminate immediately on
extension deactivation.

### Shutdown and subprocess reliability (maintenance)

`lifetime.js` owns an extension cancellation scope and child scopes for lazy
command groups. Progress cancellation and extension shutdown are linked, with
listeners removed after completion. Deactivation cancels before disposing the
LSP connection and allows up to 1.5 seconds for tracked operations to settle.
Pending native tasks started by Ultima commands are terminated through their
returned VS Code TaskExecution, including if that handle arrives after shutdown.
Tasks started independently through VS Code and already-launched native debugger
sessions are not owned by this scope.

`process-runner.js` provides bounded stdout/stderr capture with amortized-linear
byte storage and no shell invocation. The combined output limit is 8 MiB maximum
(128 KiB by default). The runner retains separate stdout/stderr and combined
output, so peak memory also includes decoding and buffer growth. Debug builds
stream up to 2 MiB of combined output and have a ten-minute deadline; canceling
them prevents a subsequent debug launch. POSIX process groups are killed on
cancellation; Windows guarantees direct-child termination only. Descendants
that create their own process groups may survive. The one-shot diagnostic and
native semantic adapters retain their separate bounded process paths.

Persistent compiler NDJSON responses reuse an amortized-linear buffer capped at
256 KiB. This is a transport improvement, not a measured compiler speedup.
