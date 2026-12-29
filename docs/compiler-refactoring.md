# Compiler architecture

Ultima's production compiler is written in C. The separate [self-hosting
compiler](../bootstrap/README.md) is written in Ultima. The production compiler
is the language reference and bootstrap seed.

## Source organization

| Directory | Responsibility |
| --- | --- |
| `src/` | Entry point, lexer, shared compiler utilities and runtime |
| `src/frontend/` | Source traversal, declarations, expressions and statements |
| `src/semantic/` | Symbol resolution, type checking, layouts and compile-time evaluation |
| `src/backend/` | LLVM type, expression, storage and statement lowering |
| `src/driver/` | CLI, profiling, dependencies, object cache, linking and build workers |
| `include/` | Shared compiler types and internal interfaces |
| `cmake/` | Explicit source manifests, build rules and test registration |
| `lib/` | Ultima standard library and native memory support |
| `tests/`, `examples/` | Unit, integration and language regressions |
| `editors/vscode/` | Editor integration and tooling |

## Design principles

Use explicit control flow and ownership. Keep parser data alive while semantic
and native lowering borrow it. Scratch arenas are scoped to phases; the driver
owns the LLVM module/context and releases backend resources before their input
storage. Persistent worker requests must reset request-local state. Avoid
implicit heap allocation in compiler-owned storage; LLVM and OS libraries
manage their own allocations.

Keep production and assertion-enabled test objects separate when flags differ.
Preserve evaluation order, type identities, source spans, diagnostic formats,
physical layout, cache compatibility and native ABI when moving code. Keep
source membership explicit and regression names stable. Maintain compatibility
headers where they intentionally forward supported APIs.

## Validation

Use `ultima_check` for the full registered regression gate. Compiler changes
should also be tested against the bootstrap subset, including the three-stage
verification where supported. A frontend-only test cannot establish native
ABI correctness. Run native builds with a compatible LLVM development package
on each supported platform before claiming cross-platform parity.

See [compilation benchmarks](compilation-benchmarks.md) for reproducible
performance measurements and [coding style](coding-style.md) for formatting.
