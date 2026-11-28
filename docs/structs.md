# Structs

Struct tags and aliases are different namespaces. A declaration without an alias
must use `struct S`. An optional alias enables a bare name:

```c
struct Player alias Player {
  i32 health;
  str name;
};
```

## Values

Structs are nominal value types. Copying, passing and returning a struct copies its
fields; mutating the copy does not change the original.

```c
Player heal(Player p) {
  p.health = p.health + 25;
  return p;
}

i64 main() {
  Player original = {75, "Hero"};
  Player updated = heal(original);
  print(original.health); // 75
  print(updated.health);  // 100
  return 0;
}
```

Without an alias, use `struct Player` in variables, parameters and returns.
An alias can differ from the tag (`struct Private alias Public { ... };`);
`struct Private` and `Public` name the *same* type.

Structs initialize with ordered braces (`Player p = {75, "Hero"};`) or another
struct value of the same nominal type (`Player copy = p;`). Whole-struct
assignment is supported (`copy = updated;`). Parameters are passed by value,
and struct-returning functions may be nested in calls.

Struct values cannot be printed directly or used in arithmetic. Field access
uses `variable.field`; field assignment uses `variable.field = expression;`.

## Current limitations

Nested struct fields, array fields, and arrays of structs are not implemented.
Struct equality and ordering, member-access chaining on call results, and
compound field assignments (`p.health += 1`) are not implemented. Arrays still
have their separate fixed-size, local-only semantics.
