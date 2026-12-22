# Conditional compilation

`@comptime if` selects source code using a boolean compile-time expression.
Both branches must be braced; `else` is optional. Ordinary `if` is unchanged.

```c
const DEBUG = true;

@comptime if (DEBUG) {
  include "debug.hult";
} else {
  include "release.hult";
}
```

At file scope, the selected branch is parsed as declarations in the containing
file scope, including nested conditionals, types, callbacks, functions,
constants, storage declarations and includes. Only selected includes are opened
and added to the existing include-once set. Inactive branches must be lexically
valid with balanced braces but are not parsed as Ultima declarations or
semantically checked. Neither branch may close a block in another file.

Conditions can use preceding constants, aggregate constant reads, layout
queries and ordinary compile-time functions. A nonliteral file-scope condition
is evaluated against a snapshot of the declarations parsed so far, not against
future declarations. Those preceding declarations must be resolvable without
depending on later types, constants or function definitions; for example,
define a function used by a condition before the condition. The snapshot is
checked through the existing semantic evaluator and discarded afterwards.
Literal `true` and `false` conditions take a direct parser path. Other conditions
currently repeat prefix analysis rather than caching it. The final selected
compilation unit undergoes normal semantic analysis and code generation.

## Native target information

```c
@comptime if (target.os == OS_WINDOWS) {
  include "platform/windows.hult";
} else {
  include "platform/posix.hult";
}
```

`target.os` is a compiler-provided `i32` constant for the native operating
system. The named values are `OS_WINDOWS`, `OS_LINUX`, `OS_MACOS` and `OS_OTHER`.
`target.arch` is an `i32` constant for the native processor architecture:
`ARCH_X64`, `ARCH_ARM64`, or `ARCH_OTHER`.
They are contextual builtins: a user-defined lexical value with the same name
(or a struct alias named `target`) takes precedence. No cross-compilation is introduced. Prefer the names, not the numeric values.

## Function scope

```c
const DEBUG = false;

void update(i32 n) {
  @comptime if (DEBUG) {
    print(n);
  }
}
```

Inside a function both branches must parse as ordinary braced blocks, but only
the selected branch is semantically checked. The selected block preserves its
normal lexical scope and may contain runtime code, returns, loops and further
conditionals. The compiler replaces the conditional with the selected block (or
an empty block); no runtime branch is generated for the condition. A compile-time
function call follows the same selection rule. A condition may inspect a local's
type via `size` or `alignment`, but may not capture a runtime parameter or mutable
local value, even when the surrounding function is executed at compile time.
Includes and declarations of types/functions remain file-scope features.

Conditions must evaluate to `bool`; integers are not implicitly truthy. The
existing evaluation step limit, recursion limit, and restrictions on accessing
runtime storage remain in force. `--check` selects and validates the same
branches without generating an executable. `else if` chains (without braces),
struct-member conditional declarations and general `@comptime { ... }` blocks
are not introduced in this release.
