#include "compiler_native_internal.h"
#include "target_options.h"

internal LLVMAtomicOrdering codegen_atomic_order(enum MemoryOrder order) {
  switch (order) {
    case ORDER_RELAXED: return LLVMAtomicOrderingMonotonic;
    case ORDER_ACQUIRE: return LLVMAtomicOrderingAcquire;
    case ORDER_RELEASE: return LLVMAtomicOrderingRelease;
    case ORDER_ACQ_REL: return LLVMAtomicOrderingAcquireRelease;
    case ORDER_SEQ_CST: return LLVMAtomicOrderingSequentiallyConsistent;
  }
  abort();
}

LLVMValueRef codegen_atomic(struct Codegen* cg, struct Ast* call) {
  enum AtomicOp op = call->call.atomic_op;
  LLVMAtomicOrdering order = codegen_atomic_order(call->call.atomic_order);
  if (op == ATOMIC_FENCE) return LLVMBuildFence(cg->builder, order, false, "");
  enum TypeKind type = call->call.atomic_type;
  LLVMTypeRef llvm_type = call->call.atomic_pointer ? LLVMPointerTypeInContext(cg->context, 0) : codegen_type(cg, type);
  unsigned align = call->call.atomic_pointer ? (unsigned)LLVMABISizeOfType(cg->target_data, llvm_type) : (unsigned)type_width(type) / 8;
  LLVMValueRef ptr = codegen_pointer_expr(cg, call->call.args[0]);
  if (op == ATOMIC_LOAD) {
    LLVMValueRef value = LLVMBuildLoad2(cg->builder, llvm_type, ptr, "atomic.load");
    LLVMSetAlignment(value, align);
    LLVMSetOrdering(value, order);
    return value;
  }
  LLVMValueRef value = call->call.atomic_pointer ? codegen_pointer_expr(cg, call->call.args[1]) : codegen_expr(cg, call->call.args[1], type);
  if (op == ATOMIC_STORE) {
    LLVMValueRef store = LLVMBuildStore(cg->builder, value, ptr);
    LLVMSetAlignment(store, align);
    LLVMSetOrdering(store, order);
    return store;
  }
  if (op == ATOMIC_COMPARE_EXCHANGE) {
    LLVMValueRef desired = call->call.atomic_pointer ? codegen_pointer_expr(cg, call->call.args[2]) : codegen_expr(cg, call->call.args[2], type);
    LLVMValueRef pair = LLVMBuildAtomicCmpXchg(cg->builder, ptr, value, desired,
      order, codegen_atomic_order(call->call.atomic_failure_order), false);
    LLVMSetWeak(pair, false);
    LLVMSetAlignment(pair, align);
    return LLVMBuildExtractValue(cg->builder, pair, 0, "atomic.observed");
  }
  LLVMAtomicRMWBinOp operation;
  switch (op) {
    case ATOMIC_EXCHANGE: operation = LLVMAtomicRMWBinOpXchg; break;
    case ATOMIC_ADD: operation = LLVMAtomicRMWBinOpAdd; break;
    case ATOMIC_SUB: operation = LLVMAtomicRMWBinOpSub; break;
    case ATOMIC_AND: operation = LLVMAtomicRMWBinOpAnd; break;
    case ATOMIC_OR: operation = LLVMAtomicRMWBinOpOr; break;
    case ATOMIC_XOR: operation = LLVMAtomicRMWBinOpXor; break;
    default: abort();
  }
  LLVMValueRef old = LLVMBuildAtomicRMW(cg->builder, operation, ptr, value, order, false);
  LLVMSetAlignment(old, align);
  return old;
}

internal LLVMTypeRef codegen_asm_type(struct Codegen* cg, enum TypeKind type) {
  if (!type_is_mask(type)) return codegen_type(cg, type);
  unsigned lanes = type_vector_lanes(type);
  return LLVMIntTypeInContext(cg->context, lanes < 16 ? 16 : lanes);
}

internal LLVMValueRef codegen_asm_pack(struct Codegen* cg, LLVMValueRef value, enum TypeKind type) {
  if (!type_is_mask(type)) return value;
  unsigned lanes = type_vector_lanes(type);
  LLVMValueRef bits = LLVMBuildTrunc(cg->builder, value, LLVMVectorType(cg->i1, lanes), "asm.mask.bits");
  LLVMValueRef packed = LLVMBuildBitCast(cg->builder, bits, LLVMIntTypeInContext(cg->context, lanes), "asm.mask.pack");
  return lanes < 16 ? LLVMBuildZExt(cg->builder, packed, codegen_asm_type(cg, type), "asm.mask.extend") : packed;
}

internal LLVMValueRef codegen_asm_unpack(struct Codegen* cg, LLVMValueRef value, enum TypeKind type) {
  if (!type_is_mask(type)) return value;
  unsigned lanes = type_vector_lanes(type);
  if (lanes < 16) value = LLVMBuildTrunc(cg->builder, value, LLVMIntTypeInContext(cg->context, lanes), "asm.mask.low");
  LLVMValueRef bits = LLVMBuildBitCast(cg->builder, value, LLVMVectorType(cg->i1, lanes), "asm.mask.unpack");
  return LLVMBuildZExt(cg->builder, bits, codegen_type(cg, type), "asm.mask.bytes");
}

LLVMValueRef codegen_inline_asm(struct Codegen* cg, struct Ast* call) {
  int outputs = call->call.assembly->output_count;
  int count = call->call.arg_count - 2 - outputs;
  LLVMValueRef destinations[8];
  LLVMTypeRef output_types[8], register_types[8];
  int register_count = 0;
  LLVMTypeRef params[48], memory_types[48] = {0};
  LLVMValueRef args[48];
  unsigned param_count = 0;
  LLVMTypeRef ptr_type = LLVMPointerTypeInContext(cg->context, 0);
  for (int i = 0; i < outputs; i++) {
    destinations[i] = codegen_pointer_expr(cg, call->call.args[i+2]);
    output_types[i] = codegen_type(cg, call->call.assembly->output_types[i]);
    if (call->call.assembly->memory_outputs & (1u << i)) {
      params[param_count] = ptr_type;
      memory_types[param_count] = output_types[i];
      args[param_count++] = destinations[i];
    } else register_types[register_count++] = codegen_asm_type(cg, call->call.assembly->output_types[i]);
  }
  for (int i = 0; i < count; i++) {
    enum TypeKind type = call->call.assembly->arg_types[i];
    struct Ast* arg = call->call.args[i+2+outputs];
    if (call->call.assembly->memory_inputs & (1u << i)) {
      params[param_count] = ptr_type;
      memory_types[param_count] = codegen_type(cg, type);
      args[param_count++] = codegen_place_address(cg, arg);
    } else if (type == TYPE_INVALID) {
      params[param_count] = ptr_type;
      args[param_count++] = arg->kind == AST_NULL ? LLVMConstNull(ptr_type) : codegen_pointer_expr(cg, arg);
    } else {
      params[param_count] = codegen_asm_type(cg, type);
      args[param_count++] = codegen_asm_pack(cg, codegen_expr(cg, arg, type), type);
    }
  }
  for (int i = 0; i < outputs; i++) if (call->call.assembly->readwrite_outputs & (1u << i)) {
    params[param_count] = ptr_type;
    memory_types[param_count] = output_types[i];
    args[param_count++] = destinations[i];
  }
  LLVMTypeRef return_type = register_count > 1 ? LLVMStructTypeInContext(cg->context, register_types, (unsigned)register_count, false)
    : register_count == 1 ? register_types[0] : codegen_asm_type(cg, call->call.asm_type);
  LLVMTypeRef signature = LLVMFunctionType(return_type, params, param_count, false);
  char* text = call->call.args[0]->string_value;
  char* constraints = call->call.assembly->constraints;
  LLVMValueRef block = LLVMGetInlineAsm(signature, text, strlen(text), constraints,
    strlen(constraints), !call->call.asm_pure, false, target_native_arch() == NATIVE_ARCH_ARM64 ? LLVMInlineAsmDialectATT : LLVMInlineAsmDialectIntel, false);
  LLVMValueRef result = LLVMBuildCall2(cg->builder, signature, block, args, param_count,
    call->call.asm_type == TYPE_VOID && !register_count ? "" : "asm.result");
  unsigned elementtype = LLVMGetEnumAttributeKindForName("elementtype", sizeof("elementtype") - 1);
  for (unsigned i = 0; i < param_count; i++) if (memory_types[i])
    LLVMAddCallSiteAttribute(result, i + 1, LLVMCreateTypeAttribute(cg->context, elementtype, memory_types[i]));
  // LLVM 19 can discard a volatile tied-register asm with a dead result
  // during machine DCE even when the IR call retains sideeffect. Keep its
  // results live with an empty side-effecting register use. No memory
  // operand or machine instruction is introduced by the use itself.
  if (cg->optimizing && !call->call.asm_pure && (register_count || call->call.asm_type != TYPE_VOID)) {
    LLVMTypeRef keep_types[8];
    LLVMValueRef keep_values[8];
    char keep_constraints[256];
    size_t used = 0;
    unsigned kept = 0;
    const char* constraint = constraints;
    int total = outputs ? outputs : 1;
    for (int i = 0; i < total; i++) {
      size_t length = strcspn(constraint, ",");
      if (!(outputs && (call->call.assembly->memory_outputs & (1u << i)))) {
        const char* input = constraint + 1; // strip '=' and early-clobber
        if (*input == '&') input++;
        size_t n = length - (size_t)(input - constraint);
        if (kept) keep_constraints[used++] = ',';
        memcpy(keep_constraints + used, input, n);
        used += n;
        keep_types[kept] = outputs ? register_types[kept] : return_type;
        keep_values[kept] = register_count > 1 ? LLVMBuildExtractValue(cg->builder, result, kept, "asm.keep") : result;
        kept++;
      }
      constraint += length + (constraint[length] == ',');
    }
    keep_constraints[used] = 0;
    LLVMTypeRef keep_signature = LLVMFunctionType(LLVMVoidTypeInContext(cg->context), keep_types, kept, false);
    char empty[] = "";
    LLVMValueRef keep = LLVMGetInlineAsm(keep_signature, empty, 0, keep_constraints, used,
      true, false, target_native_arch() == NATIVE_ARCH_ARM64 ? LLVMInlineAsmDialectATT : LLVMInlineAsmDialectIntel, false);
    LLVMBuildCall2(cg->builder, keep_signature, keep, keep_values, kept, "");
  }
  unsigned reg = 0;
  for (int i = 0; i < outputs; i++) {
    if (call->call.assembly->memory_outputs & (1u << i)) continue;
    LLVMValueRef value = register_count == 1 ? result : LLVMBuildExtractValue(cg->builder, result, reg, "asm.output");
    reg++;
    LLVMValueRef store = LLVMBuildStore(cg->builder, codegen_asm_unpack(cg, value, call->call.assembly->output_types[i]), destinations[i]);
    LLVMSetAlignment(store, 1);
  }
  return codegen_asm_unpack(cg, result, call->call.asm_type);
}

LLVMValueRef codegen_cpu_supports(struct Codegen* cg, struct Ast* call) {
  LLVMValueRef feature = codegen_expr(cg, call->call.args[0], TYPE_CPU_FEATURE);
  LLVMValueRef arg = LLVMBuildZExt(cg->builder, feature, cg->i32, "cpu.feature");
  LLVMValueRef result = LLVMBuildCall2(cg->builder, cg->cpu_supports_type,
    cg->cpu_supports_fn, &arg, 1, "cpu.supports");
  return LLVMBuildICmp(cg->builder, LLVMIntNE, result, LLVMConstInt(cg->i32, 0, false), "cpu.available");
}
