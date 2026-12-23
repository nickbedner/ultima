#pragma once

#include <string.h>
#include "type.h"
#include "diagnostic.h"
#include "ultima_base.h"
#include "compiler_member_index.h"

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
  VECTOR_REDUCE_DOT
};

enum MathIntrinsic {
  MATH_NONE, MATH_SQRT, MATH_ABS, MATH_FLOOR, MATH_CEIL,
  MATH_TRUNC, MATH_ROUND, MATH_RECIPROCAL_APPROX, MATH_RSQRT_APPROX,
  MATH_SATURATING_ADD, MATH_SATURATING_SUB, MATH_ROTATE_LEFT, MATH_ROTATE_RIGHT,
  MATH_POPCOUNT, MATH_CLZ, MATH_CTZ, MATH_BITREVERSE, MATH_BSWAP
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
  AST_SWITCH, AST_SWITCH_CASE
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
  b8 is_union;
  b8 layout_state; // Semantic analysis: unvisited, visiting, complete.
  struct CompilerMemberIndex field_index, constant_index;
  struct SemanticNameIndex* method_index; // Analysis-local; rebuilt for each analysis.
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
static inline i64 shape_deref(i64 shape) {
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

// Only the first function (or an empty-unit sentinel) owns these lists.
struct AstProgram {
  struct Ast* globals;
  struct CallbackType* callbacks;
  struct EnumDef* enums;
  struct StructDef* struct_defs;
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

struct Ast {
  struct SourceSpan span;
  struct Ast* alignment_expr;
  struct Ast* storage_next; // File-scope declaration list.
  u64 integer_magnitude; // Full u64 literal magnitude.
  enum ASTKind kind;
  u32 explicit_alignment;
  // Zero inherits LLVM's policy, one disables, >=2 requests a count.
  u32 loop_unroll;
  u32 loop_vectorize;
  b8 persistent_storage;
  b8 thread_local_storage;
  b8 integer_negative;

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
    } array_decl;

    // Named struct declaration with ordered field initializer values.
    struct {
      char* struct_name;
      b8 tagged;
      char* name;
      struct Ast** values;
      int value_count;
      struct Ast* value;
    } struct_var;

    // Field access is recursive: player.position.x or players[i].position.x.
    struct {
      struct Ast* base;
      char* field;
      unsigned ordinal; // One-based resolved field index; zero means unresolved.
    } field;

    struct {
      struct Ast* base;
      char* field;
      struct Ast* value;
      unsigned ordinal;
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
      char* name;
      struct Ast* value; // NULL for ++ and --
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
      u8 vector_shuffle_sources;
      b8 fused_multiply_add;
      b8 cpu_supports;
      b8 asm_outputs;
      b8 asm_pure;
    } call;

    // AST_RETURN
    struct Ast* return_value;

    // AST_IF
    struct {
      struct Ast* condition;
      struct Ast* then_branch;
      struct Ast* else_branch;
    } if_stmt;

    // AST_WHILE
    struct {
      struct Ast* condition;
      struct Ast* body;
    } while_stmt;

    // AST_FOR
    struct {
      struct Ast* initializer;
      struct Ast* condition;
      struct Ast* increment;
      struct Ast* body;
    } for_stmt;

    // AST_SWITCH: cases is an AST_BLOCK containing AST_SWITCH_CASE nodes.
    struct {
      struct Ast* selector;
      struct Ast* cases;
      enum TypeKind type;
    } switch_stmt;

    // AST_SWITCH_CASE: null label denotes default; bits are checked by sema.
    struct {
      struct Ast* label;
      struct Ast* body;
      u64 bits;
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
    } function;
  };
};
