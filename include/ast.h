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
  BIN_GREATER_EQUAL
};

enum UnaryOp {
  UN_NEGATE,
  UN_LOGICAL_NOT
};

enum AssignOp {
  ASSIGN_SET,
  ASSIGN_ADD,
  ASSIGN_SUB,
  ASSIGN_MUL,
  ASSIGN_DIV,
  ASSIGN_MOD,
  ASSIGN_INC,
  ASSIGN_DEC
};

enum ASTKind {
  AST_INT,
  AST_FLOAT,
  AST_BOOL,
  AST_CHAR,
  AST_STRING,
  AST_IDENT,
  AST_INDEX,
  AST_UNARY,
  AST_BINARY,
  AST_VAR_DECL,
  AST_ARRAY_DECL,
  AST_INDEX_ASSIGN,
  AST_STRUCT_VAR_DECL,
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
  AST_FUNCTION
};

struct StructField {
  char* name;
  enum TypeKind type;
  struct SourceSpan span;
};

struct StructDef {
  char* name;
  char* alias;
  struct StructField* fields;
  int field_count;
  struct SourceSpan span;
  struct StructDef* next;
};

struct Parameter {
  enum TypeKind type;
  char* name;
  struct SourceSpan span;
  char* struct_name;
  b8 struct_tagged;
};

struct Ast {
  enum ASTKind kind;
  struct SourceSpan span;

  // AST_INT stores unsigned magnitude separately for full u64 literals.
  // int_value remains available for values in the signed 64-bit range.
  u64 integer_magnitude;
  b8 integer_negative;

  union {
    // AST_INT
    i64 int_value;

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

    // AST_INDEX
    struct {
      char* name;
      struct Ast* offset;
    } index;

    // AST_ARRAY_DECL
    struct {
      enum TypeKind type;
      char* name;
      int length;
      struct Ast** values;
      int value_count;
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

    // Field access: local.field
    struct {
      char* object;
      char* field;
    } field;

    // Field assignment: local.field = expression
    struct {
      char* object;
      char* field;
      struct Ast* value;
    } field_assign;

    // AST_INDEX_ASSIGN
    struct {
      char* name;
      struct Ast* offset;
      struct Ast* value;
    } index_assign;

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
      char* return_struct_name;
      b8 return_struct_tagged;
      struct Parameter* parameters;
      int parameter_count;
      struct Ast* body;
      struct Ast* next;
      struct StructDef* struct_defs;
    } function;
  };
};
