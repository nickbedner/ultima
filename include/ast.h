#pragma once

#include <string.h>
#include "type.h"
#include "diagnostic.h"
#include "ultima_base.h"
#include "compiler_member_index.h"

// Resolved multi-lane selection, not an addressable struct field. Ordinary
// field ordinals are one-based and bounded by the signed field count.
#define AST_FIELD_SWIZZLE_ORDINAL ((unsigned)-1)

enum BinaryOp {
  BIN_ADD,
  BIN_SUB,
  BIN_MUL,
  BIN_DIV,
  BIN_MOD,
  BIN_LOGICAL_AND,
  BIN_LOGICAL_OR,
  BIN_EQUAL,
  BIN_NOT_EQUAL,
  BIN_LESS,
  BIN_LESS_EQUAL,
  BIN_GREATER,
  BIN_GREATER_EQUAL,
  BIN_BIT_AND,
  BIN_BIT_OR,
  BIN_BIT_XOR,
  BIN_SHIFT_LEFT,
  BIN_SHIFT_RIGHT
};

static inline b8 vector_binary_allowed(enum TypeKind type, enum BinaryOp op) {
  if (type_is_mask(type)) return op == BIN_BIT_AND || op == BIN_BIT_OR || op == BIN_BIT_XOR;
  if (op == BIN_ADD || op == BIN_SUB || op == BIN_MUL) return TRUE;
  if (type_is_float(type_vector_element(type))) return op == BIN_DIV;
  return op == BIN_BIT_AND || op == BIN_BIT_OR || op == BIN_BIT_XOR ||
         op == BIN_SHIFT_LEFT || op == BIN_SHIFT_RIGHT;
}

enum VectorReduction {
  VECTOR_REDUCE_NONE,
  VECTOR_REDUCE_ADD,
  VECTOR_REDUCE_MIN,
  VECTOR_REDUCE_MAX,
  VECTOR_REDUCE_ANY,
  VECTOR_REDUCE_ALL,
  VECTOR_REDUCE_DOT,
  VECTOR_LENGTH_SQUARED,
  VECTOR_LENGTH,
  VECTOR_DISTANCE,
  VECTOR_NORMALIZE,
  VECTOR_CROSS,
  VECTOR_REFLECT,
  VECTOR_REFRACT,
  VECTOR_LERP
};

enum MathIntrinsic {
  MATH_NONE, MATH_SQRT, MATH_ABS, MATH_FLOOR, MATH_CEIL,
  MATH_TRUNC, MATH_ROUND, MATH_RECIPROCAL_APPROX, MATH_RSQRT_APPROX,
  MATH_SATURATING_ADD, MATH_SATURATING_SUB, MATH_ROTATE_LEFT, MATH_ROTATE_RIGHT,
  MATH_POPCOUNT, MATH_CLZ, MATH_CTZ, MATH_BITREVERSE, MATH_BSWAP,
  MATH_MIN, MATH_MAX, MATH_CLAMP, MATH_SATURATE,
  MATH_SIN, MATH_COS, MATH_TAN, MATH_ASIN, MATH_ACOS, MATH_ATAN, MATH_RADIANS, MATH_DEGREES, MATH_EXP, MATH_EXP2, MATH_LOG, MATH_LOG2, MATH_ATAN2, MATH_POW
};

enum UnaryOp {
  UN_NEGATE,
  UN_LOGICAL_NOT,
  UN_ADDRESS_OF,
  UN_BIT_NOT
};

enum AssignOp {
  ASSIGN_SET,
  ASSIGN_ADD,
  ASSIGN_SUB,
  ASSIGN_MUL,
  ASSIGN_DIV,
  ASSIGN_MOD,
  ASSIGN_INC,
  ASSIGN_DEC,
  ASSIGN_BIT_AND,
  ASSIGN_BIT_OR,
  ASSIGN_BIT_XOR,
  ASSIGN_SHIFT_LEFT,
  ASSIGN_SHIFT_RIGHT
};

// Map only compound operators with a written right operand.
static inline b8 assign_binary_op(enum AssignOp op, enum BinaryOp* binary) {
  switch (op) {
    case ASSIGN_ADD: *binary = BIN_ADD; break;
    case ASSIGN_SUB: *binary = BIN_SUB; break;
    case ASSIGN_MUL: *binary = BIN_MUL; break;
    case ASSIGN_DIV: *binary = BIN_DIV; break;
    case ASSIGN_MOD: *binary = BIN_MOD; break;
    case ASSIGN_BIT_AND: *binary = BIN_BIT_AND; break;
    case ASSIGN_BIT_OR: *binary = BIN_BIT_OR; break;
    case ASSIGN_BIT_XOR: *binary = BIN_BIT_XOR; break;
    case ASSIGN_SHIFT_LEFT: *binary = BIN_SHIFT_LEFT; break;
    case ASSIGN_SHIFT_RIGHT: *binary = BIN_SHIFT_RIGHT; break;
    default: return FALSE;
  }
  return TRUE;
}

static inline b8 binary_is_bitwise(enum BinaryOp op) {
  return op >= BIN_BIT_AND && op <= BIN_SHIFT_RIGHT;
}

static inline b8 binary_is_shift(enum BinaryOp op) {
  return op == BIN_SHIFT_LEFT || op == BIN_SHIFT_RIGHT;
}

static inline b8 assign_is_bitwise(enum AssignOp op) {
  return op >= ASSIGN_BIT_AND && op <= ASSIGN_SHIFT_RIGHT;
}

static inline b8 assign_is_shift(enum AssignOp op) {
  return op == ASSIGN_SHIFT_LEFT || op == ASSIGN_SHIFT_RIGHT;
}

enum AtomicOp {
  ATOMIC_NONE, ATOMIC_LOAD, ATOMIC_STORE, ATOMIC_EXCHANGE,
  ATOMIC_ADD, ATOMIC_SUB, ATOMIC_AND, ATOMIC_OR, ATOMIC_XOR,
  ATOMIC_COMPARE_EXCHANGE, ATOMIC_FENCE
};

enum MemoryOrder {
  ORDER_RELAXED, ORDER_ACQUIRE, ORDER_RELEASE, ORDER_ACQ_REL, ORDER_SEQ_CST
};

static inline enum AtomicOp atomic_op(const char* name) {
  if (!name) return ATOMIC_NONE;
  static const char* names[] = {"", "atomic_load", "atomic_store", "atomic_exchange",
    "atomic_add", "atomic_sub", "atomic_and", "atomic_or", "atomic_xor",
    "atomic_compare_exchange", "atomic_fence"};
  for (unsigned i = 1; i < sizeof(names) / sizeof(names[0]); i++)
    if (strcmp(name, names[i]) == 0) return (enum AtomicOp)i;
  return ATOMIC_NONE;
}

enum ASTKind {
  AST_INT,
  AST_FLOAT,
  AST_BOOL,
  AST_CHAR,
  AST_STRING,
  AST_NULL,
  AST_IDENT,
  AST_INDEX,
  AST_UNARY,
  AST_BINARY,
  AST_VAR_DECL,
  AST_ARRAY_DECL,
  AST_INDEX_ASSIGN,
  AST_STRUCT_VAR_DECL,
  AST_STRUCT_LITERAL,
  AST_FIELD,
  AST_FIELD_ASSIGN,
  AST_ASSIGN,
  AST_CALL,
  AST_RETURN,
  AST_IF,
  AST_WHILE,
  AST_FOR,
  AST_BREAK,
  AST_CONTINUE,
  AST_BLOCK,
  AST_FUNCTION,
  AST_SIZE,
  AST_ALIGNMENT,
  AST_OFFSET,
  AST_CAST,
  AST_FUNCTION_REF,
  AST_CALLBACK_EQUAL,
  AST_COMPTIME,
  AST_COMPTIME_VALUE,
  AST_CONST_DECL,
  AST_ARRAY_LITERAL,
  AST_COMPTIME_IF,
  AST_SWITCH, AST_SWITCH_CASE,
  AST_LAYOUT_SIZE, AST_LAYOUT_ALIGNMENT,
  AST_LOOP_LABEL, AST_ESCAPE, AST_DEFER, AST_SWITCH_EXPR, AST_TYPE_INFO
};

// Type-only queries are folded before code generation; no runtime type object.
enum TypeInfoKind {
  TYPE_INFO_NONE, TYPE_INFO_INTEGER, TYPE_INFO_FLOAT, TYPE_INFO_BOOL,
  TYPE_INFO_SIMD, TYPE_INFO_MASK, TYPE_INFO_POINTER, TYPE_INFO_ARRAY,
  TYPE_INFO_STRUCT, TYPE_INFO_UNION, TYPE_INFO_ENUM, TYPE_INFO_LANES,
  TYPE_INFO_FIELDS, TYPE_INFO_SAME, TYPE_INFO_DISTINCT
};

enum AggregateTag {
  AGGREGATE_ALIAS = 0,
  AGGREGATE_RESOLVED = 1,
  AGGREGATE_STRUCT = 2,
  AGGREGATE_UNION = 3
};

struct StructField {
  char* name;
  enum TypeKind type;
  struct SourceSpan span;
  char* struct_name;
  b8 struct_tagged;
  i64 is_pointer; // Number of pointer indirections (zero for a value).
  i64 array_length; // Fixed-size union member, otherwise zero.
  u32 explicit_alignment; // Minimum field alignment; zero means natural ABI.
  u32 alignment_prefix; // Number of aligned fields through this source ordinal.
};

struct StructConstant {
  char* name;
  struct Ast* value;
  struct SourceSpan span;
};

struct StructDef {
  char* name;
  char* alias;
  struct StructField* fields;
  int field_count;
  struct SourceSpan span;
  struct StructDef* next;
  struct StructConstant* constants;
  int constant_count;
  u32 explicit_alignment; // Minimum aggregate ABI alignment.
  unsigned index_field; // One-based ordinal of the designated inline array, or zero.
  b8 is_union;
  b8 layout_state; // Semantic analysis: unvisited, visiting, complete.
  u8 view_block_width; // Nonzero only for blocked runtime views.
  const char* view_block_tag; // Private fixed-width physical block type.
  i64 aosoa_count; // Logical record count of an AoSoA wrapper, excluding tail padding.
  struct CompilerMemberIndex field_index, constant_index;
  struct SemanticNameIndex* method_index; // Analysis-local; rebuilt for each analysis.
};

// Native matrix tags are synthesized by the parser and cannot be spelled by
// user code. All columns have the same native SIMD type and allocation size.
enum MatrixConstruction {
  MATRIX_CONSTRUCT_NONE = 0,
  MATRIX_CONSTRUCT_COMPONENTS = 1,
  MATRIX_CONSTRUCT_TRANSLATE,
  MATRIX_CONSTRUCT_SCALE,
  MATRIX_CONSTRUCT_ROTATE_X,
  MATRIX_CONSTRUCT_ROTATE_Y,
  MATRIX_CONSTRUCT_ROTATE_Z,
  MATRIX_CONSTRUCT_ROTATE,
  MATRIX_CONSTRUCT_LOOK_AT_RH,
  MATRIX_CONSTRUCT_LOOK_AT_LH,
  MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO,
  MATRIX_CONSTRUCT_PERSPECTIVE_LH_ZO,
  MATRIX_CONSTRUCT_PERSPECTIVE_RH_NO,
  MATRIX_CONSTRUCT_PERSPECTIVE_LH_NO,
  MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO_REVERSED,
  MATRIX_CONSTRUCT_PERSPECTIVE_LH_ZO_REVERSED,
  MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO_REVERSED_INFINITE,
  MATRIX_CONSTRUCT_PERSPECTIVE_LH_ZO_REVERSED_INFINITE
};

static inline b8 matrix_is_perspective(enum MatrixConstruction kind) {
  return kind >= MATRIX_CONSTRUCT_PERSPECTIVE_RH_ZO && kind <= MATRIX_CONSTRUCT_PERSPECTIVE_LH_ZO_REVERSED_INFINITE;
}


static inline b8 struct_is_native_matrix(const struct StructDef* def) {
  return def && def->name && def->name[0] == '$' &&
    (strncmp(def->name + 1, "mat", 3) == 0 || strncmp(def->name + 1, "dmat", 4) == 0) &&
    def->field_count >= 2 && def->field_count <= 4;
}

// Native non-owning contiguous views are private, typed descriptors.
static inline b8 struct_is_native_view(const struct StructDef* def) {
  return def && def->name && strncmp(def->name, "$view_", 6) == 0;
}

// SoA view descriptors are distinct from fixed storage and contiguous views.
static inline b8 struct_is_soa_view(const struct StructDef* def) {
  return def && def->name && strncmp(def->name, "$soaview_", 9) == 0;
}
static inline b8 struct_is_component_view(const struct StructDef* def) {
  return def && def->name && strncmp(def->name, "$aocview_", 9) == 0;
}
// Recursive component views use the same private block as fixed-size storage.
static inline b8 struct_is_recursive_component_view(const struct StructDef* def) {
  return struct_is_component_view(def) && def->view_block_tag &&
    strncmp(def->view_block_tag, "$aocnested_", 11) == 0;
}
static inline b8 struct_is_aosoa_view(const struct StructDef* def) {
  return struct_is_component_view(def) ||
    (def && def->name && strncmp(def->name, "$aoview_", 8) == 0);
}
static inline b8 struct_is_split_view(const struct StructDef* def) {
  return struct_is_soa_view(def) || struct_is_aosoa_view(def);
}
static inline const char* split_view_record_tag(const struct StructDef* def) {
  if (struct_is_aosoa_view(def)) {
    const char* end = strchr(def->name + (struct_is_component_view(def) ? 9 : 8), '_');
    return end ? end + 1 : NULL;
  }
  return struct_is_soa_view(def) ? def->name + 9 : NULL;
}
static inline b8 struct_is_any_view(const struct StructDef* def) {
  return struct_is_native_view(def) || struct_is_split_view(def);
}

// SoA storage tags are unspellable in source, like native matrix tags.
static inline b8 struct_is_native_soa(const struct StructDef* def) {
  return def && def->name && strncmp(def->name, "$soa_", 5) == 0;
}

// AoSoA wrappers and their physical blocks have separate nominal tags.
static inline b8 struct_is_native_aosoa(const struct StructDef* def) {
  return def && def->name && strncmp(def->name, "$aosoa_", 7) == 0;
}

// Component-block wrappers have their own physical layout. Collection
// conversions are still separate from logical record access.
static inline b8 struct_is_component_aosoa(const struct StructDef* def) {
  return def && def->name && strncmp(def->name, "$aocstorage_", 12) == 0;
}

// Recursive groups have a distinct private block tag.
static inline b8 struct_is_recursive_aosoa(const struct StructDef* def) {
  return struct_is_component_aosoa(def) && def->field_count == 1 &&
    def->fields[0].struct_name &&
    strncmp(def->fields[0].struct_name, "$aocnested_", 11) == 0;
}

// The private nested group tag encodes width, zero, and the nominal record tag.
static inline const char* recursive_group_record_tag(const struct StructDef* def) {
  if (!def || strncmp(def->name, "$aocnested_", 11) != 0) return NULL;
  const char* width_end = strchr(def->name + 11, '_');
  const char* count_end = width_end ? strchr(width_end + 1, '_') : NULL;
  return count_end ? count_end + 1 : NULL;
}

static inline const char* soa_record_tag(const struct StructDef* def) {
  if (!struct_is_native_soa(def)) return NULL;
  const char* separator = strchr(def->name + 5, '_');
  return separator ? separator + 1 : NULL;
}

// The AoSoA wrapper tag contains width, logical count and the original tag.
static inline const char* aosoa_record_tag(const struct StructDef* def) {
  if (!struct_is_native_aosoa(def)) return NULL;
  const char* width_end = strchr(def->name + 7, '_');
  const char* count_end = width_end ? strchr(width_end + 1, '_') : NULL;
  return count_end ? count_end + 1 : NULL;
}

static inline const char* component_aosoa_record_tag(const struct StructDef* def) {
  if (!struct_is_component_aosoa(def)) return NULL;
  const char* width_end = strchr(def->name + 12, '_');
  const char* count_end = width_end ? strchr(width_end + 1, '_') : NULL;
  return count_end ? count_end + 1 : NULL;
}

static inline b8 struct_is_split_layout(const struct StructDef* def) {
  return struct_is_native_soa(def) || struct_is_native_aosoa(def) || struct_is_component_aosoa(def);
}

static inline const char* split_record_tag(const struct StructDef* def) {
  return struct_is_component_aosoa(def) ? component_aosoa_record_tag(def) :
    struct_is_native_aosoa(def) ? aosoa_record_tag(def) : soa_record_tag(def);
}

static inline i64 split_record_count(const struct StructDef* def) {
  return (struct_is_native_aosoa(def) || struct_is_component_aosoa(def))
    ? def->aosoa_count : def->fields[0].array_length;
}

enum SplitInitializer {
  SPLIT_INIT_RECORD = 0, SPLIT_INIT_ARRAY, SPLIT_INIT_LAYOUT, SPLIT_INIT_PHYSICAL
};

// Positive lengths represent fixed array bounds. Nonpositive values encode
// scalar and borrowed pointer shapes.
enum ArrayShape {
  ARRAY_SCALAR = 0,
  ARRAY_UNSIZED = -1,
  ARRAY_RAW_POINTER = -2
};

// Raw pointer shapes encode depth as -(depth + 1).
static inline b8 shape_is_pointer(i64 shape) { return shape <= ARRAY_RAW_POINTER; }
// Reserve one positive shape bit for fixed arrays of single-level raw pointers.
// A narrow reserved range carries positive pointer-array extents.
#define ARRAY_POINTER_TAG (INT64_C(1) << 62)
static inline b8 shape_is_pointer_array(i64 shape) { return shape > ARRAY_POINTER_TAG && shape <= ARRAY_POINTER_TAG + INT32_MAX; }
// Two or three literal dimensions, each in 1..65535. The reserved
// interval is disjoint from pointer-array shapes and ordinary extents.
#define ARRAY_MULTI_TAG (INT64_C(1) << 61)
#define ARRAY_MULTI_LIMIT (ARRAY_MULTI_TAG + (INT64_C(1) << 48))
static inline b8 shape_is_multi_array(i64 shape) {
  return shape >= ARRAY_MULTI_TAG && shape < ARRAY_MULTI_LIMIT;
}
static inline i64 shape_multi(i64 a, i64 b, i64 c) {
  return ARRAY_MULTI_TAG + (a << 32) + (b << 16) + c;
}
static inline i64 shape_array_count(i64 shape) {
  if (shape_is_multi_array(shape)) return (shape >> 32) & 65535;
  return shape_is_pointer_array(shape) ? shape - ARRAY_POINTER_TAG : shape;
}
static inline i64 shape_array_total(i64 shape) {
  if (!shape_is_multi_array(shape)) return shape_array_count(shape);
  i64 b = (shape >> 16) & 65535, c = shape & 65535;
  return shape_array_count(shape) * b * (c ? c : 1);
}
// A single pointer to a fixed one-dimensional array. Keep this encoding
// separate from ordinary pointer depths; the pointee extent is part of its type.
#define ARRAY_REF_TAG (INT64_C(1) << 60)
static inline b8 shape_is_array_pointer(i64 shape) {
  return shape < -ARRAY_REF_TAG && shape >= -ARRAY_REF_TAG - INT32_MAX;
}
static inline i64 shape_array_pointer(i64 count) { return -ARRAY_REF_TAG - count; }
static inline i64 shape_deref(i64 shape) {
  if (shape_is_array_pointer(shape)) return -shape - ARRAY_REF_TAG;
  if (shape_is_multi_array(shape)) {
    i64 b = (shape >> 16) & 65535, c = shape & 65535;
    return c ? shape_multi(b, c, 0) : b;
  }
  if (shape_is_pointer_array(shape)) return ARRAY_RAW_POINTER;
  return shape < ARRAY_RAW_POINTER ? shape + 1 : ARRAY_SCALAR;
}
static inline i64 shape_pointer(i64 depth) { return depth ? -depth - 1 : ARRAY_SCALAR; }

struct Parameter {
  char* name; // First member for the parser's ordinal name index.
  i64 array_length;
  enum TypeKind type;
  struct SourceSpan span;
  char* struct_name;
  b8 struct_tagged;
  struct Ast* length_expr;
};

struct EnumMember {
  char* name;
  u64 bits;
};

struct EnumDef {
  char* name;
  enum TypeKind type;
  struct SourceSpan span;
  struct EnumMember* members;
  int member_count;
  struct EnumDef* next;
  struct CompilerMemberIndex member_index;
};

struct CallbackType {
  enum TypeKind type;
  char* name;
  struct Ast* signature;
  struct CallbackType* next;
};

// Transparent file-scope aliases carry canonical type information only.
struct TypeAlias {
  const char* name;
  enum TypeKind type;
  char* struct_name;
  b8 tagged;
  i64 shape;
  struct SourceSpan span;
  struct TypeAlias* next;
};

// Only the first function (or an empty-unit sentinel) owns these lists.
struct AstProgram {
  struct Ast* globals;
  struct CallbackType* callbacks;
  struct EnumDef* enums;
  struct StructDef* struct_defs;
  struct TypeAlias* type_aliases;
};

// Only resolved assembly calls require this metadata. Ordinary calls keep
// their frequently accessed fields inline in the node.
struct AstAssembly {
  enum TypeKind* output_types;
  enum TypeKind* arg_types; // TYPE_INVALID denotes a pointer operand.
  char* constraints;
  int output_count;
  unsigned memory_inputs;
  unsigned memory_outputs;
  unsigned readwrite_outputs;
};

// Each selector interval retains its expressions for semantic re-analysis.
struct AstSwitchLabel {
  struct Ast* expression;
  struct Ast* upper; // NULL for a singleton.
  u64 bits;
  u64 upper_bits; // Inclusive, equal to bits for a singleton.
};

struct Ast {
  struct SourceSpan span;
  struct Ast* alignment_expr;
  union {
    struct Ast* storage_next; // File-scope storage declaration list.
    const char* function_link_name; // AST_FUNCTION only: private overload symbol.
  };
  u64 integer_magnitude; // Full u64 literal magnitude.
  enum ASTKind kind;
  u32 explicit_alignment;
  // Zero inherits LLVM's policy, one disables, >=2 requests a count.
  u32 loop_unroll;
  u32 loop_vectorize;
  b8 persistent_storage;
  b8 thread_local_storage;
  b8 integer_negative;
  // RHS of a matrix *= matrix update (otherwise scaling).
  b8 matrix_update_operand : 1;
  b8 uninitialized_storage : 1; // Explicitly omit automatic storage initialization.

  union {
    // AST_INT
    i64 int_value;

    struct {
      struct Ast* operand;
      enum TypeKind type;
      u64 bits;
    } comptime;

    // AST_FLOAT
    r64 float_value;

    // AST_BOOL
    b8 bool_value;

    // AST_CHAR (ASCII byte)
    u8 char_value;

    // AST_STRING (UTF-8, NUL-terminated constant)
    char* string_value;

    // AST_IDENT
    char* name;

    struct {
      char* name;
      enum TypeKind type;
    } function_ref;

    // AST_INDEX
    struct {
      char* name;
      struct Ast* base;
      struct Ast* offset;
      b8 arrow_deref;
      b8 explicit_deref;
      enum TypeKind value_source; // Nonzero for indexing a non-addressable vector value.
      const char* matrix_source; // Nominal type for indexing a non-addressable native matrix.
      const char* soa_source; // Split record selection; no contiguous address.
    } index;

    // AST_ARRAY_DECL
    struct {
      enum TypeKind type;
      char* name;
      i64 length;
      struct Ast* length_expr;
      struct Ast* initializer; // Scalar fill, array copy, or raw pointer initializer
      struct Ast** values;
      int value_count;
      char* struct_name;
      b8 tagged;
      b8 soa_initializer; // Gather exact-size split source into an owned AoS array.
    } array_decl;

    // Named struct declaration with ordered field initializer values.
    struct {
      char* struct_name;
      b8 tagged;
      u8 split_initializer; // enum SplitInitializer; preserves compact AST.
      char* name;
      struct Ast** values;
      int value_count;
      struct Ast* value;
    } struct_var;

    // Field access is recursive: player.position.x or players[i].position.x.
    struct {
      struct Ast* base;
      char* field;
      unsigned ordinal; // One-based field index, zero, or AST_FIELD_SWIZZLE_ORDINAL.
      enum TypeKind value_source; // Nonzero for value-only vector selection.
      b8 aosoa_column; // Virtual column, valid only as the base of a logical index.
      b8 view_owner; // Ordinary field containing a runtime view descriptor.
      enum TypeKind split_vector; // Nonzero for a noncontiguous whole-vector column.
      const char* aggregate_source; // Nominal type of a temporary aggregate receiver.
    } field;

    struct {
      struct Ast* base;
      char* field;
      struct Ast* value;
      unsigned ordinal;
      enum AssignOp op;
      struct Ast* custom_update; // Resolved binary operator for a compound update.
    } field_assign;

    // Ordered aggregate literal; checked against its declared struct type.
    struct {
      struct Ast** values;
      int count;
      const char* nominal_name;
      enum TypeKind vector_type; // Typed folded vector or mask literal.
    } struct_literal;

    // AST_INDEX_ASSIGN
    struct {
      char* name;
      struct Ast* base;
      struct Ast* offset;
      struct Ast* value;
      enum AssignOp op;
      b8 explicit_deref;
      struct Ast* custom_update; // Resolved binary operator for a compound update.
    } index_assign;

    // Type queries and explicit casts.
    struct {
      enum TypeKind type;
      char* struct_name;
      b8 tagged;
      i64 shape;
      struct Ast* length_expr;
      struct Ast* operand;
      b8 reinterpret_bits; // Explicit bitcast rather than numeric conversion.
      b8 ambiguous_name; // Bare identifier or identifier[expression] in a query.
      b8 resolved; // Semantic analysis has recorded the queried layout.
      char* offset_field;
      u32 offset_index;
    } type_expr;

    // AST_UNARY
    struct {
      enum UnaryOp op;
      struct Ast* operand;
    } unary;

    // AST_BINARY
    struct {
      enum BinaryOp op;
      struct Ast* left;
      struct Ast* right;
      enum TypeKind callback_type;
      // Matrix arithmetic: 0 = both matrices, 1 = scalar left, 2 = scalar right.
      b8 matrix_scalar_side;
      // Non-null for matrix/vector products; direction is explicit.
      const char* matrix_product_name;
      b8 matrix_product_right;
    } binary;

    // AST_VAR_DECL
    struct {
      enum TypeKind type;
      char* name;
      struct Ast* value;
      char* struct_name;
      b8 tagged;
      i64 length;
      struct Ast* length_expr;
      u64* constant_data;
    } var_decl;

    // AST_ASSIGN
    struct {
      enum AssignOp op;
      // Cross-layout whole-collection assignment, resolved by semantic checking.
      enum { LAYOUT_ASSIGN_NONE, LAYOUT_ASSIGN_SCATTER, LAYOUT_ASSIGN_GATHER, LAYOUT_ASSIGN_SPLIT } layout;
      char* name;
      struct Ast* value; // NULL for ++ and --
      struct Ast* custom_update; // Resolved binary operator for a compound update.
    } assign;

    // AST_CALL
    struct {
      char* callee;
      struct Ast** args;
      struct Ast* receiver;
      struct Ast* indirect;
      struct Ast* signature;
      struct AstAssembly* assembly;
      int arg_count;
      enum TypeKind callback_type;
      enum AtomicOp atomic_op;
      enum TypeKind atomic_type;
      enum VectorReduction vector_reduction;
      enum TypeKind asm_type; // Nonzero for contextual inline assembly.
      enum MathIntrinsic math_intrinsic;
      enum TypeKind vector_memory_type;
      unsigned vector_memory_alignment;
      enum MemoryOrder atomic_order, atomic_failure_order;
      b8 atomic_pointer;
      b8 vector_select;
      b8 vector_constructor;
      u8 matrix_constructor; // MatrixConstruction kind; zero for ordinary calls.
      const char* matrix_source; // Nominal tag for single-matrix conversion.
      u8 vector_shuffle_sources;
      b8 fused_multiply_add;
      b8 cpu_supports;
      b8 asm_outputs;
      b8 asm_pure;
      b8 matrix_transpose;
      b8 matrix_determinant;
      b8 matrix_inverse : 1;
      b8 view_bind : 1; // Checked, non-owning descriptor binding.
      b8 view_copy : 1; // Checked logical transfer between bound views.
      b8 tail_mask : 1; // Runtime prefix mask of a compile-time width.
      u8 vector_compaction : 2; // 1 = compress, 2 = expand.
      b8 reverse_operator : 1; // Arguments in ABI order, evaluated in reverse.
    } call;

    // AST_RETURN
    struct Ast* return_value;

    // AST_IF
    struct {
      struct Ast* condition;
      struct Ast* then_branch;
      struct Ast* else_branch;
    } if_stmt;

    // AST_LOOP_LABEL and AST_ESCAPE share a lexical name. Labels and AST_DEFER own a body.
    struct {
      const char* name;
      struct Ast* body;
    } escape_stmt;

    // AST_WHILE: post_test distinguishes do-while from pre-test while.
    struct {
      struct Ast* condition;
      struct Ast* body;
      b8 post_test;
    } while_stmt;

    // AST_FOR
    struct {
      struct Ast* initializer;
      struct Ast* condition;
      struct Ast* increment;
      struct Ast* body;
      // Parsed range form, lowered to ordinary for clauses by semantics.
      struct Ast* iteration_source;
      char* iteration_value;
      char* iteration_index;
      b8 iteration_pointer;
    } for_stmt;

    // AST_SWITCH: cases is an AST_BLOCK containing AST_SWITCH_CASE nodes.
    struct {
      struct Ast* selector;
      struct Ast* cases;
      enum TypeKind type;
      enum TypeKind result_type; // Expression result; selector type remains separate.
      b8 enum_exhaustive; // All declared enum values covered, without default.
    } switch_stmt;

    // AST_SWITCH_CASE: zero labels denotes default. All labels share one body.
    struct {
      struct AstSwitchLabel* labels;
      struct Ast* body;
      int label_count;
      b8 fallthrough; // Explicit final marker, not a statement in the body.
    } switch_case;

    // AST_BLOCK
    struct {
      struct Ast** statements;
      int count;
    } block;

    // AST_FUNCTION
    struct {
      char* name;
      struct Ast* return_length_expr;
      char* return_struct_name;
      struct Parameter* parameters;
      struct Ast* body;
      char* cpu_features; // Optional definition-local ISA overrides.
      char* method_owner;
      char* method_name;
      struct Ast* next;
      struct AstProgram* program; // Non-null only at compilation-unit root.
      i64 return_shape;
      enum TypeKind return_type;
      int parameter_count;
      u8 signature_state;
      b8 return_struct_tagged;
      b8 is_external;
      b8 is_internal;
      b8 merged_declaration;
      b8 nodiscard;
      b8 naked;
      b8 inline_policy;
      b8 optimize_policy;
      b8 symmetric; // Explicit scalar-left + or * dispatch.
    } function;
  };
};

// A logical AoSoA column is a syntax-only index base, never an array place.
static inline b8 ast_is_aosoa_column(const struct Ast* expr) {
  return expr->kind == AST_FIELD && expr->field.aosoa_column;
}

static inline b8 ast_is_split_vector(const struct Ast* expr) {
  return expr->kind == AST_INDEX && ast_is_aosoa_column(expr->index.base) &&
    expr->index.base->field.split_vector != TYPE_INVALID;
}

// Reverse path: leaf first, top-level field last. The parser permits at
// most 64 nested groups; allow the final vector component as well.
#define AOSOA_COLUMN_PATH_MAX 66
static inline unsigned ast_aosoa_column_path(struct Ast* expr,
    struct Ast* path[AOSOA_COLUMN_PATH_MAX]) {
  unsigned count = 0;
  while (expr->kind == AST_FIELD && !expr->field.view_owner) {
    if (count == AOSOA_COLUMN_PATH_MAX) return 0;
    path[count++] = expr;
    expr = expr->field.base;
  }
  return count;
}

static inline struct Ast* ast_aosoa_column_owner(struct Ast* expr) {
  while (expr->kind == AST_FIELD && !expr->field.view_owner) expr = expr->field.base;
  return expr;
}
