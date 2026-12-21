#pragma once

#include "type.h"
#include "diagnostic.h"
#include "ultima_base.h"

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
  AST_CONST_DECL
};

struct StructField {
  char* name;
  enum TypeKind type;
  struct SourceSpan span;
  char* struct_name;
  b8 struct_tagged;
  i64 is_pointer; // Number of pointer indirections (zero for a value).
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
  i64 array_length;
  enum TypeKind type;
  char* name;
  struct SourceSpan span;
  char* struct_name;
  b8 struct_tagged;
};

struct CallbackType {
  enum TypeKind type;
  char* name;
  struct Ast* signature;
  struct CallbackType* next;
};

struct Ast {
  enum ASTKind kind;
  struct SourceSpan span;
  u32 explicit_alignment; // Storage minimum alignment, or zero.
  struct Ast* alignment_expr;
  b8 persistent_storage;
  struct Ast* storage_next; // File-scope declaration list.

  // AST_INT stores unsigned magnitude separately for full u64 literals.
  // int_value remains available for values in the signed 64-bit range.
  u64 integer_magnitude;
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
    } field;

    struct {
      struct Ast* base;
      char* field;
      struct Ast* value;
    } field_assign;

    // Ordered aggregate literal; checked against its declared struct type.
    struct {
      struct Ast** values;
      int count;
      const char* nominal_name;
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
      int arg_count;
      struct Ast* receiver;
      struct Ast* indirect;
      struct Ast* signature;
      enum TypeKind callback_type;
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

    // AST_BLOCK
    struct {
      struct Ast** statements;
      int count;
    } block;

    // AST_FUNCTION
    struct {
      char* name;
      enum TypeKind return_type;
      i64 return_shape;
      char* return_struct_name;
      b8 return_struct_tagged;
      struct Parameter* parameters;
      int parameter_count;
      struct Ast* body;
      b8 is_external;
      b8 is_internal;
      b8 merged_declaration;
      struct Ast* globals;
      struct CallbackType* callbacks;
      b8 nodiscard;
      char* method_owner;
      char* method_name;
      struct Ast* next;
      struct StructDef* struct_defs;
    } function;
  };
};
