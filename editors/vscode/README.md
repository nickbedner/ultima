# Ultima Language Support (VS Code)

This extension provides syntax highlighting, code formatting, live compiler
errors, and native debug launches for Ultima programs.

## Live diagnostics

1. Build Ultima with your normal CMake preset (for example, Release + Tests).
2. Open `editors/vscode` in VS Code and press **F5** to launch the Extension
   Development Host. If you already installed the extension, reload that VS Code
   window after updating its files.
3. In the Extension Development Host, open the Ultima project or any `.ult` file.
4. Add an error such as `i32 value = true;`. After a short delay, the expression
   is underlined and an entry appears in **View > Problems**.
5. Fix the error: the diagnostic clears automatically.

The extension checks **unsaved edits** by passing a temporary UTF-8 copy of the
current editor buffer to `Ultima --check`. It doesn't build an executable and
removes temporary files after each check. A new edit cancels an older check.

## Locating Ultima

By default the extension looks for the compiler in these directories, in order:

- `build-release-tests/Ultima.exe`
- `build/Ultima.exe`
- `build-release/Ultima.exe`
- `build-relwithdebinfo/Ultima.exe`

It also supports the corresponding `Ultima` filename on macOS and Linux. The
search starts in your VS Code workspace and in the repository containing the
extension. If the compiler is elsewhere, set its path in VS Code settings:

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

## Limitations

- This version shows only errors the current compiler emits. For now, Ultima
  usually stops at its first error.
- This is a lightweight extension-host implementation, not yet a Language Server
  Protocol server, and does not provide autocomplete or go-to-definition.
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
