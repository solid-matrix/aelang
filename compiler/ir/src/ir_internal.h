#ifndef AE_IR_INTERNAL_H
#define AE_IR_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <llvm-c/Analysis.h>
#include <llvm-c/BitWriter.h>
#include <llvm-c/Core.h>
#include <llvm-c/DebugInfo.h>
#include <llvm-c/Error.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include <llvm-c/Transforms/PassBuilder.h>

#include <ae/common/hash_table.h>
#include <ae/common/vector.h>
#include <ae/ir/ir.h>

AE_VECTOR_DECLARE(IrDiagnosticVec, ir_diag_vec, Diagnostic);

typedef struct IrStringCacheEntry {
    StringView bytes;
    LLVMValueRef global_ptr;
} IrStringCacheEntry;

AE_VECTOR_DECLARE(IrStringCacheVec, ir_str_cache_vec, IrStringCacheEntry);

typedef struct IrDiFileEntry {
    const Source *source;
    LLVMMetadataRef di_file;
} IrDiFileEntry;

AE_VECTOR_DECLARE(IrDiFileVec, ir_di_file_vec, IrDiFileEntry);

/* ========================================================================= */
/* Type lowering metadata (per SemanticTypeId)                               */
/* ========================================================================= */
typedef struct IrStructFieldMap {
    uint32_t *llvm_indices; /* Length = fields.count */
    uint32_t llvm_elem_count;
    bool is_packed;
    bool has_explicit_pad;
} IrStructFieldMap;

typedef struct IrVariantLayoutInfo {
    bool is_direct_payload; /* Non-packed { tag_ty, P (, [tail x i8]) } shared by all payload cases */
    bool is_unit_only;      /* Non-packed { tag_ty (, [tail x i8]) } with zero payload cases */
    bool has_explicit_pad;  /* Lowered struct contains explicit [pad x i8] element(s) */
    uint32_t payload_index; /* Element index of payload when is_direct_payload is true */
} IrVariantLayoutInfo;

/* ========================================================================= */
/* C ABI classification (ir_abi.c)                                           */
/* ========================================================================= */
typedef enum IrAbiArgKind {
    IR_ABI_ARG_IGNORE = 0,   /* void / never return */
    IR_ABI_ARG_DIRECT = 1,   /* Direct value (scalar, ptr, or coerced packed type) */
    IR_ABI_ARG_BYVAL = 2,    /* Stack pass-by-value: ptr byval(T) align A */
    IR_ABI_ARG_INDIRECT = 3, /* Caller-copied hidden ptr (NO byval) */
    IR_ABI_ARG_SRET = 4,     /* Hidden param 0: ptr sret(T) align A */
} IrAbiArgKind;

typedef struct IrAbiArgInfo {
    IrAbiArgKind kind;
    SemanticTypeId orig_tid;
    LLVMTypeRef orig_ty;
    LLVMTypeRef coerced_ty;    /* Valid when DIRECT */
    unsigned align;            /* Used by BYVAL / SRET / coercion temp alloca */
    unsigned alignstack;       /* Non-zero (8) for Linux AArch64 HFA parameter alignstack(8) */
    bool is_zeroext;           /* bool / narrow unsigned int -> zeroext in C ABI */
    bool is_signext;           /* narrow signed int -> signext in C ABI */
    bool is_sysv_two_eb;       /* SysV AMD64 2-eightbyte struct { eb0, eb1 } at offsets 0 and 8 */
    LLVMTypeRef eb_tys[2];     /* Used when is_sysv_two_eb */
} IrAbiArgInfo;

typedef struct IrAbiFnSig {
    unsigned llvm_call_conv;
    bool is_default_cc;
    IrAbiArgInfo ret;
    IrAbiArgInfo *params;      /* Length = param_count */
    size_t param_count;
    LLVMTypeRef llvm_fn_type;
    bool has_sret;
} IrAbiFnSig;

/* ========================================================================= */
/* Per-module IR lowering context                                            */
/* ========================================================================= */
typedef struct IrContext {
    const SemanticProgram *program;
    const IrEmitOptions *options;
    Arena *result_arena;
    Arena *scratch_arena;
    Arena *type_arena; /* Session-lifetime arena for lowered LLVM types & C ABI sigs */

    LLVMContextRef llvm_ctx;
    LLVMModuleRef module;
    LLVMBuilderRef builder;
    LLVMTargetMachineRef target_machine;
    LLVMTargetDataRef target_data;
    bool has_ssse3;

    LLVMTypeRef i1_ty;
    LLVMTypeRef i8_ty;
    LLVMTypeRef i16_ty;
    LLVMTypeRef i32_ty;
    LLVMTypeRef i64_ty;
    LLVMTypeRef usize_ty;
    LLVMTypeRef f32_ty;
    LLVMTypeRef f64_ty;
    LLVMTypeRef void_ty;
    LLVMTypeRef ptr_ty;

    /* Indexed by SemanticTypeId */
    LLVMTypeRef *llvm_types;
    IrStructFieldMap *struct_maps;
    IrVariantLayoutInfo *variant_info;
    IrAbiFnSig **abi_sigs; /* Cached per SEMANTIC_TYPE_FUNCTION SemanticTypeId */

    /* Indexed by SemanticRodataId (lazy in split-project mode, eager in whole-program mode) */
    LLVMValueRef *rodata_globals;
    uint32_t rodata_emit_count;

    /* Indexed by SemanticGlobalId */
    LLVMValueRef *globals;

    /* Indexed by SemanticFunctionId */
    LLVMValueRef *functions;

    /* Optional whole-program reachability masks (populated iff options->prune_unreachable) */
    bool *fn_reachable;
    bool *global_reachable;
    bool skip_all_decls; /* True when a split module has zero reachable local defs & no runtime hooks */

    /* Runtime trap declarations:
     *   declare void @__ae_trap(ptr, usize) noreturn cold
     *   declare void @__ae_trap_at(ptr, usize, ptr, usize) noreturn cold */
    LLVMValueRef trap_fn;
    LLVMTypeRef trap_fn_ty;
    LLVMValueRef trap_at_fn;
    LLVMTypeRef trap_at_fn_ty;

    /* Cached branch-weight metadata for cold trap / unlikely paths */
    unsigned prof_md_kind_id;
    LLVMValueRef unlikely_branch_md;
    LLVMValueRef likely_branch_md;

    /* Module-local deduplicated trap/aux string cache */
    IrStringCacheVec string_cache;
    AeHashIndex string_cache_index;

    /* Per-module debug info state (populated iff eff_debug_info != NONE && !skip_all_decls) */
    bool emit_debug_info;
    bool di_line_tables_only;
    bool di_finalized;
    bool di_is_optimized;
    LLVMDIBuilderRef di_builder;
    LLVMMetadataRef di_cu;
    LLVMMetadataRef di_default_file;
    IrDiFileVec di_files;
    AeHashIndex di_files_index;
    LLVMMetadataRef *di_types;

    /* Diagnostics */
    IrDiagnosticVec diagnostics;
    bool has_error;
} IrContext;

/* ========================================================================= */
/* ir_util.c (zero-out-degree helpers, linkage & LLVM attr primitives)       */
/* ========================================================================= */
void ir_emit_error(
    IrContext *ctx,
    IrDiagnosticCode code,
    const Source *source,
    Span span,
    const char *detail
);
char *ir_sv_to_cstr(Arena *arena, StringView sv);
bool ir_type_is_signed_int(SemanticTypeKind kind);
bool ir_type_is_unsigned_int(SemanticTypeKind kind);
bool ir_type_is_int(SemanticTypeKind kind);
bool ir_type_is_float(SemanticTypeKind kind);
bool ir_expr_const_bool(const SemanticExpr *e, bool *out_val);
unsigned ir_type_int_bits(const IrContext *ctx, SemanticTypeKind kind);
unsigned ir_align_u(uint64_t align);
bool ir_is_mem_agg(const IrContext *ctx, SemanticTypeId tid);
bool ir_is_split_module(const IrContext *ctx);
bool ir_project_is_local(const IrContext *ctx, uint32_t project_id);
bool ir_fn_is_reachable(const IrContext *ctx, SemanticFunctionId fid);
bool ir_global_is_reachable(const IrContext *ctx, SemanticGlobalId gid);
void ir_apply_linkage_and_vis(
    IrContext *ctx,
    LLVMValueRef gv_or_fn,
    SemanticLinkage linkage,
    bool is_entry_project,
    bool is_definition
);
IrDebugInfoLevel ir_effective_debug_info_level(const SemanticProgram *prog, IrDebugInfoLevel req);
void ir_add_fn_nounwind(IrContext *ctx, LLVMValueRef fn);
void ir_add_fn_unwind_attrs(IrContext *ctx, LLVMValueRef fn);
void ir_add_call_nounwind(IrContext *ctx, LLVMValueRef call_inst);
void ir_emit_memcpy_typed(
    IrContext *ctx,
    LLVMValueRef dst_ptr,
    unsigned dst_align,
    LLVMValueRef src_ptr,
    unsigned src_align,
    uint64_t size
);

/* ========================================================================= */
/* ir_reach.c (whole-program HIR BFS reachability pruning)                   */
/* ========================================================================= */
void ir_compute_reachability_masks(
    const SemanticProgram *prog,
    Arena *arena,
    bool emit_entry_wrapper_any,
    bool emit_trap_runtime_any,
    bool emit_test_runner_any,
    bool **out_fn_reachable,
    bool **out_global_reachable
);
bool ir_compute_module_skip_all_decls(const IrContext *ctx);

/* ========================================================================= */
/* ir_types.c                                                                */
/* ========================================================================= */
bool ir_lower_types(IrContext *ctx);
LLVMTypeRef ir_get_llvm_type(const IrContext *ctx, SemanticTypeId tid);

/* ========================================================================= */
/* ir_abi.c                                                                  */
/* ========================================================================= */
unsigned ir_abi_default_call_conv(const IrContext *ctx);
const IrAbiFnSig *ir_abi_get_fn_sig(IrContext *ctx, SemanticTypeId func_tid);
char *ir_abi_llvm_func_name(IrContext *ctx, StringView link_name, const IrAbiFnSig *sig);
void ir_abi_apply_fn_attrs(IrContext *ctx, LLVMValueRef fn, const IrAbiFnSig *sig, bool is_guaranteed_noreturn);
void ir_abi_apply_call_attrs(IrContext *ctx, LLVMValueRef call_inst, const IrAbiFnSig *sig, bool is_guaranteed_noreturn);
void ir_emit_lifetime_start(IrContext *ctx, LLVMValueRef alloca_ptr, uint64_t size);
void ir_emit_lifetime_end(IrContext *ctx, LLVMValueRef alloca_ptr, uint64_t size);
LLVMValueRef ir_abi_create_entry_alloca(
    IrContext *ctx,
    LLVMValueRef fn,
    LLVMTypeRef ty,
    unsigned align,
    const char *name
);
LLVMValueRef ir_abi_pack_value(
    IrContext *ctx,
    LLVMValueRef fn,
    const IrAbiArgInfo *info,
    LLVMValueRef orig_val
);
LLVMValueRef ir_abi_unpack_value(
    IrContext *ctx,
    LLVMValueRef fn,
    const IrAbiArgInfo *info,
    LLVMValueRef passed_val
);

/* ========================================================================= */
/* ir_const.c                                                                */
/* ========================================================================= */
LLVMValueRef ir_get_rodata_global(IrContext *ctx, SemanticRodataId rid);
LLVMValueRef ir_get_or_create_string_global(IrContext *ctx, StringView bytes);
bool ir_declare_globals(IrContext *ctx);
bool ir_init_globals(IrContext *ctx);
LLVMValueRef ir_lower_const_value(IrContext *ctx, const SemanticConstValue *cv);

/* ========================================================================= */
/* ir_debug.c                                                                */
/* ========================================================================= */
void ir_debug_init(IrContext *ctx, bool is_optimized);
void ir_debug_finalize(IrContext *ctx);
void ir_debug_dispose(IrContext *ctx);
LLVMMetadataRef ir_debug_get_file(IrContext *ctx, const Source *source);
LLVMMetadataRef ir_debug_get_type(IrContext *ctx, SemanticTypeId tid);
void ir_debug_emit_global(IrContext *ctx, const SemanticGlobal *g, LLVMValueRef gv);
LLVMMetadataRef ir_debug_begin_function(
    IrContext *ctx,
    const SemanticFunction *fn,
    LLVMValueRef llvm_fn,
    LLVMMetadataRef *out_di_file
);
LLVMMetadataRef ir_debug_create_lexical_block(
    IrContext *ctx,
    LLVMMetadataRef parent_scope,
    LLVMMetadataRef di_file,
    const Source *source,
    Span span
);
void ir_debug_set_location(
    IrContext *ctx,
    LLVMMetadataRef scope,
    const Source *source,
    Span span
);
void ir_debug_clear_location(IrContext *ctx);
void ir_debug_declare_param(
    IrContext *ctx,
    LLVMMetadataRef fn_scope,
    LLVMMetadataRef di_file,
    const Source *source,
    const SemanticLocal *param,
    unsigned arg_no_1based,
    LLVMValueRef val_or_storage,
    bool is_alloca_or_byval,
    bool is_indirect_ptr
);
void ir_debug_declare_local(
    IrContext *ctx,
    LLVMMetadataRef scope,
    LLVMMetadataRef di_file,
    const Source *source,
    const SemanticLocal *local,
    SemanticTypeId di_type_id,
    LLVMValueRef val_or_storage,
    bool is_alloca
);

/* ========================================================================= */
/* ir_runtime.c (trap hooks, @entry wrapper, trap runtime & test runner)     */
/* ========================================================================= */
void ir_ensure_trap_decl(IrContext *ctx);
void ir_ensure_trap_at_decl(IrContext *ctx);
void ir_mark_branch_unlikely(IrContext *ctx, LLVMValueRef br_inst);
void ir_mark_branch_likely(IrContext *ctx, LLVMValueRef br_inst);
void ir_emit_direct_trap_call(
    IrContext *ctx,
    const Source *source,
    StringView qualified_name,
    LLVMValueRef msg_ptr,
    LLVMValueRef msg_len,
    Span span
);
void ir_emit_trap_with_reason(
    IrContext *ctx,
    const Source *source,
    StringView qualified_name,
    const char *reason,
    Span span
);
bool ir_emit_entry_wrapper(IrContext *ctx);
bool ir_emit_trap_runtime(IrContext *ctx);
bool ir_emit_test_runner(IrContext *ctx);

/* ========================================================================= */
/* ir_simd.c (Simd$[T, N] & SimdMask$[T, N] intrinsic lowering)              */
/* ========================================================================= */
bool ir_lower_simd_intrinsic(
    IrContext *ctx,
    const SemanticFunction *fn,
    LLVMValueRef llvm_fn
);

/* ========================================================================= */
/* ir_intrinsic.c (core/math/memory/atomic @intrinsic lowering)              */
/* ========================================================================= */
bool ir_lower_intrinsic_function(
    IrContext *ctx,
    const SemanticFunction *fn,
    LLVMValueRef llvm_fn
);

/* ========================================================================= */
/* ir_codegen.c (function declarations & HIR body/expr/stmt lowering)        */
/* ========================================================================= */
bool ir_declare_functions(IrContext *ctx);
bool ir_lower_functions(IrContext *ctx);

/* ========================================================================= */
/* ir_tools_llvm.cpp / ir_tools_stub.c helpers                               */
/* ========================================================================= */
bool ir_llvm_is_cpu_valid(const char *triple, const char *cpu);
uint64_t ir_llvm_query_feature_mask(
    const char *triple,
    const char *cpu,
    const char *features,
    SemanticArch arch
);

#endif
