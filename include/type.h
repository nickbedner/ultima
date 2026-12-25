#pragma once

#include <stddef.h>
#include "ultima_base.h"

enum TypeKind {
  TYPE_INVALID,
  TYPE_I32,
  TYPE_I64,
  TYPE_BOOL,
  TYPE_VOID,
  TYPE_I8,
  TYPE_I16,
  TYPE_U8,
  TYPE_U16,
  TYPE_U32,
  TYPE_U64,
  TYPE_R32,
  TYPE_R64,
  TYPE_CHAR,
  TYPE_STR,
  TYPE_STRUCT,
  TYPE_VECTOR_BASE = 8192,
  // Keep all nominal IDs positive and representable by a signed 32-bit enum.
  // Enum IDs reserve five low bits for their native integer representation.
  TYPE_DISTINCT_BASE = 0x10000000,
  TYPE_CALLBACK_BASE = 0x20000000,
  TYPE_ENUM_BASE = 0x40000000,
  TYPE_MEMORY_ORDER = TYPE_ENUM_BASE + TYPE_U8,
  TYPE_CPU_FEATURE = TYPE_ENUM_BASE + 32 + TYPE_U8
};

#define TYPE_DISTINCT_CAPACITY ((TYPE_CALLBACK_BASE - TYPE_DISTINCT_BASE) / 32)
#define TYPE_CALLBACK_CAPACITY (TYPE_ENUM_BASE - TYPE_CALLBACK_BASE)
#define TYPE_ENUM_CAPACITY ((INT32_MAX - TYPE_ENUM_BASE) / 32 + 1)
#define TYPE_ENUM_BUILTINS 2

static inline enum TypeKind type_callback(unsigned ordinal) {
  return (enum TypeKind)(TYPE_CALLBACK_BASE + ordinal);
}

static inline enum TypeKind type_enum(unsigned ordinal, enum TypeKind underlying) {
  return (enum TypeKind)(TYPE_ENUM_BASE + ordinal * 32u + underlying);
}

static inline b8 type_is_callback(enum TypeKind type) {
  return type >= TYPE_CALLBACK_BASE && type < TYPE_ENUM_BASE;
}

static inline b8 type_is_enum(enum TypeKind type) {
  return type >= TYPE_ENUM_BASE && (u32)type <= INT32_MAX;
}

// Distinct integer types encode representation separately from nominal identity.
static inline enum TypeKind type_distinct(unsigned ordinal, enum TypeKind underlying) {
  return (enum TypeKind)(TYPE_DISTINCT_BASE + ordinal * 32u + underlying);
}

static inline b8 type_is_distinct(enum TypeKind type) {
  return type >= TYPE_DISTINCT_BASE && type < TYPE_CALLBACK_BASE;
}

static inline b8 type_is_vector(enum TypeKind type) {
  return type >= TYPE_VECTOR_BASE && type < TYPE_DISTINCT_BASE;
}

static inline enum TypeKind type_vector_element(enum TypeKind type) {
  return (enum TypeKind)((type - TYPE_VECTOR_BASE) % 32);
}

static inline unsigned type_vector_lanes(enum TypeKind type) {
  return (unsigned)(type - TYPE_VECTOR_BASE) / 32;
}

// Three lanes are supported for game math; other non-power-of-two widths
// remain outside the language contract. Shared by declarations and intrinsics.
static inline b8 type_valid_vector_lanes(u64 lanes) {
  return lanes >= 2 && lanes <= 64 && (lanes == 3 || !(lanes & (lanes - 1)));
}

static inline enum TypeKind type_vector(enum TypeKind element, unsigned lanes) {
  return (enum TypeKind)(TYPE_VECTOR_BASE + lanes * 32 + element);
}

// Contextual GLSL-style names map to the exact same native SIMD type ID.
// Not keywords: the parser may prefer an explicitly declared nominal type.
static inline enum TypeKind type_game_vector_alias(const char* name, size_t length) {
  enum TypeKind element = TYPE_R32;
  if (length == 5) {
    switch (*name++) {
      case 'd': element = TYPE_R64; break;
      case 'i': element = TYPE_I32; break;
      case 'u': element = TYPE_U32; break;
      default: return TYPE_INVALID;
    }
  } else if (length != 4) return TYPE_INVALID;
  if (name[0] != 'v' || name[1] != 'e' || name[2] != 'c' ||
      name[3] < '2' || name[3] > '4') return TYPE_INVALID;
  return type_vector(element, (unsigned)(name[3] - '0'));
}

static inline b8 type_is_mask(enum TypeKind type) {
  return type_is_vector(type) && type_vector_element(type) == TYPE_BOOL;
}

// Single named components are aliases for numeric lanes, not struct fields.
// Return -1 for invalid names, unsupported widths or unavailable lanes.
static inline int type_vector_component(enum TypeKind type, const char* name) {
  if (!type_is_vector(type) || type_is_mask(type) || type_vector_lanes(type) > 4 ||
      !name || !name[0] || name[1]) return -1;
  int lane;
  switch (name[0]) {
    case 'x': case 'r': lane = 0; break;
    case 'y': case 'g': lane = 1; break;
    case 'z': case 'b': lane = 2; break;
    case 'w': case 'a': lane = 3; break;
    default: return -1;
  }
  return (unsigned)lane < type_vector_lanes(type) ? lane : -1;
}

// Parse two to four components from a single naming alphabet. Repeated
// lanes are valid for reads; assignment checks uniqueness separately.
static inline unsigned type_vector_swizzle(enum TypeKind type, const char* name, unsigned lanes[4]) {
  if (!type_is_vector(type) || type_is_mask(type) || type_vector_lanes(type) > 4 || !name || !name[0]) return 0;
  unsigned count = 0, alphabet = 0;
  for (; *name; name++) {
    unsigned lane, group;
    switch (*name) {
      case 'x': lane = 0; group = 1; break;
      case 'y': lane = 1; group = 1; break;
      case 'z': lane = 2; group = 1; break;
      case 'w': lane = 3; group = 1; break;
      case 'r': lane = 0; group = 2; break;
      case 'g': lane = 1; group = 2; break;
      case 'b': lane = 2; group = 2; break;
      case 'a': lane = 3; group = 2; break;
      default: return 0;
    }
    if (count == 4 || lane >= type_vector_lanes(type) || (alphabet && group != alphabet)) return 0;
    alphabet = group;
    lanes[count++] = lane;
  }
  return count >= 2 ? count : 0;
}

static inline enum TypeKind type_mask(unsigned lanes) {
  return type_vector(TYPE_BOOL, lanes);
}

static inline enum TypeKind type_representation(enum TypeKind type) {
  if (type_is_distinct(type)) return (enum TypeKind)((type - TYPE_DISTINCT_BASE) % 32);
  return type_is_enum(type) ? (enum TypeKind)((type - TYPE_ENUM_BASE) % 32) : type;
}

// The compiler currently emits native-target code only.
#if UINTPTR_MAX == UINT64_MAX
#define TYPE_USIZE TYPE_U64
#define TYPE_ISIZE TYPE_I64
#elif UINTPTR_MAX == UINT32_MAX
#define TYPE_USIZE TYPE_U32
#define TYPE_ISIZE TYPE_I32
#else
#error Unsupported native pointer width
#endif

static inline b8 type_is_signed(enum TypeKind type) {
  return type == TYPE_I8 || type == TYPE_I16 ||
         type == TYPE_I32 || type == TYPE_I64;
}

static inline b8 type_is_unsigned(enum TypeKind type) {
  return type == TYPE_U8 || type == TYPE_U16 ||
         type == TYPE_U32 || type == TYPE_U64;
}

static inline b8 type_is_float(enum TypeKind type) {
  return type == TYPE_R32 || type == TYPE_R64;
}

static inline b8 type_is_numeric(enum TypeKind type) {
  return type_is_signed(type) || type_is_unsigned(type) || type_is_float(type);
}

static inline b8 type_is_integer(enum TypeKind type) {
  return type_is_signed(type) || type_is_unsigned(type);
}

static inline int type_width(enum TypeKind type) {
  switch (type_representation(type)) {
    case TYPE_I8:  case TYPE_U8:  return 8;
    case TYPE_I16: case TYPE_U16: return 16;
    case TYPE_I32: case TYPE_U32: return 32;
    case TYPE_I64: case TYPE_U64: return 64;
    default: return 0;
  }
}

static inline const char* type_name(enum TypeKind type) {
  if (type_is_callback(type)) return "callback";
  if (type_is_enum(type)) return "enum";
  if (type_is_distinct(type)) return "distinct integer";
  if (type_is_mask(type)) return "mask";
  if (type_is_vector(type)) return "simd";
  switch (type) {
    case TYPE_I8: return "i8";
    case TYPE_I16: return "i16";
    case TYPE_I32: return "i32";
    case TYPE_I64: return "i64";
    case TYPE_U8: return "u8";
    case TYPE_U16: return "u16";
    case TYPE_U32: return "u32";
    case TYPE_U64: return "u64";
    case TYPE_R32: return "r32";
    case TYPE_R64: return "r64";
    case TYPE_CHAR: return "char";
    case TYPE_STR: return "str";
    case TYPE_BOOL: return "bool";
    case TYPE_VOID: return "void";
    case TYPE_STRUCT: return "struct";
    default: return "invalid";
  }
}

// Safe, implicit widening only. A signed source never becomes unsigned,
// but a smaller unsigned source may widen to a larger signed destination.
static inline b8 type_can_widen(enum TypeKind from, enum TypeKind to) {
  if (from == to) return TRUE;
  if (type_is_float(to)) {
    if (from == TYPE_R32) return to == TYPE_R64;
    if (!type_is_integer(from)) return FALSE;
    // IEEE-754 mantissas: 24 bits in r32 and 53 bits in r64.
    // A signed N-bit integer needs N bits (including its sign); unsigned
    // integer values need N significant bits.
    return type_width(from) <= (to == TYPE_R32 ? 24 : 53);
  }
  if (!type_is_integer(from) || !type_is_integer(to)) return FALSE;
  if (type_is_signed(from) && type_is_unsigned(to)) return FALSE;
  if (type_is_unsigned(from) && type_is_signed(to))
    return type_width(to) > type_width(from);
  return type_width(to) >= type_width(from);
}

// Find the smallest existing integer type able to hold both full ranges.
// Prefer a signed type when the two operands have different signedness.
static inline enum TypeKind type_common(enum TypeKind a, enum TypeKind b) {
  if (!type_is_integer(a) || !type_is_integer(b)) return TYPE_INVALID;
  if (type_can_widen(b, a)) return a;
  if (type_can_widen(a, b)) return b;
  const enum TypeKind ordered[] = {TYPE_I8, TYPE_I16, TYPE_I32, TYPE_I64,
                                    TYPE_U8, TYPE_U16, TYPE_U32, TYPE_U64};
  for (int i = 0; i < 8; i++) {
    if (type_can_widen(a, ordered[i]) && type_can_widen(b, ordered[i]))
      return ordered[i];
  }
  return TYPE_INVALID;
}

// magnitude is unsigned; negative indicates a prefixed minus sign.
static inline b8 type_literal_fits(enum TypeKind target, u64 magnitude, b8 negative) {
  if (!type_is_integer(target)) return FALSE;
  int width = type_width(target);
  if (type_is_unsigned(target)) {
    if (negative && magnitude != 0) return FALSE;
    return width == 64 || magnitude <= ((1ULL << width) - 1);
  }
  u64 negative_limit = 1ULL << (width - 1);
  return negative ? magnitude <= negative_limit : magnitude < negative_limit;
}
