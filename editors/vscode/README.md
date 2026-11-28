# Ultima Language Support (VS Code)

This extension provides syntax highlighting, code formatting, and live compiler
errors for `.ult` files.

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
