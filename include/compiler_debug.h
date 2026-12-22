#pragma once
#include <llvm-c/Core.h>
#include <llvm-c/DebugInfo.h>
#include "diagnostic.h"
#include "ultima_base.h"
#include "type.h"

// LLVM owns the metadata; paths remain borrowed until finalization.
struct CompilerDebug {
  LLVMDIBuilderRef builder;
  LLVMMetadataRef unit, root_file, scope, function_scope;
  LLVMMetadataRef scalar_types[TYPE_STRUCT];
  LLVMContextRef context;
  const char* root_path;
  const char* directory;
  const char* scope_path;
  b8 optimized, codeview;
};
void compiler_debug_begin(struct CompilerDebug* debug, LLVMModuleRef module,
  LLVMContextRef context, const char* path, const char* directory,
  b8 optimized, b8 codeview);
void compiler_debug_function(struct CompilerDebug* debug, LLVMBuilderRef builder,
  LLVMValueRef fn, const char* name, struct SourceSpan span, b8 local,
  LLVMMetadataRef* types, unsigned type_count);
void compiler_debug_location(struct CompilerDebug* debug, LLVMBuilderRef builder,
  struct SourceSpan span);
LLVMMetadataRef compiler_debug_scalar(struct CompilerDebug* debug, enum TypeKind type);
// Shapes use the AST's ArrayShape encoding. Borrowed arrays describe their
// actual pointer storage, rather than an inline array in the parameter slot.
LLVMMetadataRef compiler_debug_type(struct CompilerDebug* debug, enum TypeKind type,
  i64 shape, b8 borrowed, unsigned pointer_bits);
// Native vector/mask descriptions use ABI storage size and alignment.
LLVMMetadataRef compiler_debug_vector(struct CompilerDebug* debug, enum TypeKind type,
  u64 bits, unsigned align_bits);
// Apply a source shape to a resolved base (including composite types).
LLVMMetadataRef compiler_debug_shape(struct CompilerDebug* debug, LLVMMetadataRef base,
  b8 void_base, i64 shape, b8 borrowed, unsigned pointer_bits);
// Typedef metadata has no size of its own. Pass its native element size
// explicitly when applying an array shape to a callback typedef.
LLVMMetadataRef compiler_debug_shape_sized(struct CompilerDebug* debug, LLVMMetadataRef base,
  b8 void_base, i64 shape, b8 borrowed, unsigned pointer_bits, u64 element_bits);
LLVMMetadataRef compiler_debug_enumerator(struct CompilerDebug* debug, const char* name,
  enum TypeKind underlying, u64 bits);
LLVMMetadataRef compiler_debug_enum(struct CompilerDebug* debug, const char* name,
  struct SourceSpan span, enum TypeKind underlying, unsigned align_bits,
  LLVMMetadataRef* members, unsigned count);
LLVMMetadataRef compiler_debug_callback(struct CompilerDebug* debug, const char* name,
  struct SourceSpan span, LLVMMetadataRef* types, unsigned count, unsigned pointer_bits,
  unsigned align_bits);
// Composite types are constructed in two phases so recursive pointers and
// mutually recursive declarations can refer to temporary types safely.
LLVMMetadataRef compiler_debug_composite_forward(struct CompilerDebug* debug,
  const char* name, struct SourceSpan span, b8 is_union, u64 bits, unsigned align_bits);
LLVMMetadataRef compiler_debug_member(struct CompilerDebug* debug, LLVMMetadataRef scope,
  const char* name, struct SourceSpan span, LLVMMetadataRef type,
  u64 bits, unsigned align_bits, u64 offset_bits);
LLVMMetadataRef compiler_debug_composite(struct CompilerDebug* debug,
  const char* name, struct SourceSpan span, b8 is_union, u64 bits, unsigned align_bits,
  LLVMMetadataRef* members, unsigned count);
void compiler_debug_resolve_composite(LLVMMetadataRef temporary, LLVMMetadataRef complete);
// Static-duration variables use global metadata, including function-local
// persistent and TLS storage. Pass the enclosing function scope, or NULL for file scope.
void compiler_debug_storage(struct CompilerDebug* debug, LLVMValueRef storage,
  const char* name, LLVMMetadataRef type, struct SourceSpan span,
  LLVMMetadataRef scope, unsigned align_bits);
// Describe a folded scalar constant without creating storage or instructions.
void compiler_debug_constant(struct CompilerDebug* debug, LLVMBuilderRef builder,
  const char* name, enum TypeKind type, LLVMMetadataRef description, u64 bits,
  struct SourceSpan span);
void compiler_debug_typed_variable(struct CompilerDebug* debug, LLVMBuilderRef builder,
  LLVMValueRef slot, const char* name, LLVMMetadataRef type, struct SourceSpan span,
  unsigned argument);
void compiler_debug_variable(struct CompilerDebug* debug, LLVMBuilderRef builder,
  LLVMValueRef slot, const char* name, enum TypeKind type, struct SourceSpan span,
  unsigned argument);
LLVMMetadataRef compiler_debug_enter_scope(struct CompilerDebug* debug,
  LLVMBuilderRef builder, struct SourceSpan span);
void compiler_debug_finish(struct CompilerDebug* debug, LLVMBuilderRef builder);
