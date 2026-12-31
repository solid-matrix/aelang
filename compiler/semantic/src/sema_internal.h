#ifndef AE_SEMANTIC_INTERNAL_H
#define AE_SEMANTIC_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ae/common/hash_table.h>
#include <ae/common/vector.h>
#include <ae/semantic/semantic.h>

static inline void *ae_arena_alloc(Arena *arena, size_t size, size_t align) {
    (void)align;
    return ae_arena_malloc(arena, size == 0 ? 1u : size);
}

static inline StringView ae_string_view_make(const uint8_t *data, size_t length) {
    if (length == 0 || data == NULL) {
        StringView empty = {NULL, 0};
        return empty;
    }
    StringView sv = {data, length};
    return sv;
}

static inline StringView ae_string_view_clone(Arena *arena, StringView sv) {
    if (sv.length == 0 || sv.data == NULL) {
        StringView empty = {NULL, 0};
        return empty;
    }
    uint8_t *copy = (uint8_t *)ae_arena_memdup(arena, sv.data, sv.length);
    StringView out = {copy, sv.length};
    return out;
}

#define SEMA_SYM_TYPE_BIT       0x80000000u
#define SEMA_MAX_INSTANTIATIONS 4096u
#define SEMA_MAX_INST_DEPTH     128u

static inline bool sema_tid_is_valid(SemanticTypeId tid) {
    return tid != SEMANTIC_INVALID_ID;
}

static inline bool sema_tid_is_symbolic(SemanticTypeId tid) {
    return tid != SEMANTIC_INVALID_ID && (tid & SEMA_SYM_TYPE_BIT) != 0u;
}

static inline uint32_t sema_tid_sym_index(SemanticTypeId tid) {
    return tid & ~SEMA_SYM_TYPE_BIT;
}

static inline SemanticTypeId sema_make_sym_tid(uint32_t idx) {
    return SEMA_SYM_TYPE_BIT | idx;
}

typedef enum SemaVisibility {
    SEMA_VIS_INTERNAL = 0,
    SEMA_VIS_PUBLIC = 1,
} SemaVisibility;

typedef struct SemaParsedAnnotations {
    SemaVisibility visibility;
    bool has_visibility;
    bool is_entry;
    bool is_test;
    Span test_span;
    bool expect_trap;
    bool has_expect_trap_msg;
    StringView expect_trap_msg;
    Span expect_trap_span;
    bool is_intrinsic;
    bool is_export;
    bool is_import;
    bool is_static;
    bool is_const;
    bool is_thread_local;
    Span storage_ann_span;
    bool is_cold;
    bool is_noinline;
    Span cold_span;
    Span noinline_span;
    bool has_align;
    const SyntaxNode *align_expr;
    Span align_span;
    uint64_t explicit_align;
    StringView external_symbol;
    Span external_symbol_span;
    bool has_import_lib_key;
    StringView import_lib_key;
    Span import_lib_key_span;
    SemanticLinkage resolved_linkage;
} SemaParsedAnnotations;

static inline bool sema_anns_has_storage(const SemaParsedAnnotations *anns) {
    return anns->is_static || anns->is_const || anns->is_thread_local;
}

static inline SemanticGlobalStorageKind sema_anns_storage_kind(const SemaParsedAnnotations *anns) {
    if (anns->is_const) return SEMANTIC_GLOBAL_STATIC_CONST;
    if (anns->is_thread_local) return SEMANTIC_GLOBAL_THREAD_LOCAL;
    return SEMANTIC_GLOBAL_STATIC_MUT;
}

typedef struct SemaNamespace SemaNamespace;
typedef struct SemaSymbol SemaSymbol;
typedef struct SemaAssocDecl SemaAssocDecl;
typedef struct SemaEvalVal SemaEvalVal;
typedef struct SemaFnCtx SemaFnCtx;

typedef struct SemaGenericArg {
    bool is_const;
    bool is_dependent; /* true only when is_const && symbolic/dependent expr */
    SemanticTypeId type_id;
    uint64_t const_usize;
    const SyntaxNode *const_expr;
} SemaGenericArg;

typedef struct SemaTypeSubst {
    const StringView *param_names;
    const SemaGenericArg *args;
    size_t count;
    const SemaNamespace *expr_ns;
    uint32_t expr_project_id;
    const Source *expr_source;
} SemaTypeSubst;

typedef enum SemaSymTypeKind {
    SEMA_SYMTYPE_PARAM = 0,
    SEMA_SYMTYPE_GENERIC_APP,
    SEMA_SYMTYPE_ARRAY,
    SEMA_SYMTYPE_REFERENCE,
    SEMA_SYMTYPE_FUNCTION,
} SemaSymTypeKind;

typedef struct SemaSymType {
    SemaSymTypeKind kind;
    union {
        struct {
            StringView name;
            uint32_t param_index;
            const SyntaxNode *owner_decl;
        } param;
        struct {
            SemaSymbol *template_sym;
            const SemaGenericArg *args;
            size_t arg_count;
        } generic_app;
        struct {
            SemanticTypeId elem_tid;
            bool has_concrete_len;
            uint64_t concrete_len;
            const SyntaxNode *len_expr;
        } array_info;
        struct {
            SyntaxReferenceModifier modifier;
            SemanticTypeId pointee_tid;
        } ref_info;
        struct {
            const SemanticTypeId *param_tids;
            size_t param_count;
            SemanticCallConv call_conv;
            SemanticReturnKind return_kind;
            SemanticTypeId ret_tid;
        } func_info;
    } data;
} SemaSymType;

typedef enum SemaSymbolKind {
    SEMA_SYM_NAMESPACE = 0,
    SEMA_SYM_TYPE,
    SEMA_SYM_LET,
    SEMA_SYM_FUNC,
} SemaSymbolKind;

AE_VECTOR_DECLARE(SemaAssocDeclPtrVector, sema_assoc_vec, SemaAssocDecl *);
AE_VECTOR_DECLARE(SemaSymbolPtrVector, sema_sym_vec, SemaSymbol *);
AE_VECTOR_DECLARE(SemaNamespacePtrVector, sema_ns_vec, SemaNamespace *);
AE_VECTOR_DECLARE(SemaFuncDeclPtrVector, sema_func_decl_vec, const SyntaxFuncDecl *);
AE_VECTOR_DECLARE(SemaSymTypeVector, sema_symtype_vec, SemaSymType);
AE_VECTOR_DECLARE(SemanticTypeVector, sema_type_vec, SemanticType);
AE_VECTOR_DECLARE(SemanticRodataVector, sema_rodata_vec, SemanticRodata);
AE_VECTOR_DECLARE(SemanticGlobalVector, sema_global_vec, SemanticGlobal);
AE_VECTOR_DECLARE(SemanticFunctionVector, sema_func_vec, SemanticFunction);
AE_VECTOR_DECLARE(SemanticTestCaseVector, sema_test_vec, SemanticTestCase);
AE_VECTOR_DECLARE(SemanticLocalVector, sema_local_vec, SemanticLocal);

struct SemaAssocDecl {
    StringView name;
    SemaVisibility visibility;
    uint32_t project_id;
    uint32_t unit_index;
    SemaNamespace *owner_ns;
    SemaSymbol *owner_type_sym;
    const Source *source;
    Span span;
    const SyntaxNode *ast_decl;
    SemaParsedAnnotations anns;
    bool is_func;
    bool is_generic; /* Owner type is generic OR func itself has generic params */
    bool poisoned;

    /* For non-generic assoc let */
    SemanticTypeId binding_type_id;
    uint8_t eval_state; /* 0=unvisited, 1=visiting, 2=done, 3=failed */
    bool is_storage_obj;
    SemanticGlobalId global_id;
    SemaEvalVal *const_val;

    /* For non-generic assoc func */
    SemanticFunctionId func_id;
    SemanticIntrinsicInfo intrinsic;
    bool sig_resolving;
    bool sig_resolved;
    bool body_checked;
};

struct SemaSymbol {
    SemaSymbolKind kind;
    StringView name;
    SemaVisibility visibility;
    uint32_t project_id;
    uint32_t unit_index;
    SemaNamespace *owner_ns;
    const Source *source;
    Span span;

    const SyntaxNode *ast_decl;
    SemaParsedAnnotations anns;
    bool is_generic;
    bool poisoned;

    /* TYPE */
    SemanticTypeId type_id;
    uint8_t layout_state;      /* 0=unvisited, 1=visiting, 2=done, 3=failed */
    uint8_t value_cycle_state; /* 0=unvisited, 1=visiting, 2=done */
    uint8_t *enum_member_states; /* Per-member 0/1/2/3 eval state for enums */
    SemaVisibility *field_vis; /* Length = fields.count for struct/union */
    size_t field_vis_count;
    SemaAssocDeclPtrVector assoc_decls;
    AeHashIndex assoc_index;

    /* LET */
    SemanticTypeId binding_type_id;
    uint8_t eval_state; /* 0=unvisited, 1=visiting, 2=done, 3=failed */
    bool is_storage_obj;
    bool is_core_bool_const;
    bool core_bool_value;
    SemanticGlobalId global_id;
    SemaEvalVal *const_val;

    /* FUNC */
    SemanticFunctionId func_id;
    SemanticIntrinsicInfo intrinsic;
    bool sig_resolving;
    bool sig_resolved;
    bool body_checked;

    /* NAMESPACE */
    SemaNamespace *child_ns;
};

struct SemaNamespace {
    StringView name;
    StringView full_path; /* "" for root, else "a" or "a::b" */
    uint32_t project_id;
    SemaNamespace *parent;
    SemaSymbolPtrVector symbols;
    AeHashIndex sym_index;
    SemaNamespacePtrVector children;
    AeHashIndex child_index;
    bool has_public_descendant;
};

typedef enum SemaRootEntryKind {
    SEMA_ROOT_OWN_DECL = 0,
    SEMA_ROOT_OWN_SUBNS,
    SEMA_ROOT_DEP_KEY,
    SEMA_ROOT_CORE_DECL,
    SEMA_ROOT_CORE_SUBNS,
} SemaRootEntryKind;

typedef struct SemaRootEntry {
    StringView name;
    SemaRootEntryKind kind;
    uint32_t target_project_id;
    SemaSymbol *sym;
    SemaNamespace *ns;
} SemaRootEntry;

AE_VECTOR_DECLARE(SemaRootEntryVector, sema_root_entry_vec, SemaRootEntry);

typedef struct SemaProject {
    uint32_t project_id;
    const SemanticProjectInput *input;
    SemaNamespace *root_ns;
    SemaRootEntryVector root_table;
    AeHashIndex root_index;
} SemaProject;

/* Compile-time evaluation values */
typedef enum SemaEvalKind {
    SEMA_EVAL_ZERO = 0,
    SEMA_EVAL_BOOL,
    SEMA_EVAL_INT,
    SEMA_EVAL_FLOAT,
    SEMA_EVAL_ADDR,
    SEMA_EVAL_STRUCT,
    SEMA_EVAL_ARRAY,
    SEMA_EVAL_VARIANT,
    SEMA_EVAL_UNION,
} SemaEvalKind;

typedef enum SemaAddrKind {
    SEMA_ADDR_NULL = 0,
    SEMA_ADDR_NUMERIC,
    SEMA_ADDR_RODATA,
    SEMA_ADDR_GLOBAL,
    SEMA_ADDR_FUNC,
} SemaAddrKind;

struct SemaEvalVal {
    SemaEvalKind kind;
    SemanticTypeId type_id;
    bool is_direct_zeroed; /* true only on direct @zeroed(T) before struct/variant copy */
    union {
        bool bool_val;
        uint64_t int_bits;
        struct {
            uint64_t bits;
            bool bits_known; /* false for arithmetic/cross-format NaN */
        } float_val;
        struct {
            SemaAddrKind kind;
            uint64_t target;      /* addr_bits, rodata_id, global_id, or func_id */
            uint64_t byte_offset; /* Used for RODATA and GLOBAL */
        } addr;
        struct {
            SemaEvalVal *items;
            size_t count;
        } seq; /* STRUCT fields or ARRAY elements */
        struct {
            uint32_t case_index;
            SemaEvalVal *payload; /* NULL if payloadless */
        } variant;
        struct {
            bool has_reloc;
            uint32_t reloc_field_index;
            SemaEvalVal *reloc_field_val;
            uint8_t *bytes;
            uint8_t *known_mask; /* 1 = determinate byte, 0 = indeterminate */
            size_t size;
        } union_val;
    } data;
};

/* Generic instantiation caches */
typedef struct SemaGenericTypeInst {
    SemaSymbol *template_sym;
    SemaGenericArg *args;
    size_t arg_count;
    SemanticTypeId concrete_tid;
    uint8_t layout_state; /* 0=unvisited, 1=visiting, 2=done, 3=failed */
} SemaGenericTypeInst;

typedef struct SemaGenericGlobalInst {
    SemaAssocDecl *assoc_decl;
    SemaGenericArg *owner_args;
    size_t owner_arg_count;
    SemanticTypeId binding_type_id;
    bool is_storage_obj;
    SemanticGlobalId global_id;
    SemaEvalVal *const_val;
    uint8_t eval_state;
} SemaGenericGlobalInst;

typedef struct SemaGenericFuncInst {
    const SyntaxFuncDecl *ast_decl;
    uint32_t decl_project_id;
    uint32_t decl_unit_index;
    const SemaNamespace *decl_ns;
    const Source *decl_source;
    const SemaParsedAnnotations *anns;
    SemaSymbol *owner_type_sym; /* NULL if namespace-level generic func */
    SemaGenericArg *args;       /* Owner args followed by func own args */
    size_t owner_arg_count;
    size_t total_arg_count;
    SemanticFunctionId concrete_fid;
    uint32_t inst_depth;
    bool body_checked;
} SemaGenericFuncInst;

typedef struct SemaTypeExpandFrame {
    SemaSymbol *template_sym;
    const SemaGenericArg *args;
    size_t arg_count;
} SemaTypeExpandFrame;

typedef struct SemaCapReq {
    StringView type_param_name;
    SemanticTypeId type_param_tid;
    StringView func_name;
    SemanticTypeId sig_tid; /* SEMANTIC_TYPE_FUNCTION (may be symbolic) */
    const SyntaxCapabilityRequire *ast;
} SemaCapReq;

typedef struct SemaReqCheckFrame {
    SemanticTypeId target_tid;
    StringView func_name;
    SemanticTypeId sig_tid;
} SemaReqCheckFrame;

typedef struct SemaExtSym {
    StringView name;
    bool has_export;
    bool has_import_static;
    bool has_import_dynamic;
    bool is_func;
    const Source *first_source;
    Span first_span;
} SemaExtSym;

typedef struct SemaDiagEntry {
    Diagnostic diag;
    uint32_t stage_order;
    uint32_t project_id;
    uint32_t unit_index;
    uint32_t seq;
} SemaDiagEntry;

AE_VECTOR_DECLARE(SemaGenericTypeInstVector, sema_gtype_inst_vec, SemaGenericTypeInst);
AE_VECTOR_DECLARE(SemaGenericGlobalInstVector, sema_gglobal_inst_vec, SemaGenericGlobalInst);
AE_VECTOR_DECLARE(SemaGenericFuncInstVector, sema_gfunc_inst_vec, SemaGenericFuncInst);
AE_VECTOR_DECLARE(SemaTypeExpandStack, sema_expand_stack, SemaTypeExpandFrame);
AE_VECTOR_DECLARE(SemaReqCheckStack, sema_req_stack, SemaReqCheckFrame);
AE_VECTOR_DECLARE(SemaExtSymVector, sema_ext_sym_vec, SemaExtSym);
AE_VECTOR_DECLARE(SemaDiagEntryVector, sema_diag_entry_vec, SemaDiagEntry);

typedef struct SemaLocalEntry {
    StringView name;
    SemanticLocalId local_id;
    SemanticTypeId type_id;
    SemanticTypeId storage_type_id;
    uint32_t scope_depth;
    bool is_parameter;
    bool is_stack_storage;
    const SyntaxNode *init_ast; /* Non-NULL for non-param, non-storage local let */
    uint8_t const_state;        /* 0=unchecked, 1=visiting, 2=const_ok, 3=generic_dep, 4=runtime_only */
    SemaEvalVal *const_val;
    Span span;
} SemaLocalEntry;

AE_VECTOR_DECLARE(SemaLocalEntryVector, sema_local_entry_vec, SemaLocalEntry);

struct SemaFnCtx {
    uint32_t project_id;
    uint32_t unit_index;
    const SemaNamespace *ns;
    const Source *source;
    const SyntaxFuncDecl *ast_decl;
    SemanticFunctionId func_id;
    StringView qualified_name;
    SemanticReturnKind return_kind;
    SemanticTypeId return_type_id;
    bool is_def_check;
    bool in_defer;
    bool in_unreachable_region;
    uint32_t scope_depth;
    uint32_t loop_depth;
    uint32_t defer_loop_base;
    const SemaTypeSubst *subst;
    const SemaCapReq *cap_reqs;
    size_t cap_req_count;
    SemaLocalEntryVector scope_locals;
    AeHashIndex scope_local_index;
    SemanticLocalVector hir_locals;
};

typedef struct SemaTypeOrigin {
    SemanticTypeId tid;
    SemaSymbol *sym; /* Original nominal type symbol (template or non-generic) */
    uint32_t generic_inst_index; /* UINT32_MAX if non-generic */
} SemaTypeOrigin;

AE_VECTOR_DECLARE(SemaTypeOriginVector, sema_type_origin_vec, SemaTypeOrigin);

typedef struct SemaPendingCAbiCheck {
    SemanticTypeId func_tid;
    uint32_t project_id;
    uint32_t unit_index;
    const Source *source;
    Span span;
} SemaPendingCAbiCheck;

AE_VECTOR_DECLARE(SemaPendingCAbiCheckVector, sema_pending_cabi_vec, SemaPendingCAbiCheck);

typedef struct SemaPendingGInstLayout {
    uint32_t ginst_idx;
    uint32_t use_project_id;
    uint32_t use_unit_index;
    const Source *use_source;
    Span use_span;
} SemaPendingGInstLayout;

AE_VECTOR_DECLARE(SemaPendingGInstLayoutVector, sema_pending_ginst_vec, SemaPendingGInstLayout);

typedef struct SemaContext {
    const SemanticInput *input;
    const SemanticOptions *options;
    SemanticTargetLayout target;
    uint64_t target_feature_mask;
    Arena *result_arena;
    Arena *scratch;

    SemaProject *projects;
    uint32_t project_count;
    uint32_t core_project_id;
    uint32_t entry_project_id;

    uint32_t current_stage;
    uint32_t diag_seq;
    SemaDiagEntryVector diagnostics;
    size_t error_count;

    SemanticTypeVector types;
    AeHashIndex type_intern_index;
    SemaTypeOriginVector type_origins;
    AeHashIndex type_origin_index;
    SemaSymTypeVector sym_types;
    AeHashIndex sym_type_index;
    SemanticRodataVector rodata;
    AeHashIndex rodata_index;
    SemanticGlobalVector globals;
    SemanticFunctionVector functions;
    SemaSymbolPtrVector test_syms;
    SemanticTestCaseVector tests;

    SemaGenericTypeInstVector gtype_insts;
    AeHashIndex gtype_inst_index;
    SemaGenericGlobalInstVector gglobal_insts;
    AeHashIndex gglobal_inst_index;
    SemaGenericFuncInstVector gfunc_insts;
    AeHashIndex gfunc_inst_index;
    SemaFuncDeclPtrVector failed_generic_decls;
    AeHashIndex failed_generic_decl_index;
    SemaTypeExpandStack type_expand_stack;
    SemaReqCheckStack req_check_stack;
    uint32_t inst_depth;

    SemaExtSymVector ext_syms;
    AeHashIndex ext_sym_index;
    SemaPendingCAbiCheckVector pending_cabi;
    SemaPendingGInstLayoutVector pending_ginst_layouts;
    uint32_t ref_type_depth;
    uint32_t layout_active_depth;
    bool stage2_layouts_done;

    SemanticCoreTypes core_types;
    SemaSymbol *core_status_sym;
    SemaSymbol *core_view_sym;
    SemaSymbol *core_string_sym;
    SemaSymbol *core_trap_sym;
    SemaSymbol *core_simd_sym;
    SemaSymbol *core_simd_mask_sym;
    SemaSymbol *core_prim_syms[13]; /* Indexed by SemanticTypeKind 0..12 */
    /* Pure-ae software fallback SemanticFunctionIds: 0=sqrt, 1=fma, 2=floor, 3=ceil, 4=trunc, 5=round_even */
    SemanticFunctionId core_f32_soft[6];
    SemanticFunctionId core_f64_soft[6];

    bool has_entry;
    SemanticFunctionId entry_func_id;
    uint32_t entry_count;
} SemaContext;

/* ========================================================================= */
/* target.c                                                                  */
/* ========================================================================= */
bool sema_resolve_target_layout(SemanticTarget target, SemanticTargetLayout *out_layout);
bool sema_target_supports_atomic(const SemanticTargetLayout *layout, uint64_t type_size);

/* ========================================================================= */
/* sema_util.c (diagnostics, literal decoding & symbol/location naming)      */
/* ========================================================================= */
void sema_emit_error(
    SemaContext *ctx,
    SemanticDiagnosticCode code,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span
);
void sema_emit_error_msg(
    SemaContext *ctx,
    SemanticDiagnosticCode code,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    const char *message
);
void sema_emit_info(
    SemaContext *ctx,
    SemanticDiagnosticCode code,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span
);
StringView sema_arena_printf(Arena *arena, const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
;
bool sema_decode_string_literal(
    Arena *arena,
    StringView raw_lit,
    StringView *out_bytes
);
bool sema_decode_byte_literal(StringView raw_lit, uint8_t *out_byte);
bool sema_decode_rune_literal(StringView raw_lit, uint32_t *out_scalar);
StringView sema_make_qualified_name(
    Arena *arena,
    const SemaNamespace *ns,
    const SemaSymbol *owner_type_sym,
    StringView decl_name
);
StringView sema_make_internal_link_name(
    SemaContext *ctx,
    uint32_t project_id,
    const SemaNamespace *ns,
    const SemaSymbol *owner_type_sym,
    StringView decl_name,
    const SemaGenericArg *args,
    size_t arg_count
);
StringView sema_format_location_string(
    Arena *arena,
    const Source *source,
    Span span,
    StringView qualified_name,
    StringView prefix_msg,
    bool has_prefix
);

/* ========================================================================= */
/* scope.c (Stage 1: namespaces, symbols, annotations & lookup)              */
/* ========================================================================= */
void sema_stage1_collect(SemaContext *ctx);
bool sema_parse_annotations(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    SyntaxNodeSlice anns,
    int target_kind, /* 0=type, 1=let, 2=func, 3=field, 4=case/member/param */
    bool is_associated,
    bool is_complete_struct_or_union,
    SemaVisibility default_vis,
    SemaParsedAnnotations *out
);
bool sema_parse_call_conv(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    const SyntaxIdentifier *cc_id,
    SemanticCallConv *out_cc
);
bool sema_check_no_shadowing(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const SemaFnCtx *fn_ctx,
    const Source *source,
    StringView name,
    Span span
);
SemaSymbol *sema_lookup_in_ns(const SemaNamespace *ns, StringView name);
SemaNamespace *sema_lookup_child_ns(const SemaNamespace *ns, StringView name);
const SemaRootEntry *sema_lookup_root(const SemaProject *proj, StringView name);
SemaAssocDecl *sema_find_assoc_decl(const SemaSymbol *type_sym, StringView name);
bool sema_symbol_visible_from(const SemaSymbol *sym, uint32_t from_project_id);
bool sema_assoc_visible_from(const SemaAssocDecl *ad, uint32_t from_project_id);
bool sema_resolve_named_head(
    SemaContext *ctx,
    uint32_t project_id,
    const SemaNamespace *ns,
    const SemaFnCtx *fn_ctx,
    StringView name,
    SemaSymbol **out_sym,
    SemaNamespace **out_ns,
    SemanticTypeId *out_param_tid,
    bool *out_is_const_param,
    uint64_t *out_const_param_val,
    const SyntaxNode **out_const_param_expr,
    SemaLocalEntry **out_local
);

/* ========================================================================= */
/* type_pool.c (type pool, interning, predicates & structural equality)      */
/* ========================================================================= */
const SemanticType *sema_get_type(const SemaContext *ctx, SemanticTypeId tid);
const SemaSymType *sema_get_sym_type(const SemaContext *ctx, SemanticTypeId tid);
void sema_register_type_origin(SemaContext *ctx, SemanticTypeId tid, SemaSymbol *sym, uint32_t ginst);
SemaSymbol *sema_type_origin_sym(const SemaContext *ctx, SemanticTypeId tid, uint32_t *out_ginst);
bool sema_type_is_integer(const SemaContext *ctx, SemanticTypeId tid);
bool sema_type_is_signed_int(const SemaContext *ctx, SemanticTypeId tid);
bool sema_type_is_unsigned_int(const SemaContext *ctx, SemanticTypeId tid);
bool sema_type_is_float(const SemaContext *ctx, SemanticTypeId tid);
bool sema_type_is_scalar(const SemaContext *ctx, SemanticTypeId tid);
bool sema_type_is_ref(const SemaContext *ctx, SemanticTypeId tid);
bool sema_type_is_complete(const SemaContext *ctx, SemanticTypeId tid);
uint64_t sema_type_int_bit_width(const SemaContext *ctx, SemanticTypeId tid);
uint64_t sema_type_int_mask(const SemaContext *ctx, SemanticTypeId tid);
bool sema_ref_can_narrow(SyntaxReferenceModifier from, SyntaxReferenceModifier to);
bool sema_unpack_ref_type(
    const SemaContext *ctx,
    SemanticTypeId tid,
    SyntaxReferenceModifier *out_mod,
    SemanticTypeId *out_pointee
);
bool sema_unpack_array_type(
    const SemaContext *ctx,
    SemanticTypeId tid,
    SemanticTypeId *out_elem,
    bool *out_has_len,
    uint64_t *out_len
);
bool sema_unpack_func_type(
    const SemaContext *ctx,
    SemanticTypeId tid,
    const SemanticTypeId **out_params,
    size_t *out_param_count,
    SemanticCallConv *out_cc,
    SemanticReturnKind *out_ret_kind,
    SemanticTypeId *out_ret_tid
);
bool sema_unpack_generic_nominal(
    const SemaContext *ctx,
    SemanticTypeId tid,
    SemaSymbol **out_sym,
    const SemaGenericArg **out_args,
    size_t *out_count
);
bool sema_types_equal(const SemaContext *ctx, SemanticTypeId a, SemanticTypeId b, bool def_mode);
bool sema_type_assignable(const SemaContext *ctx, SemanticTypeId src, SemanticTypeId dst, bool def_mode);
SemanticTypeId sema_intern_ref(
    SemaContext *ctx,
    SyntaxReferenceModifier mod,
    SemanticTypeId pointee
);
SemanticTypeId sema_intern_array(
    SemaContext *ctx,
    SemanticTypeId elem_tid,
    uint64_t length,
    const Source *src,
    uint32_t project_id,
    uint32_t unit_index,
    Span span
);
SemanticTypeId sema_intern_sym_array(
    SemaContext *ctx,
    SemanticTypeId elem_tid,
    const SyntaxNode *len_expr
);
SemanticTypeId sema_intern_func(
    SemaContext *ctx,
    const SemanticTypeId *params,
    size_t param_count,
    SemanticCallConv cc,
    SemanticReturnKind ret_kind,
    SemanticTypeId ret_tid
);
SemanticTypeId sema_intern_sym_param(
    SemaContext *ctx,
    StringView name,
    uint32_t param_index,
    const SyntaxNode *owner_decl
);
SemanticTypeId sema_intern_sym_generic_app(
    SemaContext *ctx,
    SemaSymbol *template_sym,
    const SemaGenericArg *args,
    size_t arg_count
);

/* ========================================================================= */
/* type_layout.c (Stage 2: type resolution, layout & member visibility)      */
/* ========================================================================= */
void sema_stage2_types_and_core(SemaContext *ctx);
SemanticTypeId sema_resolve_type(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *node,
    bool allow_incomplete,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx
);
bool sema_compute_non_generic_type_layout(SemaContext *ctx, SemaSymbol *sym);
bool sema_compute_generic_inst_layout(
    SemaContext *ctx,
    uint32_t ginst_idx,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
);
bool sema_ensure_type_layout_ready(
    SemaContext *ctx,
    SemanticTypeId tid,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
);
bool sema_resolve_non_generic_func_sig(SemaContext *ctx, SemaSymbol *sym);
bool sema_resolve_non_generic_assoc_func_sig(SemaContext *ctx, SemaSymbol *owner_sym, SemaAssocDecl *ad);
void sema_check_bodyless_func_params(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxFuncDecl *fd,
    const SemaTypeSubst *subst
);
bool sema_flush_pending_ginst_layouts(SemaContext *ctx);
bool sema_check_public_type_exposure(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    SemanticTypeId tid
);
bool sema_field_visible_from(
    const SemaContext *ctx,
    SemanticTypeId tid,
    size_t field_idx,
    uint32_t from_project_id
);
bool sema_lookup_record_field(
    SemaContext *ctx,
    SemanticTypeId tid,
    StringView field_name,
    uint32_t *out_index,
    SemanticTypeId *out_field_tid,
    SemaVisibility *out_vis,
    uint32_t *out_owner_project_id
);
bool sema_variant_case_count(
    const SemaContext *ctx,
    SemanticTypeId tid,
    size_t *out_count
);
bool sema_lookup_variant_case(
    SemaContext *ctx,
    SemanticTypeId tid,
    StringView case_name,
    uint32_t *out_index,
    SemanticTypeId *out_payload_tid,
    uint64_t *out_tag_val
);

/* ========================================================================= */
/* const_repr.c (literal parsing, rodata, byte serialization & HIR lowering) */
/* ========================================================================= */
bool sema_parse_int_literal(
    SemaContext *ctx,
    StringView raw,
    bool negate_literal,
    SemanticTypeId *out_tid,
    uint64_t *out_bits
);
bool sema_parse_float_literal(
    SemaContext *ctx,
    StringView raw,
    SemanticTypeId *out_tid,
    uint64_t *out_bits
);
bool sema_eval_is_direct_zeroed(const SyntaxNode *expr);
SemanticRodataId sema_intern_rodata(SemaContext *ctx, StringView bytes);
bool sema_eval_has_reloc(const SemaEvalVal *v);
SemaEvalVal sema_eval_make_zero(SemaContext *ctx, SemanticTypeId tid);
SemaEvalVal sema_eval_copy_value(SemaContext *ctx, SemaEvalVal v);
SemaEvalVal sema_eval_make_string_const(
    SemaContext *ctx,
    SemanticTypeId struct_tid,
    StringView bytes
);
bool sema_eval_serialize_bytes(
    const SemaContext *ctx,
    const SemaEvalVal *v,
    uint8_t *bytes,
    uint8_t *known
);
bool sema_eval_deserialize_bytes(
    SemaContext *ctx,
    SemanticTypeId dst_tid,
    const uint8_t *bytes,
    const uint8_t *known,
    SemaEvalVal *out_val
);
SemanticConstValue sema_eval_to_hir_const(SemaContext *ctx, const SemaEvalVal *v);

/* ========================================================================= */
/* builtins.c (unified pure compile-time query builtins)                     */
/* ========================================================================= */
typedef enum SemaQueryBuiltinStatus {
    SEMA_QUERY_BUILTIN_NONE = 0,
    SEMA_QUERY_BUILTIN_OK = 1,
    SEMA_QUERY_BUILTIN_ERROR = 2,
} SemaQueryBuiltinStatus;

SemaQueryBuiltinStatus sema_try_eval_query_builtin(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxBuiltinExpr *be,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx,
    bool materialize_value,
    SemaEvalVal *out_val,
    bool *out_is_dependent
);

/* ========================================================================= */
/* const_eval.c (Stage 3 & compile-time evaluation)                          */
/* ========================================================================= */
void sema_stage3_consts_and_ffi(SemaContext *ctx);
bool sema_eval_const_expr(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *expr,
    bool allow_reloc,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx,
    SemaEvalVal *out_val,
    bool *out_is_dependent /* non-NULL in def-check mode */
);
bool sema_eval_usize_const(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *expr,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx,
    uint64_t *out_val,
    bool *out_is_dependent
);
bool sema_eval_symbol_let(SemaContext *ctx, SemaSymbol *sym);
bool sema_eval_assoc_let(SemaContext *ctx, SemaAssocDecl *ad);

/* ========================================================================= */
/* core_contract.c (core built-in & @intrinsic signature verification)       */
/* ========================================================================= */
void sema_verify_core_contract(SemaContext *ctx);
bool sema_classify_core_intrinsic_func(
    SemaContext *ctx,
    const SemaNamespace *ns,
    const SemaSymbol *owner_type_sym,
    StringView func_name,
    const SyntaxFuncDecl *decl,
    SemanticIntrinsicInfo *out_info
);

/* ========================================================================= */
/* ffi.c (FFI symbols, C ABI, target atomics & Stage 6 @entry/link names)    */
/* ========================================================================= */
bool sema_check_ffi_decl(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    Span span,
    const SemaParsedAnnotations *anns,
    bool is_func,
    bool is_generic,
    bool is_associated,
    SemanticCallConv call_conv,
    SemanticTypeId decl_tid,
    const SyntaxNode *body_or_init,
    bool is_var_storage,
    SemanticLinkage *out_linkage
);
bool sema_check_c_abi_func_type(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    SemanticTypeId func_tid
);
bool sema_check_target_atomic_use(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    const SemanticIntrinsicInfo *info
);
void sema_stage6_entry_and_freeze(SemaContext *ctx, SemanticProgram *out_prog);

/* ========================================================================= */
/* generics.c (Stage 4 def-check & Stage 5 monomorphization)                 */
/* ========================================================================= */
void sema_stage4_generic_def_checks(SemaContext *ctx);
void sema_drain_generic_func_worklist(SemaContext *ctx);
bool sema_resolve_generic_args_list(
    SemaContext *ctx,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const SemaNamespace *use_ns,
    const Source *use_source,
    Span use_span,
    SyntaxNodeSlice param_decls,
    SyntaxNodeSlice arg_nodes,
    const SemaTypeSubst *use_subst,
    SemaFnCtx *fn_ctx,
    SemaGenericArg *out_args,
    bool *out_any_symbolic
);
SemanticTypeId sema_instantiate_generic_type(
    SemaContext *ctx,
    SemaSymbol *template_sym,
    const SemaGenericArg *args,
    size_t arg_count,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
);
SemanticFunctionId sema_instantiate_func(
    SemaContext *ctx,
    uint32_t decl_project_id,
    uint32_t decl_unit_index,
    const SemaNamespace *decl_ns,
    const Source *decl_source,
    const SyntaxFuncDecl *decl,
    const SemaParsedAnnotations *anns,
    SemaSymbol *owner_type_sym,
    const SemaGenericArg *owner_args,
    size_t owner_arg_count,
    const SemaGenericArg *func_args,
    size_t func_arg_count,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span,
    const SemaFnCtx *caller_ctx
);
SemaGenericGlobalInst *sema_instantiate_assoc_let(
    SemaContext *ctx,
    SemaAssocDecl *assoc_decl,
    const SemaGenericArg *owner_args,
    size_t owner_arg_count,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
);
bool sema_check_require_clauses(
    SemaContext *ctx,
    uint32_t decl_project_id,
    uint32_t decl_unit_index,
    const SemaNamespace *decl_ns,
    const Source *decl_source,
    SyntaxNodeSlice clauses,
    const SemaTypeSubst *subst,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span,
    const SemaFnCtx *caller_ctx,
    bool def_mode
);

/* ========================================================================= */
/* check_expr.c & check_stmt.c (Stage 5 body checking & HIR building)        */
/* ========================================================================= */
void sema_stage5_check_bodies(SemaContext *ctx);
void sema_check_func_body(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxFuncDecl *decl,
    SemaSymbol *owner_type_sym,
    SemanticFunctionId fid,
    const SemaTypeSubst *subst,
    const SemaCapReq *cap_reqs,
    size_t cap_req_count,
    bool is_def_check
);
const SemanticExpr *sema_check_expr(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxNode *node,
    SemanticTypeId *out_tid,
    bool allow_void_or_never
);
const SemanticExpr *sema_check_call_stmt(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxCallExpr *call,
    bool *out_is_never
);
const SemanticExpr *sema_check_method_call_stmt(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxMethodCallExpr *call,
    bool *out_is_never
);
const SemanticExpr *sema_coerce_expr(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SemanticExpr *expr,
    SemanticTypeId src_tid,
    SemanticTypeId dst_tid,
    Span span
);
const SemanticStmt *sema_check_block(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxBlockStmt *block,
    bool *out_has_normal_succ
);
const SemanticStmt *sema_check_stmt(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxNode *node,
    bool *out_has_normal_succ
);

#endif
