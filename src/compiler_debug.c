#include "compiler_debug.h"
#include "ast.h"
#include <string.h>

static LLVMMetadataRef debug_file(struct CompilerDebug* d, const char* path) {
  if (!path || !*path || !strcmp(path, d->root_path)) return d->root_file;
  return LLVMDIBuilderCreateFile(d->builder, path, strlen(path), d->directory, strlen(d->directory));
}
static void debug_flag(LLVMModuleRef module, LLVMContextRef context, const char* name, unsigned value) {
  LLVMAddModuleFlag(module, LLVMModuleFlagBehaviorWarning, name, strlen(name),
    LLVMValueAsMetadata(LLVMConstInt(LLVMInt32TypeInContext(context), value, 0)));
}
void compiler_debug_begin(struct CompilerDebug* d, LLVMModuleRef module,
    LLVMContextRef context, const char* path, const char* directory, b8 optimized, b8 codeview) {
  d->context = context;
  d->root_path = path;
  d->directory = directory;
  d->optimized = optimized;
  d->codeview = codeview;
  d->builder = LLVMCreateDIBuilder(module);
  d->root_file = LLVMDIBuilderCreateFile(d->builder, path, strlen(path), directory, strlen(directory));
  const char producer[] = "Ultima";
  // C is the closest debugger language for Ultima's C-like source syntax.
  d->unit = LLVMDIBuilderCreateCompileUnit(d->builder, LLVMDWARFSourceLanguageC,
    d->root_file, producer, sizeof(producer)-1, optimized, "", 0, 0, "", 0,
    LLVMDWARFEmissionFull, 0, 0, 0, "", 0, "", 0);
  debug_flag(module, context, "Debug Info Version", LLVMDebugMetadataVersion());
  if (codeview) debug_flag(module, context, "CodeView", 1);
  else debug_flag(module, context, "Dwarf Version", 4);
}
void compiler_debug_function(struct CompilerDebug* d, LLVMBuilderRef builder,
    LLVMValueRef fn, const char* name, struct SourceSpan span, b8 local,
    LLVMMetadataRef* types, unsigned type_count) {
  if (!d->builder) return;
  d->scope_path = span.file && *span.file ? span.file : d->root_path;
  LLVMMetadataRef file = debug_file(d, d->scope_path);
  unsigned line = span.line > 0 ? (unsigned)span.line : 1;
  LLVMMetadataRef type = LLVMDIBuilderCreateSubroutineType(d->builder, file, types, type_count, LLVMDIFlagZero);
  d->scope = LLVMDIBuilderCreateFunction(d->builder, file, name, strlen(name), name, strlen(name),
    file, line, type, local, 1, line, LLVMDIFlagZero, d->optimized);
  d->function_scope = d->scope;
  LLVMSetSubprogram(fn, d->scope);
  LLVMSetCurrentDebugLocation2(builder, LLVMDIBuilderCreateDebugLocation(d->context, line,
    span.column > 0 ? (unsigned)span.column : 0, d->scope, NULL));
}
void compiler_debug_location(struct CompilerDebug* d, LLVMBuilderRef builder, struct SourceSpan span) {
  if (!d->builder || !d->scope || span.line <= 0) return;
  LLVMMetadataRef scope = d->scope;
  if (span.file && *span.file && strcmp(span.file, d->scope_path)) {
    scope = LLVMDIBuilderCreateLexicalBlockFile(d->builder, scope, debug_file(d, span.file), 0);
  }
  LLVMSetCurrentDebugLocation2(builder, LLVMDIBuilderCreateDebugLocation(d->context,
    (unsigned)span.line, span.column > 0 ? (unsigned)span.column : 0, scope, NULL));
}
// DWARF base type encodings are shared by LLVM's DWARF and CodeView lowering.
LLVMMetadataRef compiler_debug_scalar(struct CompilerDebug* d, enum TypeKind type) {
  if (!d->builder || type <= TYPE_INVALID || type >= TYPE_STRUCT) return NULL;
  if (d->scalar_types[type]) return d->scalar_types[type];
  const char* name = type_name(type);
  unsigned width = (unsigned)type_width(type), encoding;
  if (type_is_signed(type)) encoding = 0x05; // DW_ATE_signed
  else if (type_is_unsigned(type)) encoding = 0x07; // DW_ATE_unsigned
  else if (type == TYPE_R32 || type == TYPE_R64) {
    width = type == TYPE_R32 ? 32 : 64;
    name = type == TYPE_R32 ? "f32" : "f64";
    encoding = 0x04; // DW_ATE_float
  } else if (type == TYPE_BOOL) {
    width = 8; encoding = 0x02; // DW_ATE_boolean; i1 occupies one byte in storage
  } else if (type == TYPE_CHAR) {
    width = 8; encoding = 0x08; // DW_ATE_unsigned_char
  } else return NULL;
  return d->scalar_types[type] = LLVMDIBuilderCreateBasicType(d->builder, name,
    strlen(name), width, encoding, LLVMDIFlagZero);
}
LLVMMetadataRef compiler_debug_vector(struct CompilerDebug* d, enum TypeKind type,
    u64 bits, unsigned align_bits) {
  if (!d->builder || !type_is_vector(type)) return NULL;
  unsigned lanes = type_vector_lanes(type);
  if (!type_valid_vector_lanes(lanes)) return NULL;
  enum TypeKind element = type_vector_element(type);
  if (!type_is_mask(type) && !type_is_numeric(element)) return NULL;
  LLVMMetadataRef base = compiler_debug_scalar(d, element);
  if (!base) return NULL;
  u64 width = LLVMDITypeGetSizeInBits(base);
  if (!width || width * lanes > 512 || bits < width * lanes) return NULL;
  LLVMMetadataRef range = LLVMDIBuilderGetOrCreateSubrange(d->builder, 0, lanes);
  // Masks have one byte per lane in memory, not LLVM i1 or packed k bits.
  // Describe them as boolean arrays, rather than a target-specific predicate.
  if (type_is_mask(type))
    return LLVMDIBuilderCreateArrayType(d->builder, bits, align_bits, base, &range, 1);
  return LLVMDIBuilderCreateVectorType(d->builder, bits, align_bits, base, &range, 1);
}
LLVMMetadataRef compiler_debug_type(struct CompilerDebug* d, enum TypeKind type,
    i64 shape, b8 borrowed, unsigned pointer_bits) {
  return compiler_debug_shape(d, compiler_debug_scalar(d, type), type == TYPE_VOID,
    shape, borrowed, pointer_bits);
}
LLVMMetadataRef compiler_debug_shape(struct CompilerDebug* d, LLVMMetadataRef base,
    b8 void_base, i64 shape, b8 borrowed, unsigned pointer_bits) {
  return compiler_debug_shape_sized(d, base, void_base, shape, borrowed, pointer_bits, 0);
}
LLVMMetadataRef compiler_debug_shape_sized(struct CompilerDebug* d, LLVMMetadataRef base,
    b8 void_base, i64 shape, b8 borrowed, unsigned pointer_bits, u64 element_bits) {
  if (!d->builder) return NULL;
  // A NULL base is meaningful only for a genuine void pointer. Do not
  // misrepresent unsupported nominal/SIMD pointees as void.
  if (shape_is_array_pointer(shape)) {
    if (!base || !pointer_bits) return NULL;
    base = compiler_debug_shape_sized(d, base, FALSE, shape_deref(shape), FALSE, pointer_bits, element_bits);
    if (!base) return NULL;
    return LLVMDIBuilderCreatePointerType(d->builder, base, pointer_bits, 0, 0, "", 0);
  }
  if (shape_is_pointer(shape)) {
    if ((!base && !void_base) || !pointer_bits) return NULL;
    for (; shape_is_pointer(shape); shape = shape_deref(shape))
      base = LLVMDIBuilderCreatePointerType(d->builder, base, pointer_bits, 0, 0, "", 0);
    return base;
  }
  if (shape_is_pointer_array(shape)) {
    if ((!base && !void_base) || !pointer_bits) return NULL;
    base = LLVMDIBuilderCreatePointerType(d->builder, base, pointer_bits, 0, 0, "", 0);
    element_bits = pointer_bits;
    shape = shape_array_count(shape);
  }
  if (!base) return NULL;
  if (borrowed && shape != ARRAY_SCALAR) {
    if (!pointer_bits) return NULL;
    return LLVMDIBuilderCreatePointerType(d->builder, base, pointer_bits, 0, 0, "", 0);
  }
  if (shape == ARRAY_SCALAR) return base;
  if (shape < 0) return NULL;
  if (shape_is_multi_array(shape)) {
    i64 child = shape_deref(shape);
    // Build innermost dimensions first to preserve the physical row stride.
    i64 dims[3]; unsigned count = 0;
    dims[count++] = shape_array_count(shape);
    if (shape_is_multi_array(child)) { dims[count++] = shape_array_count(child); child = shape_deref(child); }
    dims[count++] = child;
    if (!element_bits) element_bits = LLVMDITypeGetSizeInBits(base);
    while (count) {
      i64 extent = dims[--count];
      if (!element_bits || (u64)extent > UINT64_MAX / element_bits) return NULL;
      LLVMMetadataRef range = LLVMDIBuilderGetOrCreateSubrange(d->builder, 0, extent);
      element_bits *= (u64)extent;
      base = LLVMDIBuilderCreateArrayType(d->builder, element_bits, 0, base, &range, 1);
    }
    return base;
  }
  // Supported scalar elements occupy their full debug size in native memory
  // (including bool, which uses a one-byte slot despite LLVM's i1 type).
  if (!element_bits) element_bits = LLVMDITypeGetSizeInBits(base);
  if (!element_bits || (u64)shape > UINT64_MAX / element_bits) return NULL;
  LLVMMetadataRef range = LLVMDIBuilderGetOrCreateSubrange(d->builder, 0, shape);
  return LLVMDIBuilderCreateArrayType(d->builder, element_bits * (u64)shape,
    0, base, &range, 1);
}
// The parser stores width-truncated enum bit patterns. Sign-extend signed
// values before handing them to LLVM; unsigned 64-bit values use all bits
// of the C API's int64_t parameter, with IsUnsigned set independently.
LLVMMetadataRef compiler_debug_enumerator(struct CompilerDebug* d, const char* name,
    enum TypeKind underlying, u64 bits) {
  if (!d->builder || !type_is_integer(underlying)) return NULL;
  unsigned width = (unsigned)type_width(underlying);
  u64 mask = width == 64 ? UINT64_MAX : (1ULL << width) - 1;
  bits &= mask;
  if (type_is_signed(underlying) && (bits & (1ULL << (width - 1)))) bits |= ~mask;
  int64_t value;
  memcpy(&value, &bits, sizeof(value));
  return LLVMDIBuilderCreateEnumerator(d->builder, name, strlen(name), value,
    type_is_unsigned(underlying));
}
LLVMMetadataRef compiler_debug_enum(struct CompilerDebug* d, const char* name,
    struct SourceSpan span, enum TypeKind underlying, unsigned align_bits,
    LLVMMetadataRef* members, unsigned count) {
  LLVMMetadataRef base = compiler_debug_scalar(d, underlying);
  if (!base || !type_is_integer(underlying)) return NULL;
  LLVMMetadataRef file = debug_file(d, span.file);
  return LLVMDIBuilderCreateEnumerationType(d->builder, file, name, strlen(name), file,
    span.line > 0 ? (unsigned)span.line : 0, (u64)type_width(underlying), align_bits,
    members, count, base);
}
LLVMMetadataRef compiler_debug_callback(struct CompilerDebug* d, const char* name,
    struct SourceSpan span, LLVMMetadataRef* types, unsigned count, unsigned pointer_bits,
    unsigned align_bits) {
  if (!d->builder || !count || !pointer_bits) return NULL;
  // A null return type denotes void; every parameter must be described.
  for (unsigned i = 1; i < count; i++) if (!types[i]) return NULL;
  LLVMMetadataRef file = debug_file(d, span.file);
  LLVMMetadataRef subroutine = LLVMDIBuilderCreateSubroutineType(d->builder, file,
    types, count, LLVMDIFlagZero);
  LLVMMetadataRef pointer = LLVMDIBuilderCreatePointerType(d->builder, subroutine,
    pointer_bits, align_bits, 0, "", 0);
  return LLVMDIBuilderCreateTypedef(d->builder, pointer, name, strlen(name), file,
    span.line > 0 ? (unsigned)span.line : 1, file, align_bits);
}
// DW_TAG_structure_type = 0x13, DW_TAG_union_type = 0x17.
LLVMMetadataRef compiler_debug_composite_forward(struct CompilerDebug* d,
    const char* name, struct SourceSpan span, b8 is_union, u64 bits, unsigned align_bits) {
  if (!d->builder) return NULL;
  LLVMMetadataRef file = debug_file(d, span.file);
  return LLVMDIBuilderCreateReplaceableCompositeType(d->builder, is_union ? 0x17 : 0x13,
    name, strlen(name), file, file, span.line > 0 ? (unsigned)span.line : 1,
    0, bits, align_bits, LLVMDIFlagZero, "", 0);
}
LLVMMetadataRef compiler_debug_member(struct CompilerDebug* d, LLVMMetadataRef scope,
    const char* name, struct SourceSpan span, LLVMMetadataRef type,
    u64 bits, unsigned align_bits, u64 offset_bits) {
  if (!d->builder || !scope || !type) return NULL;
  return LLVMDIBuilderCreateMemberType(d->builder, scope, name, strlen(name),
    debug_file(d, span.file), span.line > 0 ? (unsigned)span.line : 1,
    bits, align_bits, offset_bits, LLVMDIFlagZero, type);
}
LLVMMetadataRef compiler_debug_composite(struct CompilerDebug* d,
    const char* name, struct SourceSpan span, b8 is_union, u64 bits, unsigned align_bits,
    LLVMMetadataRef* members, unsigned count) {
  if (!d->builder) return NULL;
  LLVMMetadataRef file = debug_file(d, span.file);
  unsigned line = span.line > 0 ? (unsigned)span.line : 1;
  if (is_union)
    return LLVMDIBuilderCreateUnionType(d->builder, file, name, strlen(name), file, line,
      bits, align_bits, LLVMDIFlagZero, members, count, 0, "", 0);
  return LLVMDIBuilderCreateStructType(d->builder, file, name, strlen(name), file, line,
    bits, align_bits, LLVMDIFlagZero, NULL, members, count, 0, NULL, "", 0);
}
void compiler_debug_resolve_composite(LLVMMetadataRef temporary, LLVMMetadataRef complete) {
  // LLVM replaces all tracked uses and disposes the temporary node.
  LLVMMetadataReplaceAllUsesWith(temporary, complete);
}
void compiler_debug_storage(struct CompilerDebug* d, LLVMValueRef storage,
    const char* name, LLVMMetadataRef type, struct SourceSpan span,
    LLVMMetadataRef scope, unsigned align_bits) {
  if (!d->builder || !type) return;
  // Use the actual uniquified LLVM symbol as the linkage name, while keeping
  // the source spelling and enclosing function scope for debugger lookup. All current
  // Ultima static-duration storage has internal linkage.
  size_t linkage_length;
  const char* linkage = LLVMGetValueName2(storage, &linkage_length);
  LLVMMetadataRef expr = LLVMDIBuilderCreateGlobalVariableExpression(d->builder,
    scope ? scope : d->unit, name, strlen(name), linkage, linkage_length,
    debug_file(d, span.file), span.line > 0 ? (unsigned)span.line : 1,
    type, 1, LLVMDIBuilderCreateExpression(d->builder, NULL, 0), NULL, align_bits);
  LLVMGlobalSetMetadata(storage, LLVMGetMDKindIDInContext(d->context, "dbg", 3), expr);
}
void compiler_debug_constant(struct CompilerDebug* d, LLVMBuilderRef builder,
    const char* name, enum TypeKind type, LLVMMetadataRef description, u64 bits,
    struct SourceSpan span) {
  if (!d->builder || !description) return;
  enum TypeKind rep = type_representation(type);
  b8 floating = type_is_float(rep);
  // LLVM CodeView does not consistently lower floating-point debug values
  // or global constant expressions to floating-point S_CONSTANT records.
  if (floating && d->codeview) return;
  unsigned width = rep == TYPE_BOOL ? 1 : rep == TYPE_CHAR ? 8 :
    rep == TYPE_R32 ? 32 : rep == TYPE_R64 ? 64 : (unsigned)type_width(rep);
  if (!width || width > 64 || (!floating && !type_is_integer(rep) &&
      rep != TYPE_BOOL && rep != TYPE_CHAR)) return;
  u64 mask = width == 64 ? UINT64_MAX : (UINT64_C(1) << width) - 1;
  bits &= mask;
  LLVMMetadataRef ty = LLVMDIBuilderCreateQualifiedType(d->builder, 0x26, description); // DW_TAG_const_type
  LLVMMetadataRef file = debug_file(d, span.file);
  unsigned line = span.line > 0 ? (unsigned)span.line : 1;
  if (!d->scope) {
    // The DIBuilder retains this global expression in the compile unit even
    // though no LLVM global variable refers to it. Use DW_OP_consts for signed
    // integers, including signed enum representations; floating values carry
    // their exact native-width bit patterns in DWARF's constant value.
    b8 sign = type_is_signed(rep);
    if (sign && (bits & (UINT64_C(1) << (width - 1)))) bits |= ~mask;
    uint64_t ops[] = {sign ? 0x11 : 0x10, bits, 0x9f}; // consts/constu, stack_value
    LLVMMetadataRef expression = LLVMDIBuilderCreateExpression(d->builder, ops, 3);
    LLVMDIBuilderCreateGlobalVariableExpression(d->builder, d->unit, name, strlen(name),
      "", 0, file, line, ty, 1, expression, NULL, 0);
    return;
  }
  LLVMValueRef value = LLVMConstInt(LLVMIntTypeInContext(d->context, width), bits, 0);
  if (floating) value = LLVMConstBitCast(value, rep == TYPE_R32 ?
    LLVMFloatTypeInContext(d->context) : LLVMDoubleTypeInContext(d->context));
  LLVMMetadataRef variable = LLVMDIBuilderCreateAutoVariable(d->builder, d->scope,
    name, strlen(name), file, line, ty, 1, LLVMDIFlagZero, 0);
  LLVMMetadataRef location = LLVMDIBuilderCreateDebugLocation(d->context, line,
    span.column > 0 ? (unsigned)span.column : 0, d->scope, NULL);
  LLVMDIBuilderInsertDbgValueRecordAtEnd(d->builder, value, variable,
    LLVMDIBuilderCreateExpression(d->builder, NULL, 0), location, LLVMGetInsertBlock(builder));
}
void compiler_debug_typed_variable(struct CompilerDebug* d, LLVMBuilderRef builder,
    LLVMValueRef slot, const char* name, LLVMMetadataRef ty, struct SourceSpan span,
    unsigned argument) {
  if (!d->builder || !d->scope || !ty) return;
  LLVMMetadataRef file = debug_file(d, span.file);
  unsigned line = span.line > 0 ? (unsigned)span.line : 1;
  LLVMMetadataRef variable = argument
    ? LLVMDIBuilderCreateParameterVariable(d->builder, d->scope, name, strlen(name),
        argument, file, line, ty, 1, LLVMDIFlagZero)
    : LLVMDIBuilderCreateAutoVariable(d->builder, d->scope, name, strlen(name),
        file, line, ty, 1, LLVMDIFlagZero, 0);
  LLVMMetadataRef location = LLVMDIBuilderCreateDebugLocation(d->context, line,
    span.column > 0 ? (unsigned)span.column : 0, d->scope, NULL);
  LLVMDIBuilderInsertDeclareRecordAtEnd(d->builder, slot, variable,
    LLVMDIBuilderCreateExpression(d->builder, NULL, 0), location,
    LLVMGetInsertBlock(builder));
}
void compiler_debug_variable(struct CompilerDebug* d, LLVMBuilderRef builder,
    LLVMValueRef slot, const char* name, enum TypeKind type, struct SourceSpan span,
    unsigned argument) {
  compiler_debug_typed_variable(d, builder, slot, name,
    compiler_debug_scalar(d, type), span, argument);
}
// The caller restores the old scope and builder location on lexical exit.
LLVMMetadataRef compiler_debug_enter_scope(struct CompilerDebug* d,
    LLVMBuilderRef builder, struct SourceSpan span) {
  LLVMMetadataRef previous = d->scope;
  if (!d->builder || !previous) return previous;
  d->scope = LLVMDIBuilderCreateLexicalBlock(d->builder, previous,
    debug_file(d, span.file), span.line > 0 ? (unsigned)span.line : 1,
    span.column > 0 ? (unsigned)span.column : 0);
  compiler_debug_location(d, builder, span);
  return previous;
}
void compiler_debug_finish(struct CompilerDebug* d, LLVMBuilderRef builder) {
  if (!d->builder) return;
  LLVMSetCurrentDebugLocation2(builder, NULL);
  LLVMDIBuilderFinalize(d->builder);
  LLVMDisposeDIBuilder(d->builder);
  d->builder = NULL;
  d->scope = NULL;
  d->function_scope = NULL;
}
