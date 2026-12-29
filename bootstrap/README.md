# Ultima self-hosting experiment, part 1

The existing C compiler is stage 0 and remains the production compiler.
`lexer.ult` is a separately testable, native Ultima implementation of the
ASCII token scanner. It receives a caller-owned byte buffer and explicit
length, uses fixed-size value records, and performs no memory allocation or
foreign calls. It reports a status rather than exiting on lexical errors.
`tokens.hult` records the current C token numbers explicitly; the differential
test compares kinds, offsets, lengths and one-based line/column locations.

The scanner supports the current ASCII keywords, identifiers, numbers,
quoted token scanning, line comments, operators and assembly brace context.
It does not decode literals, parse, implement token caching, handle source-file
identity or emit diagnostic messages. The input contract is a readable,
NUL-free buffer (or null with zero length). Non-ASCII identifier classification
is not implemented; the C lexer may use a locale-specific classification.
The token output is valid only on success. After an error the caller must stop
or reinitialize; no recovery is specified. The source is borrowed, not owned.

## Test on the current Windows presets

```powershell
cmake --preset release-tests
cmake --build build-release-tests --target Ultima ultima_bootstrap_lexer_reference
ctest --test-dir build-release-tests -R '^bootstrap_lexer_parity$' --output-on-failure
```

The test uses the existing C lexer as an oracle for ten literal fixtures and
five actual source files (including the new lexer itself), then checks five
malformed inputs and empty null input against the native scanner's status API.
The C oracle and its file I/O are test infrastructure only. The scanner has no
C implementation fallback. The normal full `ultima_check` target also builds
the test oracle and runs the new test.

## Next milestones

1. Validate this test with the production LLVM backend on supported targets.
2. Extend differential coverage, measure the native scanner, and settle
   diagnostic/encoding/source-cache boundaries before introducing an optional
   mixed-language compiler build.
3. Port source storage and parser incrementally with differential AST tests.
4. Port semantic analysis and LLVM lowering, binding LLVM's C API explicitly.
5. Compile the Ultima compiler with stage 0; use the resulting stage 1 compiler
   to build stage 2, and stage 2 to build stage 3. Compare reproducible compiler
   artifacts where possible, regression results and representative generated
   programs. Only then consider switching the default compiler.

This is a lexer experiment, not yet a self-hosted compiler. The working C
compiler, runtime, cache format, driver and standard library are unchanged.

## Part 2: page-backed compiler storage

`arena.ult` owns a single fixed-size virtual-memory reservation. Initialization
reserves, commits and touches each OS page; pushes perform only aligned bump
allocation, never request memory from the OS and never clear reused storage.
Zero-size pushes, invalid alignment, overflow and exhaustion return null without
changing the cursor. Alignment is limited to powers of two dividing the page
size. Initialize the owning record to zero/null, never copy it, and dispose it
explicitly. A failed release retains ownership for retry. A mark is only valid
in its original arena and allocation lifetime; rewind invalidates all later
pointers and does not decommit pages. No synchronization is provided.

`source.ult` copies readable, NUL-free bytes into this arena, preserves CRLF and
adds a trailing sentinel outside the logical length. Empty input is supported.
On failure neither the allocation cursor nor the output changes. Source bytes,
lexer borrows and token offsets are valid until their arena allocation is
rewound or released. Input must not overlap unused arena storage. File I/O and
source-file identity are intentionally deferred; the production compiler and
its source cache remain untouched.

The `bootstrap_memory` native test exercises alignment, invalid requests,
exhaustion, overflow, rewind, reuse, disposal, source ownership, NUL rejection,
page-boundary input and lexer EOF. It is registered on Windows and Linux only,
matching `lib/memory.c`. The platform-neutral lexer parity test also scans the
three new Ultima source files. Both tests can be run with:

```powershell
cmake --preset release-tests
cmake --build build-release-tests --target Ultima ultima_bootstrap_lexer_reference
ctest --test-dir build-release-tests -L bootstrap --output-on-failure
```

## Part 3: token storage and parser cursor

`token_stream.ult` scans an immutable source twice, first to count tokens and
then to populate one exactly sized, aligned arena allocation. A successful
buffer includes a single EOF, even for empty source. All tokens retain source
byte offsets and locations; spelling comparisons use the original bytes.
Source and buffer storage must stay live and immutable while streams borrow
it. The source must not overlap unused arena storage. Nonempty input must be
NUL-free; construct it using `boot_source_copy` for validation. The output
buffer is unchanged on failure, and the allocation cursor is unchanged (or
rewound on a second-pass failure). Errors report the failed token's start
location, or EOF for arena exhaustion. No implicit growth or temporary token
array is used. This intentionally trades a second scan for compact storage;
performance has not yet been measured.

A token stream borrows a valid buffer descriptor; do not replace the descriptor
or mutate the tokens during use. Lookahead saturates at EOF without arithmetic
overflow, advancing at EOF is idempotent, and marks are cursor indices valid
only within the original buffer's lifetime. `parser_cursor.ult` adds explicit
expectation checks and first-error diagnostics. A failed expectation neither
consumes the token nor overwrites an earlier error. Clearing the error and
restoring a cursor are separate explicit operations. No grammar parsing,
AST construction, error recovery or include expansion is implemented yet.

`bootstrap_tokens` exercises storage, spelling, locations, lookahead, cursor
marks, parser expectations, empty input, lexical failures, exact-fit allocation,
exhaustion and token arrays spanning pages. It is registered for Windows and
Linux alongside `bootstrap_memory`. The C lexer parity corpus also includes the
three new Ultima files. Run all three tests using the Part 2 commands above.

## Part 4: syntax tree storage

`ast.ult` reserves a fixed-capacity node array from the existing arena. Node
IDs are one-based, with zero as the invalid/no-node sentinel. Token indices
are zero-based and spans are half-open, excluding EOF. An optional anchor
records an operator or spelling token. Nodes retain stable addresses until
the arena is rewound or disposed; a pool borrows its original token buffer
and source. Do not copy a live pool descriptor or mutate records directly.
Use the API to create nodes and link ordered children. Parent spans must
contain child spans; unattached roots may extend their end before linking.
Append rejects duplicate parents, invalid IDs and cycles, including equal-span
cycles. The ancestor walk is O(depth); linking the sibling list is O(1).
Byte spans include intervening trivia but exclude trailing trivia. Empty spans
are located at the corresponding token, including EOF. Failed API operations
leave the tree and arena unchanged. No per-node reclamation, rollback of a
partially built tree, grammar validation, or semantic payloads are implemented.
Discard the entire pool on parse failure; do not use its IDs after rewind.
The node kinds are a private initial subset, not the production C AST ABI.

`bootstrap_ast` exercises tree construction for `a + 2 * 3;`, source spans,
cycle rejection, invalid requests, stable IDs, exhaustion and multi-page
reuse. It is registered for Windows and Linux; the C lexer parity corpus
also scans the two new source files. Run all tests with the Part 2 commands.

## Part 5: expression parsing

`expression.ult` implements a syntax-only precedence-climbing parser. The
binary precedence table matches the ten levels in Stage 0; every binary
operator is left-associative. Supported forms are identifiers, literal
spellings, grouping, unary minus, address-of, dereference, logical and
bitwise not, @comptime, calls, indexing and dot/arrow member access. The
AST retains grouping and literal spellings rather than folding or lowering
nodes as Stage 0 does. Calls contain the callee followed by ordered argument
children; member nodes contain the base and identifier children. Operators
and opening delimiters are anchors. Assignment and increment/decrement
remain statement syntax and are not consumed by this parser.

`boot_expr_parse` consumes one expression and leaves the next token for the
caller to validate. It requires a live token stream and AST pool sharing the
same buffer. It returns a detached root ID or zero on error. On failure, the
cursor and AST count roll back to their entry values, preserving earlier
nodes and the diagnostic's original location. Discarded IDs are reusable;
no additional arena storage is allocated while parsing. Recursion is limited
to 128 active parsing frames, including grouping, prefix chains, argument
and index expressions and binary right operands. Long left-associative chains
are iterative (their resulting trees may still be deep). The AST pool and
source lifetime rules from Part 4 continue to apply.

Casts, type queries, typed intrinsics, switch expressions, assembly, braced
initializers, semantic validation and literal decoding are deferred. The
parser does not resolve type names or enforce expression-statement boundaries.

`bootstrap_expression` checks AST shapes for all binary precedence levels,
left associativity, postfix chaining, literals, prefix operators, source
spans, delimiter preservation, malformed input, rollback with prior nodes,
fixed-capacity exhaustion and a depth limit. It also parses a 401-node
left-associative chain spanning multiple pages. The lexer parity corpus now
scans both new sources. Run all bootstrap tests with the Part 2 commands.

## Part 6: statement parsing

`statement.ult` consumes one ordinary statement and its terminator. Supported
forms are blocks, calls, assignments (including all eleven assignment
operators), postfix updates, return with or without a value, if/else, while,
break and continue. Branch and loop bodies may be braced or unbraced. Else
binds to the nearest unmatched if. Loop control outside a while is rejected.
The AST records the assignment/update operator as anchor, with destination
and optional value children; control-flow nodes store their condition then
body and optional else body in source order. Block children are ordered.

The shared expression diagnostic record gains statement-form, place and
loop-context errors. Syntax-level destination checking accepts identifiers,
member/index access and dereferences, including grouped destinations; bare
dereference postfix updates are rejected as in Stage 0. Actual mutability,
addressability, type checking and return validity remain semantic work.
This is a subset parser, not a complete Stage 0 grammar validator: expression
subforms may be more permissive than Stage 0 until grammar parity work.
Declarations, casts, braced values, for/do loops, switch, contextual defer,
labels, escapes, attributes and expression-function tails are deferred.

`boot_stmt_parse` requires the same live AST/token buffer contract as
`boot_expr_parse`. It uses no new arena allocations. A failure rolls back
all newly created nodes and the cursor, retaining the first error location.
Statement nesting is limited to 128 frames independently of expression
nesting; flat blocks are iterative. The regression test checks AST shape,
operator coverage, delimiter preservation, nearest-if binding, loop context,
malformed input, rollback with prior nodes, exhaustion and nesting limits,
plus a 601-node flat block. It is registered for Windows and Linux and both
new files join the lexer parity corpus. Use the Part 2 test commands.

## Part 7: type syntax

`type.ult` parses scalar primitives (including both f/r float spellings),
unresolved names, explicit struct/union tags, pointer chains, fixed arrays,
arrays of single-level pointers, pointers to fixed arrays, and unsized
parameter arrays. Array nodes have the base type followed by dimension
nodes in written order; dimensions contain an expression child (or no
child for an unsized parameter). Each pointer node wraps the preceding
shape, distinguishing `Node*[8]` from `Node[8]*`. Type nodes preserve
spelling and source spans rather than encoding Stage 0's internal type IDs.

`boot_type_parse` parses one type, leaving the following token unconsumed.
Its parameter flag enables unsized arrays and restricts multidimensional
and pointer-element arrays in signatures. The caller still owns delimiter
checks, declaration-context rules, and alias resolution. Single ordinary
array bounds can be expressions; they are not evaluated here. Decimal
literal bounds are checked for overflow, positivity and Stage 0's reserved
shape ranges; multidimensional literal bounds are limited to 1..65535
and pointer/array combinations to a single literal extent up to INT32_MAX.
Pointer chains are iterative; dimension expression recursion is limited by
the existing expression parser. SIMD/mask type syntax, casts, type queries,
layout types, name lookup, and semantic type/extent validation are deferred.

Failures restore the token cursor and AST count and preserve the first
error location; the parser never acquires memory. `bootstrap_type` covers
33 valid forms, 26 error cases, a 257-node pointer chain, source spans,
rollback with prior nodes, and exact pool capacity. Both new sources join
the lexer parity corpus. Run the Part 2 bootstrap test commands.
## Part 8: local declarations and initializers

`declaration.ult` adds explicit local types, typed and inferred constants,
mandatory initializers, contextual `uninitialized`, positional and nested
braced lists, trailing commas, field and array designators with chained
selectors. `statement.ult` dispatches declarations in blocks and other
statement positions and accepts braced return values. Declaration nodes
anchor the name and contain the type (omitted for inferred constants),
name and initializer. A designated entry anchors its equals token and
contains its ordered selectors and value. A selector has a name or an
index expression child. `uninitialized` is a separate node only when
immediately followed by the terminating semicolon; it is rejected for
constants. Calls and parenthesized uses of that spelling remain expressions.

Named type recognition is provisional: bounded token-buffer lookahead
recognizes a type-shaped prefix followed by a name without speculative AST
allocation. It is not yet Stage 0's symbol-table-based recognition. Indexed
assignments and ordinary calls remain statements. Type existence, constant
shape restrictions, scalar versus aggregate initializer validity, array
initializer counts, duplicate designators, and index bounds are semantic
work (some are checked earlier by Stage 0). Alignment and storage-class
prefixes, layout declarations, for-loop declarations and type-dependent
expression forms remain deferred. Initializer recursion is limited to 128
frames, with a maximum of 64 selectors per designator path. No parser
allocation or growth is introduced. Failed statements retain their first
error and restore all new AST nodes and cursor movement.

`bootstrap_declaration` checks 28 valid shapes and 19 error cases, including
rollback with preexisting nodes, pool exhaustion, depth and designator limits,
contextual marker handling and ambiguous declaration/index syntax. The prior
statement test now rejects a declaration without an initializer instead of a
valid initialized declaration. Both new files join the lexer parity corpus.
Use the Part 2 bootstrap test commands.

## Part 9: functions and single-source program syntax

`program.ult` parses a complete token buffer through EOF as a PROGRAM root
with ordered declarations. Functions anchor their name and contain optional
linkage modifiers and @nodiscard attributes, return type, name, parameter
list, optional suffix attribute and optional body. A parameter anchors its
name and contains type and name; the parameter list anchors the opening
parenthesis. Foreign declarations require a semicolon; internal functions
require a body. Duplicate parameter names are checked by comparing source
slices (quadratic in the number of parameters, no allocation). The type
parser handles signature shapes and rejects bare void parameters and
unsupported multidimensional or pointer-array signatures. Named types and
alias-expanded restrictions remain unresolved.

File-scope constants and global/persist/thread_local variables reuse the
local declaration parser. A STORAGE wrapper preserves the modifier token.
INCLUDE nodes retain the quoted filename token without opening a file or
expanding headers. Empty units are allowed by the syntax layer; main and
linkage requirements are deferred. Only @nodiscard is supported so far;
other attributes are explicitly rejected. Struct/union definitions, enums,
alias definitions, callbacks, conditional compilation, expression functions,
other attributes and remaining statement/type forms are future work.
Reserved function names, type checking and foreign ABI restrictions are
not yet checked. The entire program is a single transaction; failure
preserves earlier AST nodes, arena usage and cursor, retaining the first
error location. No parse-time memory acquisition is introduced.

`bootstrap_program` checks 16 valid AST shapes and 22 errors, including
empty input, multiple declarations, linkage, duplicate names, unsupported
signature forms and attributes, nested statement failure and exhaustion.
The lexer parity corpus now also includes the program parser and its tests.
Use the Part 2 bootstrap test commands. Stage 0 remains unchanged.

## Part 10: records and aliases

`record.ult` adds STRUCT_DEF and UNION_DEF nodes with a tag name, optional
RECORD_ALIAS child and ordered FIELD_GROUP children. A group contains an
optional @index attribute, the shared type, and one or more name nodes.
Record and field groups anchor their first name. Duplicate field names are
checked across and within groups without allocating a name table. Empty
records, explicit void fields and pointer-to-array fields are rejected.
Optional trailing semicolons are preserved in the record span. @index is
limited to one field in a struct; named type shape validation is deferred.
ALIAS_DEF and DISTINCT_DEF retain the written type and alias name; typedef
rejects visibly noninteger or shaped bases. Named bases remain unresolved.
Tagged return types still route to the function parser, not record parsing.
Record methods, constants, explicit alignment, embedded views, enum and
callback definitions remain future work. Name checks are quadratic in field
count; cross-declaration conflicts, layout, alias expansion and recursive
value-type validation are deferred to semantic analysis. All nodes are
covered by the existing program transaction and preallocated storage.

`bootstrap_record` checks 21 valid AST shapes and 31 failures, including
duplicate names, invalid shapes, index restrictions, unsupported members,
exhaustion and rollback with preexisting nodes. The lexer parity corpus
includes the new parser and tests. Use the Part 2 bootstrap test commands.
Stage 0 remains unchanged.

## Part 11: enumerations and callback types

`enum_callback.ult` adds ENUM_DEF, ENUM_MEMBER and CALLBACK_DEF nodes.
Enum children preserve the name, underlying type and ordered members.
Explicit decimal values retain their literal or unary-minus syntax; implicit
values have no expression child. For explicit integer bases the parser checks
all integer widths, signed minima, unsigned maxima, duplicate member names
and implicit successor overflow. Named underlying types are unresolved.
The supported literal grammar is a decimal magnitude with an optional minus.
Member values are not yet materialized as semantic symbols.

Callback declarations accept the Stage 0 contextual `callback` spelling,
return type, name, parameter list, optional @nodiscard and a semicolon.
Parameters may be named or unnamed (no anchor for unnamed parameters).
Known unsupported by-value ABI types, array shapes and void @nodiscard
are rejected. Alias expansion, callback type identity, duplicate type
names and indirect call signature validation are semantic work.
Both forms use the existing program transaction and fixed AST capacity.

`bootstrap_enum_callback` checks 21 AST shapes and 33 failures, including
rollback with preexisting nodes and exhaustion. The lexer oracle also scans
the new source and tests. Use the Part 2 bootstrap test commands. Stage 0
remains unchanged.

## Part 12: methods, member constants and expression bodies

`function.ult` factors the shared signature parser out of `program.ult`.
Structs accept ordinary named method definitions with typed parameters,
`@nodiscard` and `@expression` attributes before the signature or after
parameters. METHOD nodes preserve the same ordered children as FUNCTION
nodes; their enclosing record identifies the receiver. No implicit receiver
parameter is synthesized yet. Member constants use `const NAME = {...};`
and preserve literal aggregate initializers (including negative literals
and explicit compile-time expressions). MEMBER_CONST children are name
and initializer. Union members remain fields only; a struct still requires
at least one field. Method overload resolution and member-name conflicts
are semantic work. Custom operators, other function attributes, alignment
and embedded views are not implemented.

Expression bodies also work for file-scope functions. TAIL_RESULT explicitly
marks the final expression; a scalar result may omit its semicolon while a
braced result requires one, matching Stage 0. Void expression bodies, missing
tail results, duplicate attributes and method prototypes are rejected.
Expression and statement support remains limited to the existing subset.
Type lookahead for methods uses temporary AST nodes and restores the cursor
and count before actual parsing. All new nodes participate in the existing
program transaction and require no new arena allocation.

`bootstrap_method` checks 10 exact AST shapes and 15 rejection/rollback
cases. Prior record/program tests are updated for newly supported syntax.
The lexer corpus includes the new function parser and method tests. Run
the Part 2 bootstrap test commands. Stage 0 remains unchanged.


## Part 13: custom operators

`operator.ult` adds OPERATOR and OPERATOR_NAME nodes for the Stage 0
custom arithmetic (+, -, *, /), comparison (==, !=, <, <=, >, >=), unary
(-, !, ~), and indexing ([] and []=) member definitions. Ordinary methods
and fields named `operator` remain valid. The name node spans the contextual
word and complete operator spelling; its anchor is the symbol, `[` for an
index getter, or `=` for a setter. Explicit parameter arity distinguishes
unary minus from subtraction. The record identifies the receiver; implicit
receiver lowering and qualified operator names are semantic work.

The shared function parser recognizes prefix/suffix @symmetric, only on
custom + or * with one numeric scalar parameter (unresolved named aliases
are checked later). Known invalid return and parameter shapes, wrong arity,
non-integer indices, non-boolean comparison/logical-not results and non-void
setters are rejected. Index getters may return a value or a single pointer
to a non-void element. Alias expansion, callback identity, duplicate overloads,
receiver mode, operator lookup and lowering remain deferred. Unions still
reject methods and custom operators. No additional arena allocations or
changes to Stage 0 are required.

`bootstrap_operator` checks 21 exact AST shapes and 27 rejection/rollback
cases, including fixed-capacity exhaustion. The lexer oracle also scans
operator source and tests. Use the Part 2 bootstrap test commands. Native
LLVM execution must still be verified on a configured build.


## Part 14: classic for and do-while loops

`statement.ult` recognizes classic `for (init; condition; update)` with any
of its three clauses omitted, and `do { ... } while (condition);`. `do` is
contextual and remains an identifier outside the braced loop form. The FOR
node has exactly four ordered children: FOR_INIT, FOR_CONDITION, FOR_UPDATE,
and the body. Each clause wrapper contains zero or one child and spans its
clause and delimiter; the anchors are the first semicolon, second semicolon,
and closing parenthesis respectively. The DO_WHILE node contains body then
condition in source order. `break` and `continue` are valid inside loop bodies
only, with nesting propagated through blocks and branches. Loop scopes and
continue-target lowering are deferred to semantic and code generation work.

As in Stage 0, the classic for initializer accepts a scalar variable
or simple-name assignment/update, and the increment requires an identifier
followed by an assignment or postfix update. Known pointer/array/aggregate
declarations, constants, calls, and member/index assignments are rejected in
the initializer. Alias-dependent restrictions are deferred. The assignment
parser shares a tail routine with the for update; only the latter leaves its
closing delimiter to the caller. Array iteration, loop hints and labeled
escapes are not yet implemented. No new allocations occur while parsing.

`bootstrap_loops` checks 30 exact AST shapes and 23 rejection/rollback cases,
plus the nested-loop depth limit. It checks all assignment/update operators,
contextual `do` identifiers, missing clauses, nested control flow, error
locations and pool exhaustion. The existing statement and declaration tests
remain applicable. The lexer oracle now scans the new test. Run the Part 2
bootstrap test commands; Stage 0 is unchanged, and native LLVM execution
still requires validation on a configured build.


## Part 15: array iteration and loop optimization hints

The parser recognizes `for (value : array)`, `for (*value : array)`, and
optional `, index` bindings. The ARRAY_FOR node has children ITER_VALUE,
optional ITER_INDEX, source expression, and body. ITER_VALUE has one IDENT
child; its anchor is the binding name for value iteration or `*` for pointer
iteration. ITER_INDEX anchors the index name. Sources are identifiers or
chains of inline dot fields; calls, indexing and arrow access are rejected.
Array type validation, scope and lowering are deferred to semantic analysis.

Loop optimization hints precede classic for, array for, while and braced
do-while loops. HINTED_LOOP contains one or two LOOP_HINT children in source
order followed by the loop. Each hint anchors its name and retains its
literal count as a child when present. `@unroll` accepts 2 through 1024;
`@vectorize` accepts powers of two from 2 through 64; `@nounroll` and
`@novectorize` take no argument. Duplicate or conflicting hints of the same
family are rejected. No LLVM optimization metadata is emitted yet.

`bootstrap_iteration` tests 24 exact AST cases and 32 rejection/rollback
cases, including pool exhaustion and preservation of an existing root.
Parsing performs no new memory acquisition. The test is registered with the
existing bootstrap CTest label and the lexer oracle scans its source.
The production C compiler is unchanged. Native LLVM execution requires a
configured toolchain.


## Part 16: switch statements

SWITCH contains the selector followed by ordered SWITCH_ARM nodes. Each arm
anchors `case` or `default`, then contains zero or more SWITCH_LABEL or
SWITCH_RANGE nodes followed by SWITCH_BODY (anchored at its colon). Labels
retain one expression; ranges retain lower and upper expressions and anchor
`..`. Empty bodies are valid. A direct final `fallthrough;` is represented by
FALLTHROUGH and must precede another case or default. It is not recognized
inside nested statements, and `fallthrough()` remains an ordinary call.
Duplicate defaults are rejected; label constness, type compatibility, range
ordering and overlap are deferred to semantic analysis. Switch depth is
tracked separately from loop depth: break permits either, continue only loops.
Switch expressions are deferred to a later part.

`bootstrap_switch` tests 24 AST cases and 21 rejection/rollback cases, with
pool exhaustion and preservation of an existing root. No new allocation is
performed during parsing. Registered under the bootstrap CTest label and
included in the lexer oracle. Native execution still requires the configured
LLVM toolchain; production compiler source is unchanged.


## Part 17: switch expressions

SWITCH_EXPR contains a selector and ordered SWITCH_ARM nodes. Unlike a
statement arm, its body is SWITCH_VALUE anchored at the colon, with exactly
one expression or INIT_LIST child and a required terminating semicolon.
Both forms share the arm-header parser and duplicate-default diagnostics.
The initializer implementation lives in expression.ult so switch arms can
reuse it without a circular include dependency. Initializer, nested switch,
selector and ordinary expression recursion share the same bounded depth
budget; failure restores the original cursor and AST count. No additional
arena allocation is performed during parsing. The expression participates
in ordinary precedence climbing and postfix parsing. Exhaustiveness, label
constness and common result types remain semantic checks. A standalone
identifier spelled fallthrough is an ordinary value in expression context,
not a control-flow instruction. Empty switches are accepted syntactically,
matching Stage 0; the semantic phase must reject empty switch expressions.

The bootstrap_switch_expression regression checks 24 AST cases and 23
rejection cases, including mixed initializer/switch depth, exhaustion,
source spans and rollback. bootstrap_program adds two integration cases
for local declarations and return expressions. Native LLVM execution is
still unverified in the development environment.


## Part 18: defer and named loop escapes

DEFER is anchored at the contextual identifier and contains one action
statement. Only calls, assignments, postfix updates and recursively nested
blocks of these actions are allowed. LOOP_LABEL is anchored at the label
identifier and owns a single loop (including a hinted or array loop).
ESCAPE is anchored at the contextual escape identifier and contains an
IDENT child preserving the target spelling. Numeric escape levels and
non-loop labels are rejected. Calls and variables named defer or escape
remain ordinary identifiers outside their contextual forms.

Label resolution (including duplicate active labels and invalid or missing
escape targets), binding capture, deferred action lifetime and LIFO cleanup
lowering remain semantic and backend work. The parser deliberately accepts
unresolved escape names. All new nodes belong to the existing transaction;
errors restore the cursor and AST count, with no new arena allocations.
The existing statement recursion limit bounds nested labels and defer blocks.

The bootstrap_scope_exit suite checks 24 AST cases and 15 error cases,
including bounded recursion, capacity exhaustion, contextual names,
source spans and transactional rollback. Native LLVM execution remains
unverified in this environment.

## Part 19: casts and type queries

The expression and type grammar share a recursion budget and implementation in
`expression.ult`; `type.ult` remains the compatibility include for type callers.
The parser preserves cast target types and operands, bitcasts, size/alignment,
offset, layout_size/layout_alignment and all current named type-info queries.
Primitive/tagged casts and named pointer casts are recognized syntactically.
Bare named casts require a future type-name table; parenthesized names remain
expressions until that infrastructure exists. For size/alignment, bare and
indexed names remain unresolved expression trees. Query results, cast validity,
field resolution and actual layout are semantic work. SIMD/mask type operands
are not yet supported. No production compiler behavior changes.

`bootstrap_type_queries` exercises AST shape, precedence, malformed operands,
rollback, capacity and mixed expression/type recursion limits.

## Part 20: SIMD and mask types

`expression.ult` recognizes `simd f32[4]`, `mask[4]` and their outer
pointer/array shapes. `BOOT_AST_TYPE_SIMD` has element and lane-literal
children; `BOOT_AST_TYPE_MASK` has only the lane-literal child. Lane counts
are literal 3 or powers of two from 2 to 64; known numeric element types
are limited to 512 total bits. Named elements preserve their spelling until
alias resolution; pointer-sized element widths use the host `usize` size.
Declarations, casts, bitcasts, type queries and operator signatures use the
same type parser. SIMD intrinsics, constructors and swizzles remain ordinary
call/member ASTs, as in Stage 0; intrinsic recognition, overload resolution,
operand checking and LLVM lowering are not implemented here.

`bootstrap_simd` checks AST shapes, diagnostics, rollback and fixed-capacity
allocation. Run `ctest --test-dir build-release-tests -R '^bootstrap_simd$'
--output-on-failure` after building the Stage 0 compiler.

## Part 21: fixed data-oriented storage declarations

`layout.ult` recognizes the contextual local declaration forms `soa P[N]`,
`aosoa(W) P[N]` and `aosoa_components(W) P[N]`, including explicit
`struct P` tags. Their AST nodes preserve, in order, the optional block width
(for blocked layouts only), record type, literal element count, variable name
and optional initializer. Missing initializers are distinct from explicit
`uninitialized` and ordinary aggregate initializers. Ordinary AoS arrays
continue to use the existing array declaration AST. Contextual layout names
remain usable as identifiers and calls when not in declaration form.

Counts must be positive representable integer literals (the Stage 0
array-shape reserved ranges are rejected); block widths must be powers of
two from 1 to 64. No physical storage type is synthesized: record identity,
field eligibility, component splitting, nested record flattening and LLVM
layout lowering are semantic/backend work. Views and layout binding are
not part of this patch.

`bootstrap_layout` exercises all four layout forms, contextual names,
initializer shapes, malformed widths/counts, exhaustion and rollback. Run
`ctest --test-dir build-release-tests -R '^bootstrap_layout$'
--output-on-failure` after building the Stage 0 compiler.

## Part 22: Non-owning view syntax

The parser retains contiguous, SoA, AoSoA and component-split runtime-sized
view types explicitly. A view has empty extent brackets, an unshaped element
type and, for blocked views, a literal power-of-two width. Declarations may
be unbound or initialized; split views cannot use braced initialization.
Function parameters may contain one descriptor pointer, while returns are
by value and file-scope only. Embedded views are allowed in ordinary structs.
Named element type resolution, backing storage, layout binding and code
generation are deferred. No descriptor storage is synthesized by the parser.
Run the bootstrap_views CTest regression with the bootstrap label.

## Part 23: Alignment and storage prefixes

Local alignment accepts literal powers of two up to 536870912 or an
unevaluated expression. Struct and field alignment require literal powers
of two up to 4096. Union alignment remains unsupported. A declaration
prefix node holds alignment and storage modifiers in source order followed
by the declaration; field groups retain alignment alongside their type.
File-scope storage keeps its existing wrapper. Local persist and thread_local
may appear before or after alignment, but duplicate modifiers are rejected.
Constant evaluation, actual padding, storage lifetime and TLS lowering are
semantic/backend work. Run bootstrap_alignment under the bootstrap CTest label.

## Part 24: Function optimization and CPU attributes

Function and method attributes share one duplicate/conflict mask across
prefix, post-internal and suffix positions. @inline and @noinline are
mutually exclusive; @optimize accepts exactly one decimal digit 0-3;
@cpu retains a literal signed comma-separated feature list. Argument
literals are children of the existing attribute node. Definition-only
restrictions and @inline conflicts with @cpu or @optimize match Stage 0.
CPU feature availability and the target whitelist are deferred to target
validation; no implicit CPU dispatch or code generation is introduced.
@naked and native assembly bodies are deliberately deferred together.
Run bootstrap_attributes under the bootstrap CTest label.

## Part 25: Native assembly and naked functions

Native assembly statements retain a raw braced token span, optional pure
attribute, and ordered outputs, inputs and clobbers. Each operand retains
its constraint, optional symbolic name, read/write prefix in its span,
and value expression. Fixed local tables enforce the Stage 0 limits of
30 operands, eight outputs and 64 clobbers; tied input validation and
tokenized symbolic placeholder checks require no extra arena allocations.
@naked allows exactly one plain assembly block and rejects operands,
clobbers, methods, main, prototypes and conflicting attributes.
Target instruction validation, constraint lowering, quoted placeholder
rewriting and pure legacy call syntax remain deferred. Plain legacy
asm calls remain ordinary call nodes. Run bootstrap_assembly under the
bootstrap CTest label.

## Part 26: Compile-time conditional syntax

`@comptime if` is recognized separately from ordinary `@comptime`
expressions. Function-scope conditions preserve both parsed braced blocks
and their lexical scopes. File-scope conditions retain the condition and
ordered branch spans. For a literal boolean (including grouping), only
the selected branch is parsed as declarations; the other remains a raw
brace-balanced token span. Nonliteral conditions retain both spans for
later prefix semantic evaluation. Nested selected branches use the existing
recursion budget. Else is optional; unbraced else-if is rejected.
Target expressions such as target.os and target.arch use ordinary member
access; target constants and shadowing are semantic work. No includes are
opened, nonliteral conditions are not evaluated, and selection does not yet
generate code. Run bootstrap_conditional under the bootstrap CTest label.

## Part 27: File loading and include dependency graphs

`files.ult` builds an arena-owned graph of separately parsed source files and
ordered include occurrences. File and edge tables are fixed-capacity, and each
file owns its immutable source, token buffer and AST. Each include resolves
relative to the including file. Physical identity (volume/file index on Windows,
device/inode on Linux) deduplicates aliases and closes cycles, including root
cycles. Every encountered include still records its path, source file/node and
target file. Selected literal conditional blocks are walked; unresolved top-level
conditions increment `deferred` and their raw branches are not opened. This is a
partial graph in that case, not a complete dependency manifest or merged AST.
The caller must not proceed as though conditional evaluation has completed.

The small `file_host.c` bridge uses OS open/read/identity/close operations on the
same handle; Windows uses ANSI paths like Stage 0, Linux uses byte paths. No
application heap allocation is used. The existing virtual-memory library
limits the registered native test to Windows and Linux. Files are checked for
embedded NUL and length changes during reading, but concurrent same-length
writes are not a guaranteed coherent snapshot. Path names are limited to 4095
bytes, include descent to 64 unique active files, and all tables and source
storage are bounded by the caller's arena. The shared path scratch buffer is
fixed size. Failure restores the original arena mark and leaves the output
unchanged, with copied error path and lexical/parser coordinates when available.
The caller must not rewind a successful graph while using its pointers.

Run `bootstrap_files` under the bootstrap CTest label. It links the temporary
OS bridge and existing memory library as a test-only static library. Include
expansion into a single declaration stream, cross-file type recognition, prefix
semantic evaluation, target selection and complete dependency generation are
not implemented yet. Neither production compiler nor parser is replaced.

## Part 28: Symbol storage and lexical scopes

`symbols.ult` supplies a fixed-capacity identifier table for later semantic
passes. A name borrows its immutable spelling from a live source/token buffer;
FNV-1a hashes accelerate comparison, but full byte equality resolves collisions.
Caller-selected namespace keys distinguish values, types, tags and labels.
These are table keys, not a decision about final language namespace policy.
Each symbol retains its kind, one-based scope ID, file ID and AST node ID.
Each table starts in a root scope. Scope entry creates a stable scope record;
leaving a scope unlinks its declarations in reverse insertion order, restoring
shadowed names even when different names collide. Local-only lookup checks the
current scope; normal lookup walks the active bucket chain. Closed scopes and
symbols remain readable by ID for later passes. Capacity counts every symbol
and scope created during a table lifetime, not just simultaneously active ones.

All arrays are allocated at initialization from an existing BootArena. No
memory acquisition occurs during insertion, lookup or scope exit. Initialization
rolls back on allocation failure; duplicate, invalid or exhausted insertion
leaves the table and output ID unchanged. The caller must retain source bytes
and table allocations for the entire lifetime and must not mutate records or
copy the live table. IDs and pointers become invalid after arena rewind.
Expected lookup is constant time at reasonable load, worst case linear in a
bucket chain; scope exit is linear in its own declaration count. No automatic
resize, overload grouping, declaration collection, semantic namespace rules or
cross-file resolution is implemented. Run `bootstrap_symbols` under the bootstrap
CTest label. Tests cover identical spellings in separate sources, actual FNV
hash collisions, shadowing, namespace separation, stable retired IDs, sibling
scopes and transactional exhaustion. The production compiler is unchanged.

## Part 29: Top-level declaration collection

`collect.ult` builds a fresh root-scope declaration index from a successful
`BootFiles` graph. It expands includes at the point of encounter using the
ordered dependency edges and a temporary visited-file array; repeated and
cyclic includes do not duplicate registrations. Literal-selected declaration
blocks are traversed; unresolved file-scope conditions are counted and skipped.
A nonzero `deferred` means the index is partial. This does not execute prefix
semantics or guarantee that every legal Stage 0 program can be loaded.

Each name is registered in the value, type or record-tag key space. Inline
record aliases reference the same record declaration as their tags, with their
own name token. Constants, variables, function names, aliases, distinct types,
enums, callbacks and split/view storage declarations are recorded. Storage and
alignment wrappers are unwrapped; their AST parents still retain modifiers.
Record members and local declarations are not global names. A name group has
one stable symbol ID and a linked sequence of declaration occurrences in
encounter order. All function occurrences (prototypes, definitions and potential
overloads) are retained, without deciding whether their signatures agree.
Non-function duplicates in the same key space fail with both source references.
Additional cross-namespace conflicts, reserved names, linkage, type identity,
prototype merging and body/name binding remain semantic work.

The result owns fixed-capacity arrays in the supplied arena, borrows source
spelling and AST references from the immutable graph, and has no automatic
growth. Build failure restores the arena mark and leaves the output untouched.
The temporary visited array is reclaimed on success. The collector enforces a
combined include/conditional traversal depth limit of 256. Cross-file token
lookup compares source spelling, not addresses. Do not rewind the graph or the
index while using either. The root-scope symbol table is for this pass only;
local binding will need its own scope capacity or a separate index.

Run `bootstrap_collect` with the bootstrap CTest label. The test fixtures
exercise ordered inclusion, cycles, inline aliases, three function occurrences,
partial conditional handling, split storage names, cross-file duplicate
source references, invalid dependency edges and capacity rollback. The test
uses the existing file host bridge. Native LLVM execution is not yet verified.

## Part 30: semantic type identity

`semantic_types.ult` introduces a fixed-capacity table of semantic type keys.
IDs are one-based and local to a table; zero means invalid or unavailable.
Initialization registers the fourteen scalar identities (including void, bool,
char and str). `usize` and `isize` resolve to the native-width unsigned and
signed integer identities, respectively, using an explicit 32/64 target-width
parameter. The Stage 0 lexer already maps f32/r32 and f64/r64 to the same tokens.
Integer width and signedness helpers intentionally exclude char, bool and nominal
types. Underlying enum/distinct types are not yet resolved.

Pointer and fixed-array keys refer to canonical element IDs. Array dimensions
are represented by nested array identities, with the innermost dimension
constructed first. The table does not itself validate all declaration-shape
restrictions or evaluate extent expressions. Nominal struct, union, enum,
distinct and callback keys use the declaration's (file,node) origin in one
immutable source graph. Inline aliases must use the same origin as their tag;
transparent aliases must return their resolved target ID. No graph lookup or
signature validation is done by the type table itself.

Hash buckets chain entries by stable ID, compare complete keys, and reuse an
existing identity even when the table is full. Allocation occurs only during
initialization from already committed arena memory. Failed initialization
rewinds the arena and leaves the output untouched. The table borrows the
identity domain of the graph; do not mix IDs from different tables or graphs,
mutate entry keys, or rewind the arena while using the table.

Run `bootstrap_semantic_types` via the bootstrap CTest label. The test exercises
primitive IDs, native-width aliasing, forced collisions, pointer/array shape
identity, nominal origins, exhaustion, and initialization rollback. The actual
Stage 0 frontend and sanitizer-enabled C translation passed locally; native
LLVM execution remains unverified. Semantic AST binding, alias resolution,
SIMD/view keys, sizes, alignment, and ABI lowering are subsequent work.

## Part 31: named type resolution

`resolve_types.ult` connects the collected type/tag symbols to a new canonical
semantic type table. Bindings use stable symbol IDs; transparent aliases reuse
the target ID, while typedefs and enums retain nominal identity and their
resolved scalar integer representation. Struct and union tags and inline
aliases converge on the same declaration origin. Callback identities are
nominal; signatures are not checked yet. Pointer and literal fixed-array
syntax resolves recursively, with dimensions composed from innermost to
outermost. The explicit target width bounds native-sized integer identities
and array extents. Alias dependency cycles fail with the referring token;
nominal record fields are not traversed during registration, so recursive
record pointers are not mistaken for alias cycles. By-value layout cycles
will be checked in the layout pass.

This is an experimental resolution pass over a complete immutable index.
It permits forward lookup in that index; Stage 0 declaration-order rules
are not enforced yet. Nonliteral bounds, unsized parameters, SIMD and view
aliases, and unresolved compile-time branches report deferred rather than
inventing a type. Enum member value validation and alias-dependent shape
restrictions are not yet complete. The pass resolves name identities, not
physical layout. Build failure rewinds the arena and leaves output untouched.
After success, `boot_resolve_type_node` resolves additional syntax in the same
graph/index, undoing newly interned keys in reverse insertion order if it
fails. No new memory is acquired during lookup. The graph, index and result
must remain live and unmodified, and IDs cannot be mixed between results.

Run `bootstrap_resolve_types` using the bootstrap CTest label. Fixtures cover
cross-file aliases, nominal identity, recursive record pointers, array order,
32/64-bit native integers, cycles, missing names, wrong record tags, invalid
integer bases, unsupported constant bounds, partial indexes, target extent
limits, arena rollback, and rollback of partially interned derived types.
The Stage 0 frontend and sanitizer-enabled C translation were tested locally;
native LLVM execution remains unverified.

## Part 32: physical type layout

`physical_layout.ult` computes object size and alignment for the canonical
scalar, pointer, callback, array, record, enum and distinct-type identities.
Void has no storage (zero size/alignment). Arrays use the padded element size
as their stride. Struct fields use natural or stronger requested alignment;
record size is rounded to the maximum effective alignment. Unions overlap at
offset zero and round their largest member size to their maximum alignment.
Each source field gets an arena-backed entry, retaining owner/type IDs, source
origin, offset and effective alignment. Per-record links preserve source order
even if discovering a nested record interleaves field allocation. Record methods
and member constants occupy no object storage.

The target model assumes pointer alignment equals pointer size, ordinary 8/16/32
bit scalar natural alignment, and an explicit 4- or 8-byte ABI alignment for
64-bit scalars. The target size limit is also bounded by host usize. This is not
a full LLVM data-layout implementation: explicit aggregate alignment carrier
availability, unusual ABIs, SIMD/view types, nonliteral bounds, callback
signature legality, and other field-shape restrictions remain deferred.
The pass inherits Part 31's permissive forward type lookup. By-value cycles,
including arrays of records, are rejected; pointer recursion does not require
pointee expansion. Type IDs interned while resolving fields and all arena
allocations roll back on failure. The layout is a snapshot of the type table;
new types created after a successful build require rebuilding the layout.

Run `bootstrap_physical_layout` via the bootstrap CTest label. Tests exercise
64-bit and two 32-bit scalar alignment configurations, grouped over-alignment,
weaker-than-natural alignment, nested records, interleaved field discovery,
array strides, union padding, typedef/enum storage, callback pointers, direct
and mutual by-value cycles, size overflow, unknown/deferred types, void fields,
field capacity and transactional rollback. The Stage 0 frontend and a
sanitizer-enabled C translation passed locally. Native LLVM execution and
comparison with actual LLVM target data layouts remain unverified.

## Part 33: semantic SIMD and mask types

Numeric vectors are canonicalized by scalar type and lane count; masks have a
separate identity and byte-lane storage, as in Stage 0. Transparent aliases
resolve before validating numeric element identity and the 512-bit width
limit. Native-sized element widths are checked against the requested target,
not the bootstrap host. Lanes must be 3 or a power of two from 2 through 64.
Physical layout models natural power-of-two vector alignment and allocation
size, including padding for three-lane vectors. Arrays and record fields use
this allocation size. This is an explicit default ABI model, not a query to
LLVM target data: targets with different vector alignments remain unverified.
The pass does not yet resolve SIMD intrinsic calls or generate instructions.
Run `bootstrap_semantic_vectors` via the bootstrap CTest label. The older
physical-layout deferred-field fixture now uses a nonliteral array extent.

## Part 34: semantic view types and descriptor layouts

The canonical key identifies the element type, layout family and block width
(zero for contiguous and SoA views). Runtime length and backing address are
not part of type identity. Transparent aliases resolve before interning.
The target ABI model uses two pointer-sized slots for contiguous descriptors
and three for split descriptors, matching Stage 0's private record shape.
Descriptor pointers and embedded descriptors use the normal physical-layout
path. The descriptors never own or expand the storage of their element type.
Split-record eligibility is checked in the physical pass: no explicit
alignment, arrays, pointers, masks or other unsupported leaves; only component
views permit recursive nested value structs (bounded to 64 levels).

Run `bootstrap_semantic_views` via the bootstrap CTest label. Tests cover
32/64-bit descriptor sizes, embedded offsets, canonical identities, signature
pointer syntax, invalid shapes, split-record restrictions, non-owning
recursive descriptors and arena/type-table rollback. The existing resolver
still permits forward type lookup (Stage 0 requires earlier record definitions);
the recursive descriptor test exercises the bootstrap layout model, not a
claim of Stage 0 source acceptance. Backing-column offsets, block strides,
layout binding, descriptor member semantics and function signature validation
remain deferred. Actual LLVM ABI parity remains unverified.

## Part 35: physical split-storage layouts

`split_layout.ult` calculates backing storage independently of descriptors.
Call `boot_split_build` with a completed physical layout, its matching semantic
index, a record type, layout family, extent, block width and metadata capacity.
It builds column/group entries with stable one-based IDs, field references,
parent-relative offsets, sizes, alignment and leaf element strides. Component
vectors split into scalar groups and nested component records retain their
physical group padding. AoSoA allocates full-width blocks, even for a partial
last block. `boot_split_offset` computes leaf addresses as byte offsets and
rejects group access or logical indices outside the requested extent.

The caller provides arena storage for metadata only; no backing storage is
allocated. Both zero runtime extent and nonzero fixed extents are supported.
Invalid types, column exhaustion and sizes above target PTRDIFF_MAX fail
without publishing output or consuming arena space. Component views now also
reject vectors with more than four lanes in the physical descriptor pass.
Run `bootstrap_split_layout` via the bootstrap CTest label. Tests cover flat
columns, vector padding, nested groups, tail lanes, zero extent, invalid
records, overflow, rollback and modeled 32/64-bit targets. The calculator
is not yet connected to declaration lowering or runtime layout queries;
LLVM target ABI parity remains unverified.

## Part 36: semantic function signatures

`signatures.ult` builds a fixed-capacity table indexed by top-level declaration
occurrence, with canonical return and parameter IDs and a flat parameter pool.
It retains definition/prototype status, external linkage, callback nominal
identity and nodiscard. Bounded array borrows keep their array ID; unsized
borrows keep the element ID with a distinct shape flag. Foreign and callback
ABI checks mirror the supported scalar and pointer categories. Callback
matching compares return and parameter identities and shapes, excludes main,
and prevents losing a nodiscard obligation. Failed builds restore both the
arena marker and newly interned type keys. Build signatures before physical
layout so that newly interned types are included in layout computation.

Run `bootstrap_signatures` through CTest. Tests exercise alias resolution across
includes, prototype/definition matching, callback matching and mismatch, array
borrows and returns, external ABI rejection, unresolved names, nodiscard void
rejection and capacity rollback. The positive fixture and test driver pass the
Stage 0 frontend; the algorithm passes a sanitizer-enabled C translation.
Method and operator signatures, overload merging, expression-dependent array
bounds, full ABI lowering and native LLVM execution remain deferred.

## Part 37: overload groups and prototype merging

`overloads.ult` builds an arena-owned index after `boot_sig_build`, before
body analysis. Each distinct parameter signature has one canonical entry.
Every occurrence maps to that entry, which prefers a definition over a
prototype. Return type, nodiscard and internal linkage must agree. Duplicate
definitions and foreign declarations are rejected. Overloaded groups require
local definitions with eligible signatures: no raw pointer/array/callback
parameters, shaped returns, external, main, CPU or naked functions. The
index retains occurrence IDs for diagnostics and never modifies the AST or
semantic type table. A failed build rewinds its arena allocations.

`boot_overload_select` accepts already typed argument identities and shapes.
Exact matches cost zero and each safe scalar widening costs one, as in Stage
0. Equal-cost winners are ambiguous; declaration order and return type do
not select a winner. No allocation occurs during selection. Literal-dependent
conversions, expression typing, method/operator overloads, native symbol
mangling and final call ABI validation remain deferred. The table and its
source signatures must remain alive together. Run `bootstrap_overloads`
via the bootstrap CTest label.

## Part 38: function-local lexical binding

`bindings.ult` builds a per-function binding table from a definition's
semantic signature. It owns a separate local symbol table, dense AST-node
reference map and local type/parameter-shape metadata. Global references
retain global symbol IDs; local and label references retain their own IDs
after a scope closes. Parameters and the outermost body share a scope,
initializers are visited before inserting the declaration, and loop
initializers, nested blocks, unbraced bodies, switch arms and array iteration
use bounded lexical scopes. Local declarations can shadow outer names.
Duplicate local names, unknown ordinary values, and unresolved escape labels
produce file/node diagnostics. Labels cannot duplicate an enclosing label.

Build signatures first and bindings before physical layout, since explicit
local types may intern additional keys. Failed builds rewind the arena and
reverse any newly interned type keys. The table has fixed symbol/scope
capacities and a bounded traversal depth. Source AST and declaration index
remain unchanged. `pending` counts deferred sites, not unique symbols.

This is a partial semantic pass, not a complete body checker. Unknown bare
callees and member bases remain pending (intrinsics/type namespaces); member
lookup, compile-time branches, type/layout queries and assembly bodies are
deferred. Inferred constants, split storage and iteration element types
have pending type metadata; nonliteral array bounds remain deferred. Method
receivers, operator bodies, full type checking, overload selection and
code generation are not implemented by this pass. Run `bootstrap_bindings`
via the bootstrap CTest label.

## Part 39: scalar expression typing

`expression_types.ult` provides allocation-free scalar inference over an AST
and optional function binding map, literal default types, contextual literal
conversion, safe numeric common types, scalar arithmetic/comparisons/logical
and bitwise operations, and literal shift/divisor checks. Integer magnitudes
are decoded with overflow checks, including signed minima. Decimal tokens
are classified by order of magnitude; cases at the f32/f64 maximum boundary
are explicitly deferred pending a correctly rounded decoder. No decimal
value is generated yet. The destination-context checker propagates numeric
types through ordinary arithmetic rather than requiring the default
intermediate type to widen. It does not evaluate expressions.

This is a root-expression API, not a complete function-body pass. Global
values, calls, pointers, casts, member/index expressions, aggregates, SIMD,
custom operators, inferred constants, nonliteral shift/divisor checks and
remaining contextual unary rules are deferred. The caller supplies matching
AST and binding tables and retains ownership of the source. Failed checks
leave the AST, binding and type tables unchanged. Run
`bootstrap_expression_types` via the bootstrap CTest label.

## Part 40: raw pointer expression typing

The root-expression checker now resolves raw pointer values from local
bindings, address-of on supported mutable local places, explicit dereference
chains, pointer-plus/minus-integer, compatible pointer differences (target
`isize`), pointer equality and ordering, and contextual null. Null is not
implicitly typed as `void*`, and mismatched raw pointers are not converted
implicitly. Bare null without a destination is deferred. Void pointer
arithmetic and dereference, null ordering and non-addressable operands are
rejected. Pointer arithmetic does not establish runtime bounds, provenance
or lifetime.

The checker may intern new pointer identities in the existing bounded table.
On a failed inference or destination check, appended entries and hash bucket
heads are restored. Successful checks preserve newly interned types; no arena
allocation takes place. Pointer differences in arithmetic destination contexts
use pointer operand types rather than scalar destination propagation.

This pass is intentionally limited to local scalar and pointer places. Global
addresses, member and index places, borrowed or owned array addresses,
aggregate dereference, casts, callback comparisons, and pointer-returning
calls remain deferred. It is not a complete function-body checker. Run
`bootstrap_pointer_types` via the bootstrap CTest label. The fixture includes
intentionally invalid semantic cases; `valid.ult` is a Stage 0 reference.

## Part 41: built-in access expression typing

The opt-in `BootExprAccess` context supplies a source graph and physical
layout table built against the same type table (build the layouts after local
binding). `boot_expr_infer_access`, `boot_expr_check_access` and
`boot_expr_check_place` resolve local ordinary aggregate values, built-in
array and raw-pointer indexing, nested record/union fields, arrow access,
aggregate dereference and mutable local places. Fixed bounds are checked for
literal indices; unsized borrows and raw pointers carry no static bound.
Address-of supports selected elements and ordinary owned one-dimensional
arrays, but not a borrowed whole array. Field lookup uses declaration source
spelling and stable physical-field IDs, not token indices across files.

The legacy inference/context entry points keep their scalar/pointer-only
behavior. No runtime bounds checks or loads are emitted. Globals, computed
pointer place roots, member constants/methods, custom indexing, views, SIMD
lanes, and some array-pointer shapes remain deferred or unsupported by this
subset. The physical layout table must remain alive and must correspond to
the semantic type table. New pointer IDs do not require a physical layout
entry for field lookup. Failed checks rewind newly interned identities and
leave output and arena storage unchanged. Run `bootstrap_access_types` via
CTest; its intentionally invalid source is parsed by the bootstrap frontend,
while `valid.ult` is also accepted by Stage 0.

## Part 42: explicit casts and bitcast typing

Populate the optional declaration index, type resolution, and one-based file
ID in `BootExprAccess` to enable cast analysis. The graph, AST and type table
must describe the same compilation unit. Existing access-only callers can
initialize the new fields to null, null, and zero.

The checker resolves cast destination syntax with the existing named-type
resolver. Numeric conversions, raw pointer reinterpretation, null-to-pointer,
unsigned address conversions, enum/distinct-to-integer conversions, scalar
broadcast and same-lane numeric SIMD casts are supported. Bitcast uses total
numeric value bits, not padded allocation size; masks, pointers, nominal
integers and aggregates are excluded. A successful cast yields a typed value
without the source literal's contextual conversion privileges. Failed checks
restore appended canonical types and their bucket chains without allocating
more memory. Legacy entry points without a resolution context defer casts.

Bare named C-style casts remain a parser limitation; named bitcast targets
are resolved. Array-to-pointer conversions, runtime conversion results and
LLVM lowering are not implemented by this pass. Run `bootstrap_cast_types`
via CTest. The test exercises 38 cases under each target-width model and
checks exhaustion, rollback and destination-context validation. The separate
valid fixture can be checked against Stage 0.

### Part 43: Call typing and callback resolution

Set `BootExprAccess.signatures`, `overloads` and `scratch` to the existing
signature table, canonical overload index and an initialized scratch arena.
These are optional; earlier expression entry points continue to defer calls.
`boot_expr_resolve_call` returns the selected declaration occurrence, result
type, indirect-call flag and nodiscard obligation. On failure, newly interned
types are removed and the output record is unchanged. Overload scratch is
rewound on every exit; no OS pages are acquired by analysis.

Direct calls use lexical bindings and canonical merged definitions. Overloads
rank exact inferred types before fitting literals and safe widening; equal
costs are errors. Unknown decimal boundary conversions defer when they may
affect the winner. Non-overloaded calls check argument types contextually;
overloaded arithmetic arguments also receive the selected destination context.
Bounded array parameters require sufficient known extent; unsized parameters
accept compatible named pointer or array storage. Local callback values and
callback fields can be invoked. Contextual callback conversion checks nominal
identity, function signature and nodiscard obligations, including null.

Intrinsic calls, methods, global callback values, custom operators, aggregate
literal arguments and raw-pointer array decay remain incomplete. Borrowed
pointer temporaries are not supported. Discarded-result checks belong to the
statement pass; this pass only reports the nodiscard obligation. Run
`bootstrap_call_types` via CTest. The invalid fixture is for bootstrap
analysis only; `valid.ult` is independently accepted by Stage 0.

### Part 44: Aggregate initializer typing

`boot_expr_check_access` now validates positional and designated aggregate
initializers using their destination type. Fixed arrays, records, unions,
SIMD vectors and masks have exact positional counts (a union selects one
member). Array copies require identical canonical shapes; scalar broadcasts
are checked against the element type. Nominal record copies preserve type
identity. Nested lists recursively check their selected field or element.

Designated initializers support sparse lists, literal indices, field names,
chained inline record/array paths and continuation at the next available
ordinal. Equal paths and ancestor/descendant overlap are rejected. Temporary
path records are allocated from the existing optional scratch arena, in
proportion to the number of written values, not the destination extent.
The arena is rewound on every exit; failed checks also restore canonical
type additions. No AST mutation or backing object allocation occurs.

Nonliteral constant indices, view literals, split layout initialization,
brace arguments not recognized by the parser, and storage-class restrictions
(including uninitialized storage) remain deferred. Whole-function checking
is not implemented here. Run `bootstrap_initializer_types` via CTest. Its
55 cases exercise both target-width models, including sparse initialization,
overlap, conversion failure and scratch exhaustion. The valid fixture is
also accepted by Stage 0's frontend.

### Part 45: Declaration and assignment typing

`boot_stmt_check_types` validates one declaration, prefixed declaration,
assignment or postfix update using its existing function bindings and
expression access context. It checks mutable places, destination-context
conversions, array copies and broadcasts, numeric compound operators,
integer shift counts and literal zero divisors, raw pointer updates, and
automatic uninitialized storage (including rejection of nested view
descriptors). Explicit literal alignment is accepted. No AST or binding
mutation occurs. Failed or deferred checks rewind newly interned types;
initializer and call scratch allocations retain their existing rollback.

Constants and persistent/TLS initializers still require compile-time
evaluation and report DEFERRED after any available type checks. Inferred
constants, nonliteral alignment, split layouts, view binding, vector
compound operators, custom record operators and whole-function control
flow are not validated by this pass. It is a per-statement API, not an
execution or lowering pass. Run `bootstrap_statement_types` via CTest.
The 76 cases run for both target-width models, with scratch exhaustion,
failed type interning rollback and a Stage 0-compatible valid fixture.

### Part 46: Function body and structured control-flow validation

`boot_flow_check_function` connects bound function signatures with the existing
expression and statement checkers. It validates explicit returns, expression
function tail results, boolean conditions, nested blocks, classic for/while/
do-while loops, loop-control statements, labeled escapes, deferred actions,
and discarded direct or indirect calls (including @nodiscard). It checks
all visited statements, including those after a return. An if/else guarantees
return only when both arms do; loops are conservatively not considered to
prove a return, matching Stage 0. The main entry point is exempt from the
missing-return rule. The AST and bindings remain unchanged. Failed and
deferred checks restore newly interned types, including their hash chains;
temporary initializer and call scratch storage is reused as before.

Switch semantics, array iteration, compile-time branches, intrinsics and
constant evaluation remain explicitly deferred. This is not a general CFG,
lifetime checker or code-generation pass. Run `bootstrap_flow_types` via
CTest. The 54 function cases run under both modeled target widths, include
scratch exhaustion and type-table rollback, and have a Stage 0-compatible
valid fixture.

### Part 47: Closed scalar constant evaluation and type queries

`boot_const_evaluate` computes inferred integer and boolean constants using
canonical type IDs and target-width bit patterns. It handles grouping,
integer arithmetic, bitwise operations, shifts, comparisons, short-circuit
boolean operators, integer casts and equal-width integer bitcasts. Arithmetic
wraps to the inferred width; division by zero, signed minimum divided by
minus one, and invalid shift counts are rejected. Skipped logical operands
are still checked for supported syntax and types.

The evaluator also resolves closed type queries: `size`, `alignment`,
`offset`, `same_type`, type predicates, `lane_count` and `field_count`.
Record layouts come from the existing physical layout table; derived pointer,
array and vector layouts are computed without enlarging that cache. Bare
layout names use only the global declaration namespace. This API is not a
function-local name resolver. Failure preserves the result and rewinds any
newly interned types, including hash-chain changes. No additional arena
allocation is required by evaluation itself.

Global constant dependencies, destination-context evaluation, floating-point
and aggregate constants, function execution, split-storage queries and
compile-time branch selection remain deferred. This pass is not yet wired
into whole-function validation. Run `bootstrap_constant_eval` via CTest.
Its 86 cases run under both modeled target widths. The separate `valid.ult`
fixture contains supported non-layout cases suitable for the Stage 0 frontend;
compile-time layout cases are excluded from that fixture because the standalone
frontend harness does not supply target ABI information.

### Part 48: global scalar resolution

`globals.ult` builds a fixed-capacity symbol-indexed table using the existing
source graph, declaration index, semantic types and layout cache. Integer and
boolean constants and global scalar initializers have target-width values.
The dependency walk diagnoses cycles before rejecting acyclic forward value
references, including across include boundaries. Mutable globals cannot be
read as constants. Unsupported initializers, split storage, destination-context
arithmetic and additional storage modifiers are explicitly deferred. A successful
build can therefore be partial: inspect `BootGlobals.deferred` before lowering.

Install the returned table in `BootExprAccess.globals` to enable global reads
and mutable scalar places in function-body checking. The table must outlive that
check and belong to the same declaration and type tables. `boot_globals_build`
leaves the output unchanged and restores arena/type-table state on failure.
The `bootstrap_global_types` test covers 32/64-bit models, dependencies, cycles,
forward/missing names, constant mutation, overflow, and rollback.

### Part 49: disposable compilation-unit semantic check

`unit.ult` connects file loading, declaration collection, type resolution,
function signatures, physical layouts, overload grouping, global scalar
resolution, local binding and structured function-body checks. Call
`boot_unit_check(arena, path, length, &limits, &report)` with a committed
caller-owned arena and explicit target ABI and capacity limits. No driver or
code generator is involved. The API restores the original arena mark on all
outcomes. Function-local binding storage and type identities are discarded
after each body, so memory use does not accumulate with the number of bodies.
The report contains only value data: stage, stage-local detail and nested
resolution cause, a copied path (up to 4095 bytes), line/column, and counters.
File/node IDs are diagnostic ordinals, not usable handles after the check.

`BOOT_UNIT_OK` means the implemented passes completed for the supported
subset; it is not proof of full Stage 0 semantic equivalence. `PARTIAL` means
an explicitly deferred operation was found; `FAILED` means a pass rejected
input or could not finish (including exhausted capacity). A later hard failure
replaces an earlier partial diagnostic. An unresolved top-level condition or
signature/layout dependency blocks dependent stages. Body-level deferral
stops that body's check at its first unsupported construct but other bodies
are still visited. Methods, operators, member constants and enum definitions
are conservatively marked partial because the current free-function passes
do not fully check them. The first deferred issue is reported unless a hard
failure supersedes it. Unimplemented syntax may still be rejected during
parsing. This checkpoint is not a replacement compiler or a lowering API.

Run `bootstrap_unit` via CTest. Fixtures include a valid two-file program,
prototype/definition merging, earlier deferred and later invalid bodies,
cross-file diagnostics, every major pass failure, conditional and record
member deferral, repeated calls and capacity failure, on 32/64-bit models.

### Part 50: frontend checkpoint (stop before LLVM lowering)

Build the standalone semantic checker on Windows or Linux with the existing
Stage 0 compiler, with `BUILD_TESTING=ON`:

```powershell
cmake --preset release-tests
cmake --build build-release-tests --target ultima_bootstrap_frontend
$env:ULTIMA_BOOTSTRAP_SOURCE = (Resolve-Path tests/bootstrap_unit_fixtures/valid.ult).Path
.\build-release-tests\bootstrap-frontend\UltimaBootstrap.exe
Remove-Item Env:ULTIMA_BOOTSTRAP_SOURCE
```

On Linux, use a locally configured test build and set the environment only
for the invocation, e.g. `ULTIMA_BOOTSTRAP_SOURCE=tests/bootstrap_unit_fixtures/valid.ult ./build-release-tests/bootstrap-frontend/UltimaBootstrap`.
The environment variable is an explicit temporary input bridge because Stage 0
requires `i64 main()` with no arguments. The checker uses a single fixed
64 MiB (rounded to OS pages) reservation, with fixed metadata limits, and
reports copied diagnostic paths and stage-local numeric codes. It does not
execute the input or produce machine code. Windows paths use the existing
narrow OS file API; full Unicode path support is not established.

Exit codes: 0 checked subset, 1 partial/deferred, 2 failure, 3 absent/empty or
oversized input path, 4 VM failure. Capacity exhaustion is a stage failure,
not evidence that the input program is invalid. An OK result is not a claim
of full Stage 0 parity, and a PARTIAL result is not a successful compile.

Run the complete native bootstrap gate before resuming feature work:

```powershell
cmake --build build-release-tests --target Ultima ultima_bootstrap_lexer_reference
ctest --test-dir build-release-tests -L bootstrap --output-on-failure --no-tests=error
```

This includes `bootstrap_checkpoint`, which compiles the standalone checker
with Stage 0, exercises all three check outcomes, cross-file diagnostics,
entry-point signature rejection, missing source and missing input. The lexer
oracle now includes every bootstrap implementation/header and bootstrap test
entry at this checkpoint, with a bounded 256 KiB per-file buffer. Arena
allocation rejects inconsistent bounds; the signature pass checks the native
entry-point type and arity.

**Checkpoint boundary:** the C compiler remains authoritative. No native
LLVM lowering, self-compilation, production ABI guarantee, full semantic
parity or macOS support is implied. Before proceeding, run the native gate on
a real supported LLVM installation and address its failures. Then review
syntax and semantic gaps (particularly methods, operators, compile-time
execution, intrinsic calls, local inferred constants, iteration/switch/view
semantics, exact target layout parity and diagnostics). A lowering API will
need retained typed representations rather than the disposable checker
transaction. Do not start a second backend while these boundaries remain
unreviewed.

### Part 51: type layout queries and strict self-analysis gate

The body checker now shares type-spelling resolution and physical layout
lookup with the constant evaluator for `size(T)` and `alignment(T)`. Function
expressions return the Stage 0 `u64` type on both target-width models; the
existing constant evaluator's `usize` result convention is unchanged in
this part and remains a parity item for 32-bit targets. A bare name shadowed
by a local is explicitly deferred; arbitrary value operands, borrowed arrays,
offset/type-info queries in bodies and unknown aliases are not newly supported.
The existing unit regression checks valid type queries, local shadowing, void
and narrowing conversions under both pointer-width models.

After building and running the regular bootstrap tests, run:

```powershell
cmake --build build-release-tests --target ultima_bootstrap_self_check
```

This opt-in target builds the checker and analyzes `bootstrap/check.ult`
with its real include graph. It prints the full report and fails if analysis
is partial, fails, times out, has deferred counters, or does not visit/check
functions. It is deliberately separate from the normal regression label until
self-analysis is complete. A passing result would establish only semantic
subset self-analysis, not code generation or self-hosting.

### Part 52: scalar print and consistent layout query types

The semantic call checker recognizes a pending bare `print` callee by its exact
spelling. A successful scalar print statement has a void result, no declaration
occurrence (zero), and no discarded-result obligation. Exactly one argument is
required. Callback, vector and void arguments are rejected; other nonprimitive
shapes remain deferred rather than inventing backend support. Ordinary unresolved
callees are still deferred. Void calls cannot be used as value expressions.

Type `size`, `alignment` and field `offset` constants now produce `u64` on both
32-bit and 64-bit semantic targets, matching Stage 0 and the Part 51 body checker.
Reflection counts and value/layout queries are not changed by this correction.
The unit fixtures exercise success, invalid calls, unknown calls and global layout
queries on both target widths. Local inferred constants remain a later task.

### Part 53: bound scalar local constants

Function-local integer and boolean constants can now be explicitly typed or
inferred. The scalar evaluator consumes lexical binding IDs for local and
global references, preserves shadowing and declaration order, and rejects
mutable local dependencies. Proven values are stored by local symbol ID in
existing arena-owned metadata; failed declarations publish nothing and a
failed function check clears its evaluated values before rewinding types.
Named constants retain their declared/inferred types rather than becoming
contextual integer literals. Layout queries with ambiguous local operands,
non-integer/non-boolean constant values, destination-context arithmetic and
unsupported compile-time execution remain deferred. The binding pending count
continues to describe the initial binding pass, not semantic completion.

Regression fixtures cover inferred and explicit declarations, nested scopes,
global references, shadowing, immutable values, arithmetic traps, narrowing,
unsupported contexts, and failed function cleanup on both pointer widths.
The standalone checkpoint keeps a genuinely partial floating constant case.

### Part 54: constant-dependent local array dimensions

Direct one-dimensional local owned arrays with expression bounds bind the
bound in the declaration's original lexical scope. Statement checking then
uses the existing scalar constant evaluator, after earlier constants are
available. The result must be a positive integer in Stage 0's expression
shape interval and fit the target and host extent/storage limits. A canonical
array identity is published only after initializer/storage validation; later
indexing uses that identity. Failed function checks clear late types along
with constant values before rewinding interned keys. No dynamic allocation,
runtime-sized arrays or independent constant interpreter is introduced.

Global declarations, aliases, record fields, signature bounds, persistent
local storage, and expression-dependent multidimensional/pointer-array syntax
are not extended by this patch. Unsupported constant operations still defer.
Unit tests cover both target widths; the flow tests also check late-type
rollback after an invalid index. The standalone checker smoke test exercises
successful and invalid local bounds. Native verification is required.

### Part 55 — early file-scope array bounds

Scalar value rules and constant arithmetic now live in `scalar_values.ult` and
`constant_scalar.ult`, shared by the early resolver and the later semantic
constant evaluator. The resolver handles integer expressions and preceding
primitive-typed or inferred scalar constants in file-scope array types, including
aliases, fields, signatures and globals. Include expansion order is respected.
An expression budget of 4096 visits and depth limit of 128 bound the early
walk; forward references, mutable dependencies and invalid extents fail.
Function-local array expressions remain owned by the lexical binder and
statement checker. Layout-dependent expressions, alias-typed constant
initializers, casts and destination-context arithmetic remain deferred during
early resolution. Aggregate global initialization is still not certified.

### Part 56: positional static storage initializers

The global pass now certifies mutable owned arrays and structs with positional
initializers, scalar integer/boolean leaves and literal null pointer leaves.
Single-dimensional scalar broadcasts are checked once, without allocating or
expanding storage. Global value dependencies retain declaration order and
scalar arithmetic rules. Owned storage uses the same view containment check
as local storage and verifies the target layout. Ready mutable aggregate
entries carry a type identity, not a scalar constant value; initializer ASTs
remain available for eventual lowering. Aggregate constants, designators,
unions, floating-point leaves, relocations and aggregate copies remain deferred.
The global transaction still owns all failed type/arena rollback. Unit fixtures
exercise both target widths, including valid access after initialization and
invalid extent, narrowing, mutable dependencies and arithmetic traps.

### Part 57: function-local static storage

The positional static initializer checker is shared by globals and local
`persist` / `thread_local` declarations. Function-local validation uses the
existing lexical bindings and previously checked scalar constants, rather
than file-scope name lookup. The static destination must have an owned,
resolved layout; expression-dependent direct array bounds are allowed after
local constants have been evaluated. Only proven integer, boolean and null
pointer leaves are certified. Explicit scalar `@comptime` expressions reuse
the bounded evaluator. Ordinary runtime arithmetic is not automatically
certified as a static initializer. Static declarations remain mutable;
constant metadata is not published for them. Successful late array types
are retained until the enclosing function check ends; failure rolls them
back with other temporary type identities.

Designated initializers, floating-point constants, pointer relocations,
aggregate copies, nonliteral alignment and general compile-time execution
remain deferred. The original AST storage modifier is retained for future
backend work; this patch does not emit global or TLS storage. Unit fixtures
cover both target widths and the statement test now accepts literal scalar
persistent/TLS initializers. Native validation remains required.

### Part 58: constant storage alignment

Local and file-scope storage alignment now share the bounded scalar constant
evaluator. Local lookup uses lexical bindings; file-scope lookup enforces
constant dependency order. The result must be an integer, positive, a power
of two, and at most 536870912 bytes. The requested alignment (not the
effective ABI alignment) is retained in local and global declaration
metadata; zero denotes no explicit request. Failed function checks clear
local alignment metadata along with late types and constants. Unsupported
expressions defer; they do not certify storage. Record and field alignment
remain literal-only as in Stage 0. This is semantic validation, not storage
lowering. Both target widths have regression coverage.


### Part 59: retained compilation unit ownership

`BootUnitState` is a caller-owned handle initialized with
`boot_unit_state_init(&state)`. `boot_unit_open(arena, path, length, &limits,
&state, &report)` runs the same semantic pipeline as `boot_unit_check`.
Only `BOOT_UNIT_OK` retains the source graph (including source bytes,
tokens and ASTs), declarations, canonical types, signatures, physical
layouts, overload groups and global values. Partial or failed analysis
rewinds the arena and clears the handle; the diagnostic path remains owned
by the report. An already open handle cannot be opened again.

`boot_unit_access(&state, file, &access)` borrows the declaration-level
context, with file zero for file-independent work or a one-based file ID.
The handle and its arena must remain alive and must not be copied, reset,
rewound or disposed while borrowed. `boot_unit_close(&state)` releases its
arena range only when it is the topmost allocation range; finish or rewind
newer temporary allocations first. Close clears the handle, allowing reuse.
The original `boot_unit_check` remains a disposable wrapper, preserving its
reporting and arena restoration contract. No backend code is emitted yet.

Function checks still rewind their local bindings and local-only type IDs.
The next backend-facing step is to make a single checked function's metadata
available within a bounded scratch lifetime, including any expression data
required by lowering. Tests exercise retained metadata, context borrowing,
reopen refusal, close ordering, rollback, diagnostic survival and reuse in
both target models. Native validation remains required.


### Part 60: retained per-function semantic session

Initialize a caller-owned `BootFunctionState` with
`boot_function_state_init(&session)`. After a successful `boot_unit_open`,
call `boot_function_open(&unit, &limits, occurrence, &session, &report)`
with the one-based signature occurrence of a definition. A successful session
retains the bindings, local symbol IDs, checked constants, late array types,
explicit storage alignment and file-specific `BootExprAccess`. Use the
existing expression query routines with those tables; this does not yet
retain a per-expression typed IR or resolved call map. The unit checker uses
the same body transaction and closes it immediately.

Only one session may be live on the topmost unit. The session and unit are
noncopyable and must remain at stable addresses. Do not reset, move, rewind
or dispose them while borrowed. Rewind any newer backend scratch to
`session.end` before `boot_function_close(&session)`. Close removes local-only
canonical type IDs (including those appended by expression queries), restores
the arena mark and clears the session. Failed opens preserve the unit and any
other live session. Do not retain local IDs or pointers after close. Scratch
limits may be reduced for capacity testing; the unit owns the target model.
The unit regression test exercises both target widths, failed binding,
prototype refusal, constant/array/alignment retention, nested-open refusal,
close ordering, sequential function reuse and full rollback. Native execution
remains required. No code is emitted yet.


### Part 61: retained runtime expression observations

`boot_function_open` now also allocates an arena-owned, zero-initialized
`BootTypedExpressions` table indexed by one-based AST IDs. Use
`boot_function_expression(&session, id)` to borrow an observed entry until
close. A null result means no runtime expression observation, not that the
node is invalid. The disposable unit check allocates no expression table.
The table is built as part of the function transaction and capture is turned
off before publishing the session. Treat returned entries as read-only.

- `inferred` gates `value` (natural type and literal properties) and
  `place_status` (the existing writable-place predicate, not a general
  addressability classification).
- `checked_type` is the outer accepted destination; `context_type` is the
  innermost contextual destination, e.g. the scalar for an array broadcast.
  Context-only arithmetic or null/callback expressions need not have a
  natural inferred value. Inferred-only operands may have neither context.
- `called` gates `call`, including direct/indirect signature occurrence,
  result and nodiscard. Occurrence zero identifies the print builtin.
  Ranking records the winning argument destination without a second full
  traversal. Speculative probes never publish their rewound type IDs.

This is semantic observation metadata, not a complete typed lowering IR.
Compile-time-only syntax, some borrowed operands, function reference targets,
physical field IDs, and implicit operand conversions for ordinary binary
operators are not fully represented. Do not interpret missing metadata as
permission to emit code. The existing unit regression now verifies runtime
observations, array broadcast context, writable indices, calls, contextual
arithmetic, capacity failure rollback, and isolation between sessions.
Native execution remains required. No LLVM instructions are emitted yet.

## Part 62: direct LLVM backend boundary

`llvm_c.hult` declares the initial LLVM C ABI directly in Ultima; no C lowering
shim is introduced. `llvm_backend.ult` owns one context, module and builder,
releasing them in reverse order. Initialize the owner before first open, do not
copy it, and treat types, values and blocks as borrowed. LLVM owns its internal
allocations and diagnostic/IR strings; the latter are explicitly released via
`boot_llvm_message_close`. The bootstrap's own compiler data stays arena-owned.
The aliases describe opaque handles but do not enforce distinct pointer types.

Verification uses LLVM's return-status action rather than aborting the process.
A failed module is not serialized by `boot_llvm_verified_ir`. The smoke test
creates an integer function with a parameter, rejects an unterminated block,
repairs it, checks the generated addition and return IR, and repeats the test in
a fresh context using the same owner. It uses the same LLVM-C CMake target as
Stage 0 (import library and runtime DLL on Windows).

```powershell
cmake --build build-release-tests --target Ultima
ctest --test-dir build-release-tests -R '^bootstrap_llvm_backend$' --output-on-failure
```

This boundary is not yet connected to `BootUnitState` or `BootFunctionState`.
The smoke function is constructed manually, not lowered from an Ultima AST.
Target triples, data layouts, ABI lowering, object emission and linking are
future milestones. LLVM can still abort on invalid API preconditions or OOM;
the return-status verifier is not a general LLVM failure-recovery mechanism.


## Part 63: canonical LLVM types and signatures

`llvm_types.ult` translates checked semantic type IDs to borrowed LLVM type
handles. Signed and unsigned integers have the same LLVM representation;
booleans use i1, characters use i8, and masks use byte vectors as in Stage 0.
Pointers, strings and callbacks use opaque pointers. Fixed arrays (including
nested arrays), SIMD vectors and resolved enum/distinct representations are
supported. `usize` and `isize` already resolve to target-width primitive IDs.
The lowering walks the live semantic table instead of caching IDs that may
be recycled by a subsequent function session. Unsupported or invalid types
return null. The recursion is bounded by the existing resolution depth limit.

`boot_llvm_signature` accepts a checked signature occurrence and caller-owned
parameter scratch storage. Borrowed arrays become pointers; array return
values remain arrays. It does not mutate the semantic tables or allocate
compiler-owned memory. Scratch contents are unspecified after failure.
The test constructs semantic tables for both widths, checks LLVM type identity
and signature construction, rejects invalid inputs, and verifies a module with
function declarations. The CMake test is registered on the existing VM-host
platforms and links both the file/VM host and LLVM-C.

```powershell
cmake --build build-release-tests --target Ultima ultima_bootstrap_file_host
ctest --test-dir build-release-tests -R '^bootstrap_llvm_(backend|types)$' --output-on-failure
```

Records, unions, view descriptors and target data-layout verification remain
future work. A valid IR signature is not a promise of full platform C ABI
compatibility. No source function body or executable is emitted by this part.

## Part 64: target data and verified record layouts

`boot_llvm_set_layout` installs a trusted LLVM data-layout string once per
backend; target data is released with the backend. The string is a trusted
configuration input (LLVM may abort on malformed input). A target-machine
constructor will supply the real target layout in a later part.

`boot_llvm_records_init` borrows one immutable unit's resolution and physical
layout tables, a caller-owned cache of at least `layouts.type_count` handles,
and bounded scratch storage. All must outlive the state; discard the state
before releasing the unit or closing/reopening the backend. Initialize exactly
one record state for a unit/context. The cache contains only successfully
verified stable nominal structs. Recursion reserves up to `2 * field_count + 1`
handles per active record; it rewinds scratch on success and failure. LLVM
owns identified types, including discarded candidates, until context disposal.

`boot_llvm_layout_type` supports nested structs, pointers to records and arrays
of records, checking stable object types against the physical size/alignment
model. `boot_llvm_layout_signature` is the corresponding signature API. Use
separate parameter scratch from record scratch. `boot_llvm_field_index` maps
source field ordinals to LLVM indexes; it skips zero-size alignment anchors.
Every accepted record has matching allocation size, ABI alignment, and source
field offsets. Redundant explicit alignment does not require an anchor in
this backend; consumers must use the mapping rather than assume Stage 0 IR
field numbers. Unsupported unions and view descriptors still return null.
No C ABI aggregate classification or machine-specific object emission is
implemented. Transient function types are not cached, and only their stable
components have physical layout metadata available for verification.

The new test exercises synthetic interleaved physical tables with 32- and
64-bit data layouts, natural/nested records, over-alignment, nominal identity,
self-referential pointers, arrays, invalid field offsets, capacity exhaustion,
field indexes and record signatures. These are modeled data layouts, not
native-platform ABI tests.

```powershell
cmake --build build-release-tests --target Ultima ultima_bootstrap_file_host
ctest --test-dir build-release-tests -R '^bootstrap_llvm_(backend|types|records)$' --output-on-failure
```

This part also corrects the Part 62/63 smoke fixtures to use direct pointer
arrays with explicit element addresses, rather than unsupported array suffixes
on pointer aliases, and renames a local that collided with the `mask` keyword.

## Part 65: canonical LLVM function registry

`llvm_functions.ult` registers every canonical file-scope function before
lowering any body. Call `boot_llvm_functions_init` on an unused registry,
then `boot_llvm_functions_build` with a retained unit, its matching LLVM
record state, one caller-owned slot per declaration occurrence, separate
parameter-type scratch, and a NUL-terminated name scratch buffer. No arena
allocation is performed by the registry. All borrowed storage must outlive
it. Callback type declarations have no LLVM function symbol.

`boot_llvm_function_get` maps either a prototype or its definition to the
same canonical slot. Direct calls use the resolved occurrence from typed
expression metadata. Plain functions retain their source spelling;
overloads use `$overload$<name>$<canonical occurrence>` and are private to
the unit. This deterministic private naming is not the Stage 0 overload
ordinal scheme or a public linkage ABI. Existing global/function names are
rejected rather than letting LLVM silently rename a declaration. A failed
build deletes only the function declarations created by that attempt; LLVM
context-owned types and valid record-cache entries may remain.

Definitions are initially registered with external linkage so a declaration-
only module is valid LLVM IR. After emitting a complete body, call
`boot_llvm_function_finish` to apply internal linkage where appropriate and
mark the definition finished. `boot_llvm_functions_complete` and LLVM module
verification must both succeed before a future compiler driver emits output.
Finishing is a caller contract, not an instruction-level verification pass.
Do not mutate the underlying module or reopen either owner while the registry
is in use. CPU-specialized and naked functions are rejected; optimization
attributes and actual AST-to-instruction lowering are not yet implemented.

The regression opens an actual Ultima source unit in both modeled widths,
checks prototype merging, distinct overload handles, external and main names,
private linkage, caller-capacity errors, collision rollback, and completion
using manually constructed trivial bodies. It does not execute the emitted
functions or validate the native platform ABI.

```powershell
cmake --preset release-tests
cmake --build build-release-tests --target Ultima ultima_bootstrap_file_host
ctest --test-dir build-release-tests -R '^bootstrap_llvm_functions$' --output-on-failure
```

## Part 66: first source-to-LLVM scalar bodies

`llvm_scalar.ult` introduces `boot_llvm_scalar_body`. It borrows a populated
function registry, opens a retained semantic session for the canonical
function, emits one entry block from its actual AST and typed expressions,
verifies the function, closes the session and marks the registry slot complete.
A failed attempt clears the builder insertion point and deletes only its new
block. The driver must still require `boot_llvm_functions_complete` and module
verification before serialization. No compiler-owned heap storage is added.

The initial subset is an explicit single return (or empty void body), integer
and boolean literals, grouped expressions, scalar parameter reads by lexical
binding, safe integer widening, and destination-checked integer addition,
subtraction and multiplication. Negative integer literals are supported;
nonliteral negation, division/remainder, calls, local storage, branching,
comparisons, floating-point operations, and other bodies remain unsupported.
Division/remainder deliberately wait for the checked-arithmetic control-flow
path used by Stage 0; emitting unchecked LLVM division would not preserve its
runtime diagnostics. No target machine, object writer or compiler CLI exists
in this part. The function verifier is not a substitute for behavioral tests.

The regression compiles the scalar fixture into verified IR in both modeled
target widths, checks representative instructions and exact constant returns,
and confirms that calls and division are rejected without leaving partial
blocks or leaked semantic sessions. It does not execute the generated IR.

```powershell
cmake --preset release-tests
cmake --build build-release-tests --target Ultima ultima_bootstrap_file_host
ctest --test-dir build-release-tests -R '^bootstrap_llvm_scalar$' --output-on-failure
```

## Part 68: scalar local storage and straight-line statements

The scalar body emitter now uses LLVM stack slots for scalar value parameters
and initialized integer/boolean locals, indexed by retained lexical binding
IDs. A temporary slot table is allocated in the compilation arena after the
semantic session opens, then rewound before closing it. Constants proven by
the frontend are emitted as immediate values, not allocated as mutable slots.

Supported statements include plain assignments, integer `+=`, `-=`, `*=`,
postfix increment/decrement, nested straight-line blocks and explicit returns
(or implicit void return). Loads use explicit LLVM value types with opaque
pointers. This remains a single-block emitter: control flow, unreachable
statements, explicit uninitialized storage, storage prefixes, aggregates,
non-scalar parameters and checked division/remainder are not lowered. Slot
allocation failure occurs before LLVM body creation. Unsupported statements
roll back the entire entry block. LLVM owns its own allocation internals.

The existing `bootstrap_llvm_scalar` test checks both modeled widths, verifies
IR, exercises lexical shadowing, parameters, constants and mutable locals,
and checks rollback of unsupported bodies and a deliberately exhausted slot
arena. It does not execute the emitted program.

## Part 69: integer predicates, unary operations and bitwise lowering

The single-block emitter now lowers signed/unsigned integer comparisons,
boolean equality/inequality and logical negation, signed unary negation,
integer AND/OR/XOR/complement, and bitwise compound assignments. Inferred
operands use captured semantic values and the frontend's common-type and
conversion rules. Bitwise operations occur at their natural width before
widening; destination-driven arithmetic keeps its destination width. Integer
constants are masked to their LLVM width for LLVM 23 compatibility.

Shifts with statically proven nonnegative literal counts below the operand
width use SHL, ASHR or LSHR. Dynamic shifts, division/remainder, short-circuit
logical operators and control-flow statements still require a multi-block
emitter and are rejected transactionally. No eager AND/OR replaces a logical
short-circuit operation. The existing scalar fixture checks emitted predicates,
bitwise operations, narrow negative constants and rollback on deferred forms
for both modeled pointer widths. It does not execute the resulting module.


## Part 70: multi-block conditional statements

The scalar emitter now lowers `if`, `if/else`, nested conditionals and
`else if` using real LLVM basic blocks. Conditions use retained boolean
expression metadata. A branch child is lowered as exactly one AST statement;
its sibling is not accidentally emitted as part of that branch. A continuation
receives only live fallthrough edges, and an if with two terminating arms has
no synthetic join. Void functions can still receive an implicit return on a
live exit. Unreachable source statements remain explicitly unsupported.

Rollback clears the builder, detaches cross-block SSA uses of the failed
function's instructions, erases all its instructions (including branch
references) and only then deletes its blocks. The original function handle,
other declarations and finished bodies remain intact. No extra compiler-owned
arena allocation is required. Local allocas may still occur inside branches;
loop lowering will need an entry-block storage policy. Short-circuit logical
expressions, loops, break/continue, checked division and calls remain deferred.

The existing scalar regression now verifies block counts, conditional and
unconditional branch IR, one-sided and two-sided returns, nested conditions,
branch-local storage, and repeated rollback after cross-block instructions
have been emitted. It runs under both modeled pointer widths. It still does
not execute the generated program.

## Part 71: scalar loops and entry-block stack storage

The emitter supports scalar `while`, `do/while`, and ordinary C-style `for`
loops, including omitted for clauses and nested break/continue. Continue
branches to the condition for while/do loops and the update for for loops.
A loop-local allocation is inserted in the entry block once per invocation;
its initialization remains at the declaration site on each iteration. The
existing whole-body transaction handles cyclic branches on failure. Loops
keep a conservative continuation, including loops with no live exit. Array
iteration, labels, hints, defer, short-circuit expressions and unreachable
source statements remain deferred. The scalar fixture checks entry-only
allocas, loop control flow and repeated cyclic rollback for both modeled
pointer widths. Native execution of the emitted fixture is not yet integrated.

## Part 72: short-circuit expressions and guarded integer operations

Scalar `&&` and `||` branch around the right operand and merge the two live
values using an LLVM PHI node. Nested guards and logical expressions use the
actual predecessor blocks. Signed and unsigned integer division/remainder
check zero and signed MIN/-1 before emitting the operation. Dynamic shifts
validate the full sign/zero-extended 64-bit count before narrowing, matching
Stage 0. Compound division, remainder and shift assignments share the same
guards. Failure calls `rt_arithmetic_error` with Stage 0 reason codes 1, 2
or 4 and ends in unreachable. The runtime library must be linked by the
future driver; no new compiler-owned allocation is needed. Rollback removes
a runtime declaration created by the failed body, but preserves declarations
used by previously completed functions. The regression fixture checks IR,
entry-only allocations and rollback including PHI nodes and runtime guards.
The native execution of the source lowering itself remains unverified.

## Part 73: direct scalar calls

The scalar emitter consumes the retained canonical call occurrence rather
than performing overload resolution again. It uses the registered LLVM
signature, evaluates arguments in source order and emits `LLVMBuildCall2`.
Nested calls use nested arena marks for argument vectors. Zero-argument calls
need no vector. Scalar returns can widen in destination context. Void and
non-nodiscard scalar calls are supported as statements. Recursion and forward
references use the pre-registered declarations; external scalar symbols keep
their names. Indirect calls, borrowed arrays, aggregate and pointer arguments,
entry-point calls and builtin print remain unsupported. Failed bodies remove
all emitted call instructions, preserving the target declarations. The test
fixture now uses unsupported casts to exercise rollback after direct calls.


## Part 74: explicit integer conversions and type-layout constants

Explicit integer casts lower the operand using its retained natural type.
Narrowing uses truncation; widening sign-extends or zero-extends according to
source signedness, even if the destination changes signedness. Equal-width
integer bitcasts and conversions preserve the LLVM bits. Ordinary implicit
conversion rules still apply to the resulting typed value. Floating-point,
nominal and pointer conversions remain unsupported in the scalar emitter.

Type-operand `size()` and `alignment()` share the constant evaluator's layout
calculation. Retained expression metadata carries their typed u64 results on
both target widths. The backend consumes those bits without re-resolving type
syntax. Value-operand queries and runtime `offset()` remain deferred. The
scalar fixtures check truncation, extension, equal-width reinterpretation,
constant narrowing and layout constants including pointer size. Rollback
fixtures use unsupported floating-point conversions instead of integer casts.

## Part 75: raw pointer values and indirect scalar storage

The scalar body emitter now accepts raw pointer parameters, returns, local
slots and direct call arguments. A null literal is lowered in its contextual
pointer type. Explicit pointer-to-pointer casts preserve the opaque LLVM value;
pointer-to-integer and integer-to-pointer casts follow the semantic cast rules.
Pointer equality and ordering use unsigned LLVM pointer comparisons.

A place helper consumes retained mutable-place metadata and computes the
address of local variables or explicit dereference chains. Address-of, loads,
assignments and scalar read-modify-write operations share this helper, so a
compound store uses the same address for its load and store. Local stack slots
remain in the entry block. This does not introduce a null dereference check:
raw pointer validity remains the caller's responsibility, as in Stage 0.

Pointer arithmetic, pointer increments, pointer differences, array indexing,
aggregate places, global addresses and indirect function calls remain deferred.
The regression suite checks both modeled target widths, pointer IR, and
transactional rollback when unsupported pointer arithmetic follows a store.

## Part 76: raw pointer offsets and distances

The body emitter lowers pointer plus/minus integer, pointer difference,
compound pointer updates and scalar indexing through a raw pointer place.
Offsets use i64 sign or zero extension as in Stage 0; LLVM GEP applies the
target index width and element allocation stride without an inbounds promise.
Pointer differences divide an unsigned native-width byte magnitude by the
ABI element size before applying the sign and widening the result. Unsupported
zero or unrepresentable strides fail rather than emit division by zero.

Raw pointers remain unchecked. Fixed/borrowed arrays, aggregate places,
indexing through non-place pointer expressions and indirect calls remain
deferred. The tests cover both target models and rollback after a pointer
update followed by an unsupported floating-point conversion.

## Part 77: fixed-array storage and checked indexing

The body emitter now handles local fixed arrays with supported integer,
boolean or raw pointer leaves, including multidimensional and constant-bound
local arrays. Storage is allocated once in the entry block; positional lists,
scalar fills, explicit uninitialized arrays and overlap-safe exact array copies
are lowered at the source location. Scalar broadcasts evaluate once and fill
with a bounded PHI loop rather than expanding the IR with the array size.
Positional list assignments use a temporary before replacing the destination.
Each fixed-array dimension is checked with a full i64 unsigned comparison,
then addressed with typed GEP. Negative signed indices are sign-extended and
therefore fail the unsigned bounds check. Raw pointers remain unchecked.

Generated programs must link rt_bounds_error from the existing runtime.
Failed functions discard newly introduced bounds and memmove declarations
along with the body. Borrowed arrays, array-valued function calls/returns,
record leaves, designated initializers, and storage modifiers remain deferred.
The fixture checks both target models, dynamic indexing, nested indexing,
local constant bounds, array copying, entry allocations and rollback.

## Part 78: borrowed array parameters and array-valued returns

Fixed and unsized borrowed scalar arrays now bind the incoming data address
directly rather than allocating a local pointer slot. Fixed borrows retain
the callee's declared bound, even when the caller supplies a larger array.
Unsized borrows do not invent a bound and can accept raw pointer places.
Forwarding an unsized borrow uses its lexical binding, since the semantic
checker deliberately gives it no ordinary array value type. Fixed array
arguments, including row places, pass addresses without copying.

Internal supported fixed-array results use LLVM array values. Calls can
initialize or replace exact-shape array storage, and returning a local or
borrowed array produces an independent value. Return storage is allocated
in the entry block. The existing checked access and rollback mechanisms
remain in use. No new LLVM API is required.

The scalar backend fixture includes borrowed mutation, forwarding, raw
pointer arguments, row arguments, array return/copy and failure after a
checked borrow. Overloaded borrowed-array calls remain a frontend limitation;
record elements, multidimensional parameter shapes, non-place borrow
arguments, and platform-specific external aggregate return ABI are deferred.

## Part 79: record storage and member operations

Verified structure layouts now participate in the same addressable storage
and aggregate initialization/copy path as fixed arrays. Positional lists
initialize nested records and arrays recursively; exact record copies use
`llvm.memmove` and explicitly uninitialized record locals have no initial
store. Dot and arrow field access reuse semantic field lookup, with the
source ordinal translated through `boot_llvm_field_index` before emitting
an LLVM GEP. This matters for over-aligned fields, whose synthetic LLVM
alignment anchors do not represent source members.

Fixed and unsized borrowed arrays of supported record elements use the
existing borrow rules. Same-module record value parameters are copied to
local storage; record returns and calls use the verified LLVM record type.
Calls across an external aggregate ABI are rejected, not guessed. Union
storage, designated initializers, scalar-to-record array broadcasts,
non-place member bases, floating-point field arithmetic, and explicit
local storage modifiers remain deferred. The scalar fixture exercises
nested/over-aligned records, pointer access, arrays of records, record
copies, borrows and by-value calls; the failure fixture tests rollback
following record copying and mutation.

### Part 80: module-local global storage

Build the function registry first, then call `boot_llvm_globals_build` with
caller-owned value slots sized to the unit's global symbol count (not its
function occurrence count). Slots must not alias other registry or scratch
storage and must outlive lowering. Build globals before opening any function
session. Scalar constants are immediate values; ordinary mutable global
storage uses module-local LLVM globals. The backend consumes certified scalar
bits and positional static array/record initializers, including alignment
anchors, scalar broadcasts and null pointers. Zero broadcasts use LLVM null
aggregates without per-element scratch. Scratch is rewound after each global;
failed registration deletes only globals created by the attempt. The module
completion check now requires all mutable global symbols to have storage.
TLS, local persistent storage, relocatable initializers, floating-point
initializers and designated static initializers are not implemented here.
`bootstrap_llvm_globals` covers both pointer-width models, collision rollback,
TLS refusal, global reads/writes, aggregate initializers and shadowing.

### Part 81: text values and print runtime calls

Function-local `str` and `char` values, parameters, returns and assignments
use the existing scalar storage path. Character equality and inequality
use byte comparison. The shared quoted-token decoder matches Stage 0's
escape set, forbids embedded string NUL bytes and requires one ASCII byte
for character literals. The backend copies decoded string bytes into a
private immutable LLVM global, including its terminating NUL. The temporary
decoding buffer is rewound immediately; each literal remains valid for the
module lifetime. Failed body transactions remove only newly appended
literal globals and newly created runtime print declarations.

Statement-only `print` calls use the existing `rt_print_i32`, `rt_print_i64`,
`rt_print_u64`, `rt_print_bool`, `rt_print_char` and `rt_print_str` C ABI.
Unsigned 32-bit values widen to signed 64-bit, and narrow signed values
sign extend to i32; boolean and character arguments zero extend to i32.
Source declarations may not impersonate these runtime handlers. The
linker must include the existing runtime. Floating-point printing, static
text initializers, text/character compile-time constants, and string
comparison remain outside this lowering subset. Regression fixtures cover
text storage, calls, escapes, all six runtime signatures, malformed quoted
tokens and failed-body rollback for both semantic pointer-width models.

### Part 82: whole-unit source-to-IR driver

`boot_compile_ir` is the first whole-unit compilation entry point. It borrows
one arena exclusively, reserves registry/cache/scratch tables before opening
the semantic unit, registers canonical functions and globals, lowers each
canonical definition once, checks completion, verifies the module and returns
LLVM-owned textual IR. It releases the LLVM context and restores the arena
mark before returning. Output and verifier-message slots must be distinct and
initially null; release either returned string with `boot_llvm_message_close`.
No partial module is exposed on failure. The report identifies the failing
pipeline stage, detail, declaration or global identity, node and source
location where available. Limits are fixed; the two supported layout models
are little-endian 32/64-bit pointers with 8-byte wide scalar alignment.
These are test models, not native target-machine discovery.

Build the experimental standalone driver with Stage 0:

```powershell
cmake --build build-release-tests --target ultima_bootstrap_ir
$env:ULTIMA_BOOTSTRAP_SOURCE = (Resolve-Path tests/bootstrap_compile_fixtures/good.ult).Path
.\build-release-tests\bootstrap-ir\UltimaBootstrapIR.exe
Remove-Item Env:ULTIMA_BOOTSTRAP_SOURCE
```

Stdout contains verified IR only; errors go to stderr. Exit 0 indicates IR
was written successfully, 1 a partial frontend check, 2 a compilation failure,
3 missing input, 4 an arena failure, and 5 an output I/O failure. A failed
stdout write can leave a truncated stream; consumers must check the exit code.
On Windows PowerShell versions that transcode redirected stdout, use a native
byte-preserving redirection mechanism before handing the file to LLVM tools.
No target triple, object emission, linker or self-compilation is implied.
The C host supplies environment/file/stdio transport, not compiler logic.

```powershell
cmake --build build-release-tests --target Ultima ultima_bootstrap_file_host
ctest --test-dir build-release-tests -R '^bootstrap_compile_(ir|driver)$' --output-on-failure
```

The API test covers both layout models, preserved preexisting arena storage,
occupied/aliased output slots, failed frontend/global/body stages, exhausted
backend capacity and deterministic recompilation. The executable test builds
and invokes the Ultima-authored driver, checks expected IR and stderr-only
failures, and saves `verified.ll` only after all assertions succeed. Native
execution of the emitted user program is a separate upcoming milestone.

### Part 83: native object emission

`boot_compile_object` shares the full Part 82 frontend and lowering pipeline.
It discovers the native LLVM target triple, creates a generic native target
machine, sets its actual data layout and rejects incompatible semantic pointer
width, endianness and wide scalar alignment. Record ABI checks remain active.
Unix objects use PIC; Windows uses the default relocation model, as Stage 0
does. LLVM verifies the module before emitting an LLVM-owned memory buffer;
`boot_llvm_object_close` releases the buffer after module and arena teardown.
The C host has only an inline LLVM native-initialization bridge and bounded
file transport. Native initialization/compilation is serial. Cross-compilation
and general external aggregate ABI lowering remain unsupported.

Set `ULTIMA_BOOTSTRAP_OBJECT` to a new output path to select native object
mode. With the variable absent the driver still emits modeled textual IR.
Objects are fully emitted before the output path is opened; an existing file
is never truncated. A failed write attempts to remove the incomplete output.
The same `ultima_bootstrap_ir` CMake target builds both modes.

```powershell
cmake --build build-release-tests --target ultima_bootstrap_ir
$env:ULTIMA_BOOTSTRAP_SOURCE = (Resolve-Path tests/bootstrap_compile_fixtures/good.ult).Path
$env:ULTIMA_BOOTSTRAP_OBJECT = Join-Path (Get-Location) 'bootstrap-test.obj'
.\build-release-tests\bootstrap-ir\UltimaBootstrapIR.exe
# Only link if the driver succeeds. Use the same clang as the CMake preset.
if ($LASTEXITCODE -eq 0) {
  & C:/LLVM-dev/bin/clang.exe bootstrap-test.obj src/runtime.c -o bootstrap-test.exe
  if ($LASTEXITCODE -eq 0) { .\bootstrap-test.exe }
}
Remove-Item Env:ULTIMA_BOOTSTRAP_SOURCE,Env:ULTIMA_BOOTSTRAP_OBJECT
```

The native regression extends the API ownership tests and standalone driver
regression: mismatched target model, failed output, existing-file refusal,
external linking with the existing runtime, and execution of the emitted
fixture (`bootstrap compiled`, then `12`). The standalone compiler does not
yet invoke a linker itself. This is an implementation milestone, not verified
self-compilation.


### Part 84: integrated native executable linking

The standalone driver now accepts three mutually exclusive output modes:
with neither output variable set it writes verified textual IR; with
`ULTIMA_BOOTSTRAP_OBJECT` it writes a new native object; with
`ULTIMA_BOOTSTRAP_EXECUTABLE` it emits and links a native executable.
Executable mode requires `ULTIMA_BOOTSTRAP_LINKER` (absolute path to a
Clang-compatible C driver) and `ULTIMA_BOOTSTRAP_RUNTIME` (absolute path to
`src/runtime.c`). Set both explicitly; no tool discovery or shell expansion
is performed. Object/IR modes do not require these variables.

```powershell
cmake --build build-release-tests --target ultima_bootstrap_ir
$env:ULTIMA_BOOTSTRAP_SOURCE = (Resolve-Path tests/bootstrap_compile_fixtures/good.ult).Path
$env:ULTIMA_BOOTSTRAP_EXECUTABLE = Join-Path (Get-Location) 'bootstrap-test.exe'
$env:ULTIMA_BOOTSTRAP_LINKER = 'C:/LLVM-dev/bin/clang.exe'
$env:ULTIMA_BOOTSTRAP_RUNTIME = (Resolve-Path src/runtime.c).Path
.\build-release-tests\bootstrap-ir\UltimaBootstrapIR.exe
if ($LASTEXITCODE -eq 0) { .\bootstrap-test.exe }
Remove-Item Env:ULTIMA_BOOTSTRAP_SOURCE,Env:ULTIMA_BOOTSTRAP_EXECUTABLE,Env:ULTIMA_BOOTSTRAP_LINKER,Env:ULTIMA_BOOTSTRAP_RUNTIME
```

Use a new executable path; existing output is never replaced. The OS bridge
creates a unique staging directory alongside the destination, writes the
object exclusively, runs the tool synchronously with explicit arguments,
and publishes only after successful linking (POSIX hard link or Windows
non-replacing move). Ordinary failure paths attempt to remove staging files;
cleanup failures warn on stderr. A killed process may leave its staging
folder behind. The destination's parent must already exist and POSIX output
filesystems must support hard links. The linker and destination directory
are assumed trusted. The tool inherits stdout/stderr. No program is run by
the compiler. The native C bridge handles process and filesystem operations;
semantic analysis, LLVM lowering and object generation remain in Ultima.

Exit 6 denotes link/publication failure (`stage=13`): detail -1 staging,
-2 object write, -3 process launch/wait, -4 nonzero linker exit, -5 publication,
-6 missing or structurally invalid staged executable.
Invalid output mode or missing/nonabsolute linker/runtime paths return 3.
Existing codes for IR/object modes are unchanged. The existing
`bootstrap_compile_driver` regression now additionally exercises integrated
linking, output execution, paths with spaces, no-overwrite, missing linker,
failed linking and conflicting output modes. This mode currently links one
object plus the existing runtime source only; self-compilation still requires
additional host/LLVM libraries and language coverage. Windows and macOS
execution require native validation.

### Part 85: self-analysis blocker - pointer-valued places

The compiler source uses pointer-returning helpers extensively, e.g.
`boot_ast_get(ast, id)->parent`. Previously the semantic place classifier
required the base of an arrow, dereference or subscript to be a writable
variable. Reads could pass checking but lowering then rejected them, and
writes failed checking outright. A typed pointer value now denotes writable
pointee storage even if it comes from a call or arithmetic expression.
Array and record value storage still needs an addressable mutable base;
`&pointer_function()` and writes to fields of a temporary record remain
invalid. Raw pointer results can also be passed to unsized borrowed array
parameters. Fixed-size borrows still require known addressable array storage.
The place classification reuses captured base types or a non-retaining
inference probe, rewinding transient type entries before returning.
The existing LLVM address lowering evaluates each pointer base once.

The compilation API regression covers both pointer-width models and failure
rollback. The standalone driver additionally compiles, links and executes
`pointer_places.ult` (expected output 21 and 8: result and number of calls).
These tests require a working Stage 0 LLVM build to run.

The existing `ultima_bootstrap_self_check` checks `bootstrap/check.ult` only.
The new strict gate checks the complete compiler, including LLVM lowering:

```powershell
cmake --build build-release-tests --target ultima_bootstrap_compiler_self_check
```

Neither gate accepts partial analysis. This is a semantic check, not a
self-compilation test. Remaining known work includes actual native execution
of the Ultima-written driver and its regression suite, compiler dependency
linking (host bridge, memory/runtime and LLVM), and a stage 1/2/3 comparison.
Treat further language gaps discovered by the full-source gate as blockers;
do not assume the compiler is self-hosted based on successful Stage 0 parsing.

### Part 86: compiler dependency linking and first Stage 2 gate

The executable mode accepts two optional, absolute file paths as a pair:
`ULTIMA_BOOTSTRAP_HOST_LIBRARY` (the CMake `ultima_bootstrap_file_host`
static archive, containing the file, process, native initialization and
virtual-memory bridges) and `ULTIMA_BOOTSTRAP_LLVM_LIBRARY` (the LLVM-C
import library on Windows, shared library on Unix). Either leave both
variables unset for ordinary programs, or set both to nonempty absolute
paths. Empty, relative, or half-configured pairs are configuration errors.
IR and object-only modes ignore these variables. The driver passes explicit
paths to the bridge, which links the object, existing runtime source,
host archive and LLVM in dependency order. No shell or arbitrary linker
options are accepted. On Unix the LLVM library directory is included in
runtime search paths; on Windows the matching LLVM DLL must be beside the
executable or on PATH. The Stage 2 build target stages the DLL automatically.
Existing executable overwrite protection and cleanup are unchanged.

```powershell
cmake --preset release-tests
cmake --build build-release-tests --target ultima_bootstrap_stage2
```

This opt-in target builds Stage 1 with Stage 0, then asks Stage 1 alone to
compile `bootstrap/compile.ult` into
`build-release-tests/bootstrap-stage2/UltimaBootstrapStage2.exe` (no `.exe`
on Unix). It fails on a compiler error or missing output; it does not fall
back to Stage 0. Move or remove a prior Stage 2 executable explicitly before
retrying. A successful build is not yet a verification of Stage 2 execution
or Stage 3 equivalence. The new dependency fixture calls the real VM and
LLVM APIs and checks runtime output, missing library errors and no-overwrite.
The existing VM bridge supports Windows and Linux; macOS still requires a
VM implementation and native testing. Full self-compilation remains a
milestone to verify, not a claim of completed bootstrapping.

### Part 87: Contextual array-to-pointer decay

The compiler itself passes fixed byte buffers to raw-pointer host and LLVM
functions. Contextual checking now permits an addressable one-dimensional
array with the exact pointed-to element type, or an unsized array parameter
with that element type, in a raw-pointer destination. This includes direct
non-overloaded calls, declarations, assignments and returns. The original
array type is retained for physical layout and bounds checking; lowering
uses its existing storage address, not a copy. Selected multidimensional rows
retain the ordinary bounds check. Whole multidimensional arrays, arrays of
pointers, temporary returned arrays, and mismatched element types are rejected.
Overload ranking and explicit array-to-pointer casts remain unchanged.
`bootstrap_compile_driver` exercises successful IR, rejection cases and
native execution. `ultima_bootstrap_stage2` remains the strict self-hosting
gate; this change alone does not establish successful self-compilation.

### Part 88: strict three-stage bootstrap verification

```powershell
cmake --preset release-tests
cmake --build build-release-tests --target ultima_bootstrap_verify
```

The opt-in target first builds Stage 1 with Stage 0 as before. The separate
verification script then asks Stage 1 to build Stage 2 and Stage 2 to build
Stage 3, without invoking Stage 0 again or using the manual Stage 2 output.
Each of the three compilers must emit its own compiler source and the
multi-file `good.ult` fixture as LLVM IR, compile and execute the fixture
with the expected output, and reject `invalid.ult` without an executable.
SHA-256 hashes of complete self IR and fixture IR must match across all
three stages. This tests the same-source IR fixed point, not byte-identical
native executables or the complete Stage 0 language regression suite.

The build writes into a fresh `bootstrap-verify` directory under the build
folder. It retains compiler executables and all IR files on failure for
inspection, and writes `verified.txt` only when every gate passes. Move or
remove that directory explicitly before another attempt. The manual
`ultima_bootstrap_stage2` target remains compatible and independent.
The verification gate is not itself evidence of a successful bootstrap;
actual execution of all three compiler generations is required.

### Part 89: automatic storage and terminated control flow

Scalar and aggregate `uninitialized` locals reserve entry-block storage
without emitting initialization stores. Alignment-only declaration prefixes
reuse the semantic binding's checked alignment, never reducing the native
ABI alignment. `persist` and `thread_local` still require separate lowering
and are rejected on reachable paths. Semantically checked statements after a
terminating edge are not emitted, matching Stage 0; invalid dead source is
still rejected by the frontend. Falling off the end of `i64 main()` emits
its implicit zero return. Other non-void functions retain strict return checks.
The compile-driver test checks IR alignment, dead-code omission and native
execution. Actual full self-compilation remains a separate verification gate.

### Part 90: diagnostic context

Failed semantic checks and lowering now retain the first token of the reported
AST node (up to 64 bytes), its kind and token kind in the caller-owned report.
The standalone tools print this context to stderr after the arena is released;
source bytes are escaped and longer tokens are marked truncated. Existing
exit codes and numeric stage/detail lines are unchanged. Nested lowering
failures preserve the first specific error rather than replacing it during
propagation. The strict self-analysis and bootstrap verification gates are
unchanged; this is diagnostic infrastructure, not proof of self-hosting.

### Part 91: contextual integer negation

Nonliteral signed negation now checks its operand in the destination width,
matching Stage 0's contextual arithmetic rule. Retained function sessions
record the propagated destination for nested arithmetic. Signed literal
negation still checks the negative magnitude directly, including minimum
representable values. Ordinary narrowing of a typed variable is rejected.
The unit test checks both target models; the IR-driver regression also checks
native results at the signed 32-bit boundary. This fixes a known semantic
parity gap; full self-compilation is still an independent verification gate.

### Part 92: read-only aggregate call results

Direct fields and fixed-array elements of aggregate-valued calls can be read
without classifying the result as writable storage. The backend materializes
only the call result in a private entry-block slot; the call and its store
execute at the original expression site. Nested field selection, bounds
checking, and aggregate copies reuse the existing address/layout helpers.
Assignment, address-of and borrowed array arguments still require an actual
mutable place. This addresses a confirmed Stage 0 parity gap, not a verified
first failure of the full bootstrap. Native regression execution is required.

## Part 93: Reclaim unused AST reservations before include descent

The source graph previously retained each file's entire conservative AST
reservation (`2 * tokens + 1` nodes), even after successful parsing.
`boot_ast_trim` now releases the unused tail while the pool is still the newest
arena allocation, before visiting included files. It preserves node addresses,
IDs, token buffers and alignment. The finalized graph has exactly `count` node
slots per file; later graph passes do not append nodes. The original parser
capacity and 64 MiB driver reservation are unchanged. This reduces retained
AST storage, not the temporary peak needed to parse a single file.

The AST and source-graph regressions check top-of-arena ownership, exact
reclamation, stable references, reuse of reclaimed bytes, full/empty pools and
include-graph integrity. This is a capacity improvement, not evidence of a
successful compiler self-analysis or verified self-hosting.

### Part 94: field-offset expression parity

`offset(T, field)` now uses one physical-layout calculation in global and
local constant evaluation and ordinary function-body expressions. It produces a
typed `u64` on both target models. The backend emits the retained byte offset
as an LLVM integer constant, not a runtime address computation. Aliases,
explicit field alignment, missing-field errors and narrowing rejection are
covered by regressions. Value-operand layout queries remain deferred. This
closes a verified source-level compatibility gap; it has not been identified
as the first failure in a native self-compilation run.


### Part 95: record-valued array broadcasts

The array fill loop now accepts a record seed of the exact nominal leaf type.
It materializes the record once in entry-block storage, loads the complete
value before any destination store, and reuses the existing bounded fill loop
for both one-dimensional and multidimensional arrays. This preserves nested
fields, call side effects and aliasing during assignments. Invalid record
identities are still rejected by the semantic checker. Static aggregate
initializers and external aggregate ABI support are unchanged. This closes a
confirmed source-level compatibility gap; native bootstrap verification is
still required.


### Part 96: named value layout queries

Ordinary `size(name)` and `alignment(name)` expressions resolve a bound
local or global value before a type spelling, without reading storage.
Owned arrays retain their full extent; borrowed fixed and unsized array
parameters report pointer layout, matching Stage 0. Late local array types
and shadowed aliases are handled through the lexical binding table. The
existing retained `u64` layout result is consumed directly by LLVM lowering.
The semantic unit tests cover both modeled pointer widths, and the IR driver
adds a native output regression. Arbitrary value expressions, ambiguous
indexed type spellings and value-operand compile-time constants remain
outside this patch. The standalone Stage 0 semantic probe aborted for a
local constant initialized with a value-operand layout query; no claim of
native parity is made for that form. Self-compilation remains unverified.


### Part 97: three-stage regression matrix

`ultima_bootstrap_verify` now compares self IR and nine existing positive
fixture IR files across all three compiler generations. Each generation
links and executes all nine fixtures and checks the exact expected stdout,
exit code and empty stderr. Eight negative fixtures cover semantic errors,
partial analysis and unsupported lowering/global storage; each must fail
in both IR and executable modes without publishing output. The final
`verified.txt` retains the original self and good-fixture hash keys, adds
per-fixture hashes and case counts, and is written only after all checks
pass. This increases verification coverage, not language support. A real
three-stage run is still necessary to establish self-hosting.


### Part 98: fail-fast verification and retained diagnostics

The verifier checks Stage 1's self IR and full fixture matrix before using it
to generate Stage 2, then repeats that process for Stage 2 before generating
Stage 3. IR hashes are compared as soon as each later generation emits them.
No success gate is removed and no previous attempt is reused.

Every started gate appends a `START` line to `progress.txt`; a `PASS` line
appears only after all its checks succeed. The final unmatched `START` identifies
where verification stopped. `logs/` retains subprocess stdout, stderr and
result files for each invocation (IR stdout stays in the corresponding `.ll`
file). Generation subprocess streams also remain in `stage2/` and `stage3/`
when those directories have been reached. The marker `verified.txt` is
published only after the complete matrix passes.

To preserve previous attempts, choose a new absolute directory at configure
time, for example in PowerShell:

```powershell
cmake --preset release-tests "-DULTIMA_BOOTSTRAP_VERIFY_WORK_DIR=$($PWD.Path)/build-release-tests/bootstrap-verify-attempt2"
cmake --build build-release-tests --target ultima_bootstrap_verify
```

The default remains `bootstrap-verify` inside the build directory. Existing
verification directories are refused rather than removed. This is failure
isolation, not resumable verification: every new attempt reruns all required
checks and uses a newly built Stage 1. Native self-hosting remains unverified
until the real compiler passes the full gate.

### Part 99: executable publication stabilization

A zero exit code from the linker is necessary but no longer sufficient. Before
publication, the host bridge requires a nonempty regular staged file (and at
least one executable permission bit on POSIX). Symlinks/reparse points are
rejected. A missing or invalid output reports link detail `-6` and leaves the
requested destination untouched. This is not a binary-format verification.
The existing no-overwrite publication and best-effort staging cleanup remain.

`bootstrap_link_host` is a native C regression using a controlled mock linker;
it does not execute mock output as machine code or require LLVM APIs. It covers
successful publication, no-overwrite, missing/empty output, nonzero exit, and
POSIX non-executable and symlink output. It also checks normal staging cleanup.

### Part 100: reproducible native validation checkpoint

This is a development stopping point, not a claim of self-hosting. Parts
51–99 add the frontend/backend, native linking and strict multi-generation
verification infrastructure. The actual Stage 1 → 2 → 3 run is still required.
Stage 0 remains the recovery compiler; unsupported language features are not
silently accepted. Struct and union definitions require their terminating
semicolon (Part 67).

From the repository root, using the existing Windows LLVM/Ninja toolchain:

```powershell
python tools/bootstrap_checkpoint.py
```

The runner uses CMake 3.21+ and Python 3. It configures a fresh build directory
using `release-tests`, builds Stage 0 and the bootstrap test dependencies, runs
all tests labeled `bootstrap`, checks both the frontend and complete compiler
source semantically, and then runs `ultima_bootstrap_verify`. It clears inherited
`ULTIMA_BOOTSTRAP_*` settings for its subprocesses. For a different configured
LLVM installation use `--llvm-dir`; `--preset` selects an existing configure
preset (the supplied default is Windows-specific). Use `--config` if that preset
uses another configuration. The runner does not install or find missing SDKs.

Each attempt gets its own `build-bootstrap-checkpoints/<UTC timestamp>/`
(or a new directory specified with `--output`). `checkpoint.json` records phase
commands, exit codes and status. Numbered logs retain merged output for each
phase. The runner stops at the first failure. No previous build or verification
output is used. Send the failed phase log and `checkpoint.json` when reporting a
failure. If verification started, include `verification/progress.txt` and the
last started gate's stderr/result files from `verification/logs/`; generation
logs can also be useful. Keep the directory until the failure is understood.

A successful checkpoint requires all six phases to pass and a fresh
`verification/verified.txt` with all 134 expected gates in order and matching
retained IR hashes for the compiler and nine fixtures across all three stages.
This tests the implemented subset, not every Stage 0 feature, native binary
identity, or cross-platform compatibility. A failed checkpoint is not a
successful bootstrap even if independent LLVM probes or Stage 0 parsing pass.

Known outstanding verification and implementation limits include native
execution of the Ultima-written compiler, actual semantic self-analysis,
self-compilation, external aggregate ABI, floating-point lowering, views,
unions, indirect calls, and persistent/thread-local code generation. This list
is not exhaustive. Prefer fixing the first concrete native failure before
expanding the language or replacing Stage 0.

To test the checkpoint wrapper itself without LLVM, run
`python tests/test_bootstrap_checkpoint.py`. These synthetic orchestration
tests do not compile Ultima or count as bootstrap verification.
