# Compiler coding style

Use ordinary procedural C. The compiler should make control flow, data ownership
and failure handling visible. This guide covers compiler C sources and headers;
Ultima source files and generated regression fixtures are not clang-format inputs.

- Indent with two spaces, not tabs. Attach opening braces to the declaration or
  control-flow condition.
- Put a single-statement `if` body on its own indented line without braces when
  that is unambiguous. Use braces for multiple statements, or when needed to
  make nested `if`/`else` association clear. Keep loops braced, even with one body
  statement. Do not change existing scopes merely to satisfy formatting.
- Use `snake_case` for functions and local variables, with existing type and
  macro naming conventions. Keep `Type* pointer` declarations consistent.
- Separate statements onto their own lines. Keep lines around 100 columns when
  readable; do not split diagnostic strings, protocol data or macros just to
  meet a column limit.
- Preserve include order and platform guards. Comments should describe intent,
  invariants or ownership instead of restating the code.

```c
if (bytes == 0)
  return 1;

for (u32 i = 0; i < level; i++) {
  if (width > 1)
    width /= 2;
}
```

The repository `.clang-format` is a formatting aid for C/C++ editors. It does
not add or remove braces automatically; review loop bodies and ambiguous
conditionals manually. Use Format Document or Format Selection in VS Code with
clang-format configured to use the repository file. Do not format the entire
repository as part of a functional patch. Keep formatting changes separate
from refactoring and behavior changes.

Part 173 applies this style to the entry point, linking, process execution,
dependency generation, profiling and shared driver helpers. The larger
compiler modules are deliberately left for a later targeted pass if needed.
