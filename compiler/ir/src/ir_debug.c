#include "ir_internal.h"

#include <stdio.h>
#include <string.h>

AE_VECTOR_DEFINE(IrDiFileVec, ir_di_file_vec, IrDiFileEntry)

/* Standard DWARF 4 constants (not exposed as enum in llvm-c/DebugInfo.h) */
#define AE_DW_ATE_BOOLEAN 0x02u
#define AE_DW_ATE_FLOAT   0x04u
#define AE_DW_ATE_SIGNED  0x05u
#define AE_DW_ATE_UNSIGNED 0x07u

#define AE_DW_TAG_STRUCTURE_TYPE 0x13u
#define AE_DW_TAG_UNION_TYPE     0x17u

#define AE_DW_OP_DEREF 0x06u

static uint32_t align_to_bits(uint64_t align_bytes) {
    uint64_t bits = (align_bytes > 0u ? align_bytes : 1u) * 8u;
    return bits > UINT32_MAX ? UINT32_MAX : (uint32_t)bits;
}

static SourceLocation resolve_span_loc(const Source *source, Span span) {
    SourceLocation loc = {1, 1};
    if (source != NULL) {
        (void)ae_source_get_location(source, span.begin, &loc);
        if (loc.line == 0u) loc.line = 1u;
        if (loc.column == 0u) loc.column = 1u;
    }
    return loc;
}

static uint64_t hash_source_ptr(const Source *source) {
    return ae_hash_ptr(AE_FNV1A_64_OFFSET, source);
}

static bool di_file_eq_source(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const IrContext *ctx = (const IrContext *)eq_ctx;
    const Source *const *src_ptr = (const Source *const *)key;
    return ctx->di_files.data[existing_idx].source == *src_ptr;
}

static LLVMMetadataRef create_file_from_path(IrContext *ctx, const char *raw_path) {
    if (raw_path == NULL || raw_path[0] == '\0') {
        const char *fallback = "ae_module.ae";
        return LLVMDIBuilderCreateFile(ctx->di_builder, fallback, strlen(fallback), ".", 1u);
    }

    size_t len = strlen(raw_path);
    char *norm = (char *)ae_arena_calloc(ctx->scratch_arena, len + 1u, 1u);
    for (size_t i = 0u; i < len; ++i) {
        norm[i] = (raw_path[i] == '\\') ? '/' : raw_path[i];
    }
    norm[len] = '\0';

    while (len > 1u && norm[len - 1u] == '/') {
        norm[--len] = '\0';
    }

    const char *base = norm;
    while (len >= 2u && base[0] == '.' && base[1] == '/') {
        base += 2;
        len -= 2u;
    }

    const char *slash = strrchr(base, '/');
    const char *fname = base;
    size_t flen = len;
    const char *dir = ".";
    size_t dlen = 1u;

    if (slash != NULL) {
        size_t sep = (size_t)(slash - base);
        if (sep == 0u) {
            dir = "/";
            dlen = 1u;
        } else {
            dir = base;
            dlen = sep;
        }
        fname = slash + 1;
        flen = len - sep - 1u;
    }

    if (flen == 0u) {
        fname = "ae_module.ae";
        flen = strlen(fname);
    }

    return LLVMDIBuilderCreateFile(ctx->di_builder, fname, flen, dir, dlen);
}

LLVMMetadataRef ir_debug_get_file(IrContext *ctx, const Source *source) {
    if (!ctx->emit_debug_info || ctx->di_builder == NULL) return NULL;
    const char *dpath = ae_source_display_path(source);
    if (dpath == NULL || dpath[0] == '\0') {
        return ctx->di_default_file;
    }

    uint64_t h = hash_source_ptr(source);
    uint32_t found = ae_hash_index_find(&ctx->di_files_index, h, &source, di_file_eq_source, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return ctx->di_files.data[found].di_file;
    }

    LLVMMetadataRef df = create_file_from_path(ctx, dpath);
    uint32_t idx = (uint32_t)ctx->di_files.count;
    IrDiFileEntry entry = {source, df};
    ir_di_file_vec_push(&ctx->di_files, entry);
    ae_hash_index_insert_unique(&ctx->di_files_index, h, idx);
    return df;
}

static const Source *find_primary_module_source(const IrContext *ctx) {
    const SemanticProgram *prog = ctx->program;
    for (size_t i = 0u; i < prog->functions.count; ++i) {
        if (!ir_fn_is_reachable(ctx, (SemanticFunctionId)i)) continue;
        const SemanticFunction *fn = &prog->functions.data[i];
        if (fn->body != NULL &&
            ir_project_is_local(ctx, fn->project_id) &&
            fn->source != NULL &&
            fn->source->path != NULL &&
            fn->source->path[0] != '\0') {
            return fn->source;
        }
    }
    for (size_t i = 0u; i < prog->globals.count; ++i) {
        if (!ir_global_is_reachable(ctx, (SemanticGlobalId)i)) continue;
        const SemanticGlobal *g = &prog->globals.data[i];
        if (g->has_initializer &&
            g->storage_kind != SEMANTIC_GLOBAL_EXTERNAL &&
            ir_project_is_local(ctx, g->project_id) &&
            g->source != NULL &&
            g->source->path != NULL &&
            g->source->path[0] != '\0') {
            return g->source;
        }
    }
    return NULL;
}

void ir_debug_init(IrContext *ctx, bool is_optimized) {
    IrDebugInfoLevel eff = ir_effective_debug_info_level(ctx->program, ctx->options->debug_info);
    if (eff == IR_DEBUG_INFO_NONE || ctx->skip_all_decls) {
        return;
    }

#if defined(AE_LLVM_VERSION_MAJOR) && AE_LLVM_VERSION_MAJOR >= 19
    LLVMSetIsNewDbgInfoFormat(ctx->module, 1);
#endif

    LLVMAddModuleFlag(
        ctx->module,
        LLVMModuleFlagBehaviorWarning,
        "Debug Info Version", 18u,
        LLVMValueAsMetadata(LLVMConstInt(ctx->i32_ty, (uint64_t)LLVMDebugMetadataVersion(), 0))
    );
    LLVMAddModuleFlag(
        ctx->module,
        LLVMModuleFlagBehaviorWarning,
        "uwtable", 7u,
        LLVMValueAsMetadata(LLVMConstInt(ctx->i32_ty, 2u, 0))
    );

    bool is_msvc = (ctx->program->target.target.os == SEMANTIC_OS_WINDOWS &&
                    ctx->program->target.target.abi == SEMANTIC_ABI_MSVC);
    if (is_msvc) {
        LLVMAddModuleFlag(
            ctx->module,
            LLVMModuleFlagBehaviorWarning,
            "CodeView", 8u,
            LLVMValueAsMetadata(LLVMConstInt(ctx->i32_ty, 1u, 0))
        );
    } else {
        LLVMAddModuleFlag(
            ctx->module,
            LLVMModuleFlagBehaviorWarning,
            "Dwarf Version", 13u,
            LLVMValueAsMetadata(LLVMConstInt(ctx->i32_ty, 4u, 0))
        );
    }

    ctx->emit_debug_info = true;
    ctx->di_line_tables_only = (eff == IR_DEBUG_INFO_LINE_TABLES);
    ctx->di_finalized = false;
    ctx->di_is_optimized = is_optimized;
    ctx->di_builder = LLVMCreateDIBuilder(ctx->module);
    ctx->di_files = ir_di_file_vec_make(ctx->scratch_arena);
    ctx->di_files_index = ae_hash_index_make(ctx->scratch_arena);
    if (!ctx->di_line_tables_only && ctx->program->types.count > 0u) {
        ctx->di_types = (LLVMMetadataRef *)ae_arena_calloc(
            ctx->scratch_arena, ctx->program->types.count, sizeof(LLVMMetadataRef)
        );
    }

    const Source *primary_src = find_primary_module_source(ctx);
    if (primary_src != NULL) {
        ctx->di_default_file = ir_debug_get_file(ctx, primary_src);
    } else {
        const char *mname = "ae_module.ae";
        if (ctx->options->module_name.length > 0u) {
            mname = ir_sv_to_cstr(ctx->scratch_arena, ctx->options->module_name);
        }
        ctx->di_default_file = create_file_from_path(ctx, mname);
    }

    /* Anchor DW_AT_comp_dir at "." so every real file's canonical virtual directory
     * (e.g. "src", "@core/src") is preserved explicitly in DWARF .debug_line include_directories
     * rather than collapsed to dir_idx=0. */
    const char *cu_fname = "ae_module.ae";
    if (ctx->options->module_name.length > 0u) {
        cu_fname = ir_sv_to_cstr(ctx->scratch_arena, ctx->options->module_name);
    }
    LLVMMetadataRef cu_root_file = LLVMDIBuilderCreateFile(
        ctx->di_builder, cu_fname, strlen(cu_fname), ".", 1u
    );

    const char *producer = "aelang " AE_VERSION_STRING;
    LLVMDWARFEmissionKind emit_kind = ctx->di_line_tables_only
                                          ? LLVMDWARFEmissionLineTablesOnly
                                          : LLVMDWARFEmissionFull;
    ctx->di_cu = LLVMDIBuilderCreateCompileUnit(
        ctx->di_builder,
        LLVMDWARFSourceLanguageC11,
        cu_root_file,
        producer, strlen(producer),
        is_optimized ? 1 : 0,
        "", 0u,
        0u,
        "", 0u,
        emit_kind,
        0u,
        0,
        0,
        "", 0u,
        "", 0u
    );
}

void ir_debug_finalize(IrContext *ctx) {
    if (ctx->di_builder != NULL && !ctx->di_finalized) {
        LLVMDIBuilderFinalize(ctx->di_builder);
        ctx->di_finalized = true;
    }
}

void ir_debug_dispose(IrContext *ctx) {
    if (ctx->di_builder != NULL) {
        if (!ctx->di_finalized) {
            LLVMDIBuilderFinalize(ctx->di_builder);
            ctx->di_finalized = true;
        }
        LLVMDisposeDIBuilder(ctx->di_builder);
        ctx->di_builder = NULL;
    }
    ctx->emit_debug_info = false;
}

static LLVMMetadataRef create_subroutine_type(
    IrContext *ctx,
    SemanticTypeId func_tid,
    LLVMMetadataRef di_file
) {
    const SemanticType *ft = &ctx->program->types.data[func_tid];
    size_t pcnt = ft->data.func_info.parameter_types.count;
    size_t total = 1u + pcnt;
    LLVMMetadataRef *ptys = (LLVMMetadataRef *)ae_arena_calloc(
        ctx->scratch_arena, total, sizeof(LLVMMetadataRef)
    );
    if (ft->data.func_info.return_kind == SEMANTIC_RETURN_VALUE) {
        ptys[0] = ir_debug_get_type(ctx, ft->data.func_info.return_type_id);
    } else {
        ptys[0] = NULL; /* void / never */
    }
    for (size_t i = 0u; i < pcnt; ++i) {
        ptys[i + 1u] = ir_debug_get_type(ctx, ft->data.func_info.parameter_types.data[i]);
    }
    return LLVMDIBuilderCreateSubroutineType(
        ctx->di_builder, di_file, ptys, (unsigned)total, LLVMDIFlagZero
    );
}

static void type_debug_name(const SemanticType *t, const char **out_name, size_t *out_len) {
    if (t->debug_name.data != NULL && t->debug_name.length > 0u) {
        *out_name = (const char *)t->debug_name.data;
        *out_len = t->debug_name.length;
    } else {
        *out_name = "anon";
        *out_len = 4u;
    }
}

LLVMMetadataRef ir_debug_get_type(IrContext *ctx, SemanticTypeId tid) {
    if (!ctx->emit_debug_info || ctx->di_builder == NULL) return NULL;
    if (tid == SEMANTIC_INVALID_ID || tid >= ctx->program->types.count) return NULL;
    if (ctx->di_types[tid] != NULL) return ctx->di_types[tid];

    const SemanticType *t = &ctx->program->types.data[tid];
    LLVMDIBuilderRef b = ctx->di_builder;
    LLVMMetadataRef di = NULL;

    switch (t->kind) {
    case SEMANTIC_TYPE_BOOL:
        di = LLVMDIBuilderCreateBasicType(b, "bool", 4u, 8u, AE_DW_ATE_BOOLEAN, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_I8:
        di = LLVMDIBuilderCreateBasicType(b, "i8", 2u, 8u, AE_DW_ATE_SIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_I16:
        di = LLVMDIBuilderCreateBasicType(b, "i16", 3u, 16u, AE_DW_ATE_SIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_I32:
        di = LLVMDIBuilderCreateBasicType(b, "i32", 3u, 32u, AE_DW_ATE_SIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_I64:
        di = LLVMDIBuilderCreateBasicType(b, "i64", 3u, 64u, AE_DW_ATE_SIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_ISIZE:
        di = LLVMDIBuilderCreateBasicType(b, "isize", 5u, t->size * 8u, AE_DW_ATE_SIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_U8:
        di = LLVMDIBuilderCreateBasicType(b, "u8", 2u, 8u, AE_DW_ATE_UNSIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_U16:
        di = LLVMDIBuilderCreateBasicType(b, "u16", 3u, 16u, AE_DW_ATE_UNSIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_U32:
        di = LLVMDIBuilderCreateBasicType(b, "u32", 3u, 32u, AE_DW_ATE_UNSIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_U64:
        di = LLVMDIBuilderCreateBasicType(b, "u64", 3u, 64u, AE_DW_ATE_UNSIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_USIZE:
        di = LLVMDIBuilderCreateBasicType(b, "usize", 5u, t->size * 8u, AE_DW_ATE_UNSIGNED, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_F32:
        di = LLVMDIBuilderCreateBasicType(b, "f32", 3u, 32u, AE_DW_ATE_FLOAT, LLVMDIFlagZero);
        break;
    case SEMANTIC_TYPE_F64:
        di = LLVMDIBuilderCreateBasicType(b, "f64", 3u, 64u, AE_DW_ATE_FLOAT, LLVMDIFlagZero);
        break;

    case SEMANTIC_TYPE_REFERENCE: {
        LLVMMetadataRef pointee = ir_debug_get_type(ctx, t->data.ref_info.pointee_type_id);
        uint64_t pbits = (uint64_t)ctx->program->target.pointer_size * 8u;
        uint32_t pabits = (uint32_t)ctx->program->target.pointer_align * 8u;
        di = LLVMDIBuilderCreatePointerType(b, pointee, pbits, pabits, 0u, "", 0u);
        break;
    }

    case SEMANTIC_TYPE_FUNCTION: {
        LLVMMetadataRef subr = create_subroutine_type(ctx, tid, ctx->di_default_file);
        uint64_t pbits = (uint64_t)ctx->program->target.pointer_size * 8u;
        uint32_t pabits = (uint32_t)ctx->program->target.pointer_align * 8u;
        di = LLVMDIBuilderCreatePointerType(b, subr, pbits, pabits, 0u, "", 0u);
        break;
    }

    case SEMANTIC_TYPE_ARRAY: {
        LLVMMetadataRef elem = ir_debug_get_type(ctx, t->data.array_info.element_type_id);
        LLVMMetadataRef sub = LLVMDIBuilderGetOrCreateSubrange(b, 0, (int64_t)t->data.array_info.length);
        di = LLVMDIBuilderCreateArrayType(b, t->size * 8u, align_to_bits(t->align), elem, &sub, 1u);
        break;
    }

    case SEMANTIC_TYPE_SIMD: {
        LLVMMetadataRef elem = ir_debug_get_type(ctx, t->data.simd_info.element_type_id);
        LLVMMetadataRef sub = LLVMDIBuilderGetOrCreateSubrange(b, 0, (int64_t)t->data.simd_info.lane_count);
        di = LLVMDIBuilderCreateVectorType(b, t->size * 8u, align_to_bits(t->align), elem, &sub, 1u);
        break;
    }

    case SEMANTIC_TYPE_SIMD_MASK: {
        const SemanticType *et = &ctx->program->types.data[t->data.simd_info.element_type_id];
        SemanticTypeId lane_tid = ctx->program->core_types.type_i8;
        if (et->size == 2u) lane_tid = ctx->program->core_types.type_i16;
        else if (et->size == 4u) lane_tid = ctx->program->core_types.type_i32;
        else if (et->size == 8u) lane_tid = ctx->program->core_types.type_i64;
        LLVMMetadataRef elem = ir_debug_get_type(ctx, lane_tid);
        LLVMMetadataRef sub = LLVMDIBuilderGetOrCreateSubrange(b, 0, (int64_t)t->data.simd_info.lane_count);
        di = LLVMDIBuilderCreateVectorType(b, t->size * 8u, align_to_bits(t->align), elem, &sub, 1u);
        break;
    }

    case SEMANTIC_TYPE_ENUM: {
        const char *name = NULL;
        size_t name_len = 0u;
        type_debug_name(t, &name, &name_len);
        SemanticTypeId utid = t->data.enum_info.underlying_type_id;
        const SemanticType *ut = &ctx->program->types.data[utid];
        LLVMMetadataRef under_di = ir_debug_get_type(ctx, utid);
        bool is_unsigned = ir_type_is_unsigned_int(ut->kind);
        unsigned ubits = (unsigned)(ut->size * 8u);

        size_t mcnt = t->data.enum_info.members.count;
        LLVMMetadataRef *elems = NULL;
        if (mcnt > 0u) {
            elems = (LLVMMetadataRef *)ae_arena_calloc(ctx->scratch_arena, mcnt, sizeof(LLVMMetadataRef));
            for (size_t i = 0u; i < mcnt; ++i) {
                const SemanticEnumMemberValue *m = &t->data.enum_info.members.data[i];
                uint64_t raw = m->raw_bits;
                if (!is_unsigned && ubits > 0u && ubits < 64u) {
                    uint64_t sign_bit = UINT64_C(1) << (ubits - 1u);
                    if ((raw & sign_bit) != 0u) {
                        raw |= ~((UINT64_C(1) << ubits) - 1u);
                    }
                }
                elems[i] = LLVMDIBuilderCreateEnumerator(
                    b,
                    m->name.data ? (const char *)m->name.data : "",
                    m->name.length,
                    (int64_t)raw,
                    is_unsigned ? 1 : 0
                );
            }
        }
        di = LLVMDIBuilderCreateEnumerationType(
            b, ctx->di_cu, name, name_len, ctx->di_default_file, 0u,
            t->size * 8u, align_to_bits(t->align), elems, (unsigned)mcnt, under_di
        );
        break;
    }

    case SEMANTIC_TYPE_STRUCT: {
        const char *name = NULL;
        size_t name_len = 0u;
        type_debug_name(t, &name, &name_len);
        if (!t->is_complete) {
            di = LLVMDIBuilderCreateForwardDecl(
                b, AE_DW_TAG_STRUCTURE_TYPE, name, name_len,
                ctx->di_cu, ctx->di_default_file, 0u, 0u, 0u, 0u, "", 0u
            );
            break;
        }
        /* Pre-register replaceable placeholder to break cycles in self/mutually-recursive structs */
        LLVMMetadataRef temp = LLVMDIBuilderCreateReplaceableCompositeType(
            b, AE_DW_TAG_STRUCTURE_TYPE, name, name_len,
            ctx->di_cu, ctx->di_default_file, 0u, 0u,
            t->size * 8u, align_to_bits(t->align), LLVMDIFlagZero, "", 0u
        );
        ctx->di_types[tid] = temp;

        size_t fc = t->data.record.fields.count;
        LLVMMetadataRef *members = NULL;
        if (fc > 0u) {
            members = (LLVMMetadataRef *)ae_arena_calloc(ctx->scratch_arena, fc, sizeof(LLVMMetadataRef));
            for (size_t i = 0u; i < fc; ++i) {
                const SemanticFieldLayout *fl = &t->data.record.fields.data[i];
                const SemanticType *ft = &ctx->program->types.data[fl->type_id];
                LLVMMetadataRef fdi = ir_debug_get_type(ctx, fl->type_id);
                members[i] = LLVMDIBuilderCreateMemberType(
                    b, ctx->di_default_file,
                    fl->name.data ? (const char *)fl->name.data : "",
                    fl->name.length,
                    ctx->di_default_file, 0u,
                    ft->size * 8u, align_to_bits(ft->align),
                    fl->offset * 8u, LLVMDIFlagZero, fdi
                );
            }
        }
        LLVMMetadataRef real_st = LLVMDIBuilderCreateStructType(
            b, ctx->di_cu, name, name_len, ctx->di_default_file, 0u,
            t->size * 8u, align_to_bits(t->align), LLVMDIFlagZero,
            NULL, members, (unsigned)fc, 0u, NULL, "", 0u
        );
        ctx->di_types[tid] = real_st;
        LLVMMetadataReplaceAllUsesWith(temp, real_st);
        return real_st;
    }

    case SEMANTIC_TYPE_UNION: {
        const char *name = NULL;
        size_t name_len = 0u;
        type_debug_name(t, &name, &name_len);
        LLVMMetadataRef temp = LLVMDIBuilderCreateReplaceableCompositeType(
            b, AE_DW_TAG_UNION_TYPE, name, name_len,
            ctx->di_cu, ctx->di_default_file, 0u, 0u,
            t->size * 8u, align_to_bits(t->align), LLVMDIFlagZero, "", 0u
        );
        ctx->di_types[tid] = temp;

        size_t fc = t->data.record.fields.count;
        LLVMMetadataRef *members = NULL;
        if (fc > 0u) {
            members = (LLVMMetadataRef *)ae_arena_calloc(ctx->scratch_arena, fc, sizeof(LLVMMetadataRef));
            for (size_t i = 0u; i < fc; ++i) {
                const SemanticFieldLayout *fl = &t->data.record.fields.data[i];
                const SemanticType *ft = &ctx->program->types.data[fl->type_id];
                LLVMMetadataRef fdi = ir_debug_get_type(ctx, fl->type_id);
                members[i] = LLVMDIBuilderCreateMemberType(
                    b, ctx->di_default_file,
                    fl->name.data ? (const char *)fl->name.data : "",
                    fl->name.length,
                    ctx->di_default_file, 0u,
                    ft->size * 8u, align_to_bits(ft->align),
                    0u, LLVMDIFlagZero, fdi
                );
            }
        }
        LLVMMetadataRef real_u = LLVMDIBuilderCreateUnionType(
            b, ctx->di_cu, name, name_len, ctx->di_default_file, 0u,
            t->size * 8u, align_to_bits(t->align), LLVMDIFlagZero,
            members, (unsigned)fc, 0u, "", 0u
        );
        ctx->di_types[tid] = real_u;
        LLVMMetadataReplaceAllUsesWith(temp, real_u);
        return real_u;
    }

    case SEMANTIC_TYPE_VARIANT: {
        const char *name = NULL;
        size_t name_len = 0u;
        type_debug_name(t, &name, &name_len);
        LLVMMetadataRef temp = LLVMDIBuilderCreateReplaceableCompositeType(
            b, AE_DW_TAG_STRUCTURE_TYPE, name, name_len,
            ctx->di_cu, ctx->di_default_file, 0u, 0u,
            t->size * 8u, align_to_bits(t->align), LLVMDIFlagZero, "", 0u
        );
        ctx->di_types[tid] = temp;

        SemanticTypeId tag_tid = t->data.variant_info.tag_type_id;
        const SemanticType *tag_t = &ctx->program->types.data[tag_tid];
        LLVMMetadataRef tag_under_di = ir_debug_get_type(ctx, tag_tid);

        size_t ccnt = t->data.variant_info.cases.count;
        LLVMMetadataRef *tag_enums = NULL;
        size_t payload_cnt = 0u;
        if (ccnt > 0u) {
            tag_enums = (LLVMMetadataRef *)ae_arena_calloc(ctx->scratch_arena, ccnt, sizeof(LLVMMetadataRef));
            for (size_t i = 0u; i < ccnt; ++i) {
                const SemanticVariantCaseLayout *vc = &t->data.variant_info.cases.data[i];
                tag_enums[i] = LLVMDIBuilderCreateEnumerator(
                    b,
                    vc->name.data ? (const char *)vc->name.data : "",
                    vc->name.length,
                    (int64_t)vc->tag_value,
                    1
                );
                if (vc->payload_type_id != SEMANTIC_INVALID_ID) {
                    payload_cnt += 1u;
                }
            }
        }

        size_t tag_name_cap = name_len + 8u;
        char *tag_name = (char *)ae_arena_calloc(ctx->scratch_arena, tag_name_cap, 1u);
        snprintf(tag_name, tag_name_cap, "%.*s::__tag", (int)name_len, name);
        LLVMMetadataRef tag_enum_di = LLVMDIBuilderCreateEnumerationType(
            b, ctx->di_cu, tag_name, strlen(tag_name), ctx->di_default_file, 0u,
            tag_t->size * 8u, align_to_bits(tag_t->align),
            tag_enums, (unsigned)ccnt, tag_under_di
        );

        LLVMMetadataRef members[2];
        unsigned member_cnt = 0u;
        members[member_cnt++] = LLVMDIBuilderCreateMemberType(
            b, ctx->di_default_file, "__tag", 5u,
            ctx->di_default_file, 0u,
            tag_t->size * 8u, align_to_bits(tag_t->align),
            0u, LLVMDIFlagZero, tag_enum_di
        );

        if (payload_cnt > 0u && t->size > t->data.variant_info.payload_offset) {
            LLVMMetadataRef *umems = (LLVMMetadataRef *)ae_arena_calloc(
                ctx->scratch_arena, payload_cnt, sizeof(LLVMMetadataRef)
            );
            size_t wi = 0u;
            uint64_t max_pal = 1u;
            for (size_t i = 0u; i < ccnt; ++i) {
                const SemanticVariantCaseLayout *vc = &t->data.variant_info.cases.data[i];
                if (vc->payload_type_id == SEMANTIC_INVALID_ID) continue;
                const SemanticType *pt = &ctx->program->types.data[vc->payload_type_id];
                if (pt->align > max_pal) max_pal = pt->align;
                LLVMMetadataRef pdi = ir_debug_get_type(ctx, vc->payload_type_id);
                umems[wi++] = LLVMDIBuilderCreateMemberType(
                    b, ctx->di_default_file,
                    vc->name.data ? (const char *)vc->name.data : "",
                    vc->name.length,
                    ctx->di_default_file, 0u,
                    pt->size * 8u, align_to_bits(pt->align),
                    0u, LLVMDIFlagZero, pdi
                );
            }
            uint64_t payload_region = t->size - t->data.variant_info.payload_offset;
            size_t uname_cap = name_len + 12u;
            char *uname = (char *)ae_arena_calloc(ctx->scratch_arena, uname_cap, 1u);
            snprintf(uname, uname_cap, "%.*s::__payload", (int)name_len, name);
            LLVMMetadataRef union_di = LLVMDIBuilderCreateUnionType(
                b, ctx->di_cu, uname, strlen(uname), ctx->di_default_file, 0u,
                payload_region * 8u, align_to_bits(max_pal), LLVMDIFlagZero,
                umems, (unsigned)wi, 0u, "", 0u
            );
            members[member_cnt++] = LLVMDIBuilderCreateMemberType(
                b, ctx->di_default_file, "__payload", 9u,
                ctx->di_default_file, 0u,
                payload_region * 8u, align_to_bits(max_pal),
                t->data.variant_info.payload_offset * 8u, LLVMDIFlagZero, union_di
            );
        }

        LLVMMetadataRef real_st = LLVMDIBuilderCreateStructType(
            b, ctx->di_cu, name, name_len, ctx->di_default_file, 0u,
            t->size * 8u, align_to_bits(t->align), LLVMDIFlagZero,
            NULL, members, member_cnt, 0u, NULL, "", 0u
        );
        ctx->di_types[tid] = real_st;
        LLVMMetadataReplaceAllUsesWith(temp, real_st);
        return real_st;
    }
    }

    ctx->di_types[tid] = di;
    return di;
}

void ir_debug_emit_global(IrContext *ctx, const SemanticGlobal *g, LLVMValueRef gv) {
    if (!ctx->emit_debug_info || ctx->di_line_tables_only || ctx->di_builder == NULL || g == NULL || gv == NULL) return;
    if (g->storage_type_id >= ctx->program->types.count) return;
    const SemanticType *st = &ctx->program->types.data[g->storage_type_id];
    if (!st->is_complete) return;

    LLVMMetadataRef di_file = ir_debug_get_file(ctx, g->source);
    SourceLocation loc = resolve_span_loc(g->source, g->span);
    LLVMMetadataRef di_ty = ir_debug_get_type(ctx, g->storage_type_id);
    if (di_ty == NULL) return;

    size_t lname_len = 0u;
    const char *lname = LLVMGetValueName2(gv, &lname_len);
    const char *dname = (g->debug_name.data != NULL && g->debug_name.length > 0u)
                            ? (const char *)g->debug_name.data
                            : (lname ? lname : "");
    size_t dlen = (g->debug_name.data != NULL && g->debug_name.length > 0u)
                      ? g->debug_name.length
                      : lname_len;
    bool is_local = (LLVMGetLinkage(gv) == LLVMInternalLinkage ||
                     LLVMGetLinkage(gv) == LLVMPrivateLinkage);

    LLVMMetadataRef expr = LLVMDIBuilderCreateExpression(ctx->di_builder, NULL, 0u);
    LLVMMetadataRef gve = LLVMDIBuilderCreateGlobalVariableExpression(
        ctx->di_builder,
        ctx->di_cu,
        dname, dlen,
        lname ? lname : "", lname_len,
        di_file,
        (unsigned)loc.line,
        di_ty,
        is_local ? 1 : 0,
        expr,
        NULL,
        align_to_bits(st->align)
    );
    unsigned dbg_kind = LLVMGetMDKindIDInContext(ctx->llvm_ctx, "dbg", 3u);
    LLVMGlobalSetMetadata(gv, dbg_kind, gve);
}

LLVMMetadataRef ir_debug_begin_function(
    IrContext *ctx,
    const SemanticFunction *fn,
    LLVMValueRef llvm_fn,
    LLVMMetadataRef *out_di_file
) {
    if (!ctx->emit_debug_info || ctx->di_builder == NULL || fn == NULL || llvm_fn == NULL) {
        if (out_di_file != NULL) *out_di_file = NULL;
        return NULL;
    }

    LLVMMetadataRef di_file = ir_debug_get_file(ctx, fn->source);
    if (out_di_file != NULL) *out_di_file = di_file;

    SourceLocation fn_loc = resolve_span_loc(fn->source, fn->span);
    SourceLocation scope_loc = fn_loc;
    if (fn->body != NULL) {
        scope_loc = resolve_span_loc(fn->source, fn->body->span);
    }

    LLVMMetadataRef subr_ty = ctx->di_line_tables_only
                                  ? LLVMDIBuilderCreateSubroutineType(ctx->di_builder, di_file, NULL, 0u, LLVMDIFlagZero)
                                  : create_subroutine_type(ctx, fn->signature_type_id, di_file);

    size_t lname_len = 0u;
    const char *lname = LLVMGetValueName2(llvm_fn, &lname_len);
    if (lname != NULL && lname_len > 0u && lname[0] == '\x01') {
        lname += 1;
        lname_len -= 1u;
    }
    const char *dname = (fn->debug_name.data != NULL && fn->debug_name.length > 0u)
                            ? (const char *)fn->debug_name.data
                            : (lname ? lname : "anon");
    size_t dlen = (fn->debug_name.data != NULL && fn->debug_name.length > 0u)
                      ? fn->debug_name.length
                      : (lname ? lname_len : 4u);
    bool is_local = (LLVMGetLinkage(llvm_fn) == LLVMInternalLinkage ||
                     LLVMGetLinkage(llvm_fn) == LLVMPrivateLinkage);

    LLVMDIFlags flags = LLVMDIFlagPrototyped;
    if (fn->return_kind == SEMANTIC_RETURN_NEVER) {
        flags |= LLVMDIFlagNoReturn;
    }

    LLVMMetadataRef sp = LLVMDIBuilderCreateFunction(
        ctx->di_builder,
        di_file,
        dname, dlen,
        lname ? lname : "", lname_len,
        di_file,
        (unsigned)fn_loc.line,
        subr_ty,
        is_local ? 1 : 0,
        1, /* IsDefinition */
        (unsigned)scope_loc.line,
        flags,
        ctx->di_is_optimized ? 1 : 0
    );
    LLVMSetSubprogram(llvm_fn, sp);

    LLVMMetadataRef init_loc = LLVMDIBuilderCreateDebugLocation(
        ctx->llvm_ctx, (unsigned)scope_loc.line, (unsigned)scope_loc.column, sp, NULL
    );
    LLVMSetCurrentDebugLocation2(ctx->builder, init_loc);
    return sp;
}

LLVMMetadataRef ir_debug_create_lexical_block(
    IrContext *ctx,
    LLVMMetadataRef parent_scope,
    LLVMMetadataRef di_file,
    const Source *source,
    Span span
) {
    if (!ctx->emit_debug_info || ctx->di_line_tables_only || ctx->di_builder == NULL || parent_scope == NULL) {
        return parent_scope;
    }
    SourceLocation loc = resolve_span_loc(source, span);
    LLVMMetadataRef f = (di_file != NULL) ? di_file : ctx->di_default_file;
    return LLVMDIBuilderCreateLexicalBlock(
        ctx->di_builder, parent_scope, f, (unsigned)loc.line, (unsigned)loc.column
    );
}

void ir_debug_set_location(
    IrContext *ctx,
    LLVMMetadataRef scope,
    const Source *source,
    Span span
) {
    if (!ctx->emit_debug_info || scope == NULL) return;
    SourceLocation loc = resolve_span_loc(source, span);
    LLVMMetadataRef dloc = LLVMDIBuilderCreateDebugLocation(
        ctx->llvm_ctx, (unsigned)loc.line, (unsigned)loc.column, scope, NULL
    );
    LLVMSetCurrentDebugLocation2(ctx->builder, dloc);
}

void ir_debug_clear_location(IrContext *ctx) {
    if (ctx->builder != NULL) {
        LLVMSetCurrentDebugLocation2(ctx->builder, NULL);
    }
}

static void insert_declare_at_end(
    IrContext *ctx,
    LLVMValueRef storage,
    LLVMMetadataRef var_info,
    LLVMMetadataRef expr,
    LLVMMetadataRef dloc,
    LLVMBasicBlockRef bb
) {
#if defined(AE_LLVM_VERSION_MAJOR) && AE_LLVM_VERSION_MAJOR >= 19
    (void)LLVMDIBuilderInsertDeclareRecordAtEnd(ctx->di_builder, storage, var_info, expr, dloc, bb);
#else
    (void)LLVMDIBuilderInsertDeclareAtEnd(ctx->di_builder, storage, var_info, expr, dloc, bb);
#endif
}

static void insert_dbg_value_at_end(
    IrContext *ctx,
    LLVMValueRef val,
    LLVMMetadataRef var_info,
    LLVMMetadataRef expr,
    LLVMMetadataRef dloc,
    LLVMBasicBlockRef bb
) {
#if defined(AE_LLVM_VERSION_MAJOR) && AE_LLVM_VERSION_MAJOR >= 19
    (void)LLVMDIBuilderInsertDbgValueRecordAtEnd(ctx->di_builder, val, var_info, expr, dloc, bb);
#else
    (void)LLVMDIBuilderInsertDbgValueAtEnd(ctx->di_builder, val, var_info, expr, dloc, bb);
#endif
}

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
) {
    if (!ctx->emit_debug_info || ctx->di_line_tables_only || ctx->di_builder == NULL || fn_scope == NULL ||
        param == NULL || val_or_storage == NULL || param->name.length == 0u) {
        return;
    }
    LLVMBasicBlockRef cur_bb = LLVMGetInsertBlock(ctx->builder);
    if (cur_bb == NULL) return;

    LLVMMetadataRef di_ty = ir_debug_get_type(ctx, param->type_id);
    if (di_ty == NULL) return;

    SourceLocation loc = resolve_span_loc(source, param->span);
    LLVMMetadataRef f = (di_file != NULL) ? di_file : ctx->di_default_file;
    LLVMMetadataRef var_info = LLVMDIBuilderCreateParameterVariable(
        ctx->di_builder,
        fn_scope,
        (const char *)param->name.data, param->name.length,
        arg_no_1based,
        f,
        (unsigned)loc.line,
        di_ty,
        1, /* AlwaysPreserve */
        LLVMDIFlagZero
    );
    LLVMMetadataRef dloc = LLVMDIBuilderCreateDebugLocation(
        ctx->llvm_ctx, (unsigned)loc.line, (unsigned)loc.column, fn_scope, NULL
    );

    if (is_indirect_ptr) {
        uint64_t ops[1] = {AE_DW_OP_DEREF};
        LLVMMetadataRef expr = LLVMDIBuilderCreateExpression(ctx->di_builder, ops, 1u);
        insert_dbg_value_at_end(ctx, val_or_storage, var_info, expr, dloc, cur_bb);
    } else if (is_alloca_or_byval) {
        LLVMMetadataRef expr = LLVMDIBuilderCreateExpression(ctx->di_builder, NULL, 0u);
        insert_declare_at_end(ctx, val_or_storage, var_info, expr, dloc, cur_bb);
    } else {
        LLVMMetadataRef expr = LLVMDIBuilderCreateExpression(ctx->di_builder, NULL, 0u);
        insert_dbg_value_at_end(ctx, val_or_storage, var_info, expr, dloc, cur_bb);
    }
}

void ir_debug_declare_local(
    IrContext *ctx,
    LLVMMetadataRef scope,
    LLVMMetadataRef di_file,
    const Source *source,
    const SemanticLocal *local,
    SemanticTypeId di_type_id,
    LLVMValueRef val_or_storage,
    bool is_alloca
) {
    if (!ctx->emit_debug_info || ctx->di_line_tables_only || ctx->di_builder == NULL || scope == NULL ||
        local == NULL || val_or_storage == NULL || local->name.length == 0u) {
        return;
    }
    LLVMBasicBlockRef cur_bb = LLVMGetInsertBlock(ctx->builder);
    if (cur_bb == NULL) return;
    if (di_type_id >= ctx->program->types.count) return;

    const SemanticType *t = &ctx->program->types.data[di_type_id];
    LLVMMetadataRef di_ty = ir_debug_get_type(ctx, di_type_id);
    if (di_ty == NULL) return;

    SourceLocation loc = resolve_span_loc(source, local->span);
    LLVMMetadataRef f = (di_file != NULL) ? di_file : ctx->di_default_file;
    LLVMMetadataRef var_info = LLVMDIBuilderCreateAutoVariable(
        ctx->di_builder,
        scope,
        (const char *)local->name.data, local->name.length,
        f,
        (unsigned)loc.line,
        di_ty,
        1, /* AlwaysPreserve */
        LLVMDIFlagZero,
        align_to_bits(t->align)
    );
    LLVMMetadataRef dloc = LLVMDIBuilderCreateDebugLocation(
        ctx->llvm_ctx, (unsigned)loc.line, (unsigned)loc.column, scope, NULL
    );
    LLVMMetadataRef expr = LLVMDIBuilderCreateExpression(ctx->di_builder, NULL, 0u);

    if (is_alloca) {
        insert_declare_at_end(ctx, val_or_storage, var_info, expr, dloc, cur_bb);
    } else {
        insert_dbg_value_at_end(ctx, val_or_storage, var_info, expr, dloc, cur_bb);
    }
}
