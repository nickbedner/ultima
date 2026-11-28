# Characters and strings

Ultima supports `char` and `str` as distinct types.

- `char` is a single ASCII byte (0–127). Examples: `'A'`, `'\n'`, `'\t'`, `'\\'`, `'\''`, and `'\0'`.
- `str` is a reference to a NUL-terminated, immutable UTF-8 string literal. It can hold raw UTF-8 text and escape sequences such as `"hello\nworld"`.
- Strings are stored in compiler-generated static data, which stays alive throughout the program. Assigning a `str` variable copies the reference, not the contents. The string itself cannot be mutated.
- `str` and `char` can be stored in variables, passed by value to functions, returned from functions and printed with `print()`.
- `char` equality (`==`, `!=`) is supported. Arithmetic and implicit conversion between `char`, `str`, numeric types, and `bool` are not.
- String equality, concatenation, indexing, slicing, dynamic string creation, length queries, character Unicode code points, and string ownership management are future features. Use of `==` or `!=` on strings is intentionally rejected to avoid accidentally comparing addresses.
- Supported escapes: `\n`, `\r`, `\t`, `\\`, `\"`, `\'`, and `\0` for character literals. Embedded NUL bytes in strings are rejected. Unrecognized escapes or literal line breaks inside quoted strings are invalid.
- `print()` adds a trailing newline. A string that contains `\n` may therefore produce multiple lines.

`char` is **not** a full Unicode scalar value. A non-ASCII UTF-8 character such as `'é'` is rejected. Use a `str` literal for Unicode text until Ultima supports a dedicated Unicode scalar type.
