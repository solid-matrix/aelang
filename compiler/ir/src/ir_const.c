#include "ir_internal.h"

#include <stdio.h>
#include <string.h>

static void apply_global_linkage_and_vis(
    IrContext *ctx,
    LLVMValueRef gv,
    SemanticLinkage linkage,
    bool is_entry_project,
    bool is_definition
) {
    bool is_windows = (ctx->program->target.target.os == SEMANTIC_OS_WINDOWS);

    switch (linkage) {
    case SEMANTIC_LINKAGE_INTERNAL:
        if (!ir_is_split_module(ctx)) {
            LLVMSetLinkage(gv, LLVMInternalLinkage);
            LLVMSetVisibility(gv, LLVMDefaultVisibility);
        } else {
            LLVMSetLinkage(gv, LLVMExternalLinkage);
            LLVMSetVisibility(gv, LLVMHiddenVisibility);
        }
        LLVMSetDLLStorageClass(gv, LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_EXPORT:
        LLVMSetLinkage(gv, LLVMExternalLinkage);
        if (ctx->options->artifact == IR_ARTIFACT_DYNAMIC_LIB && is_entry_project) {
            LLVMSetVisibility(gv, LLVMDefaultVisibility);
            if (is_windows && is_definition) {
                LLVMSetDLLStorageClass(gv, LLVMDLLExportStorageClass);
            } else {
                LLVMSetDLLStorageClass(gv, LLVMDefaultStorageClass);
            }
        } else {
            LLVMSetVisibility(gv, LLVMHiddenVisibility);
            LLVMSetDLLStorageClass(gv, LLVMDefaultStorageClass);
        }
        break;

    case SEMANTIC_LINKAGE_IMPORT_STATIC:
        LLVMSetLinkage(gv, LLVMExternalLinkage);
        LLVMSetVisibility(gv, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(gv, LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_IMPORT_DYNAMIC:
        LLVMSetLinkage(gv, LLVMExternalLinkage);
        LLVMSetVisibility(gv, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(gv, is_windows ? LLVMDLLImportStorageClass : LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_INTRINSIC:
        LLVMSetLinkage(gv, LLVMInternalLinkage);
        LLVMSetVisibility(gv, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(gv, LLVMDefaultStorageClass);
        break;
    }
}

static LLVMValueRef ir_const_bytes(LLVMContextRef llvm_ctx, const uint8_t *data, size_t length) {
#if defined(AE_LLVM_VERSION_MAJOR) && AE_LLVM_VERSION_MAJOR >= 19
    return LLVMConstStringInContext2(llvm_ctx, (const char *)data, length, 1 /* DontNullTerminate */);
#else
    return LLVMConstStringInContext(llvm_ctx, (const char *)data, (unsigned)length, 1 /* DontNullTerminate */);
#endif
}

LLVMValueRef ir_get_rodata_global(IrContext *ctx, SemanticRodataId rid) {
    if (rid >= ctx->program->rodata.count) {
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, NULL, (Span){0, 0}, "invalid SemanticRodataId");
        return NULL;
    }
    if (ctx->rodata_globals[rid] != NULL) {
        return ctx->rodata_globals[rid];
    }

    const SemanticRodata *rd = &ctx->program->rodata.data[rid];
    LLVMValueRef init = ir_const_bytes(ctx->llvm_ctx, rd->bytes.data, rd->bytes.length);
    char name[64];
    if (ir_is_split_module(ctx)) {
        snprintf(name, sizeof(name), ".rodata.%u", (unsigned)ctx->rodata_emit_count++);
    } else {
        snprintf(name, sizeof(name), ".rodata.%u", (unsigned)rid);
    }
    LLVMValueRef g = LLVMAddGlobal(ctx->module, LLVMTypeOf(init), name);
    LLVMSetInitializer(g, init);
    LLVMSetLinkage(g, LLVMPrivateLinkage);
    LLVMSetGlobalConstant(g, 1);
    LLVMSetUnnamedAddress(g, LLVMGlobalUnnamedAddr);
    LLVMSetAlignment(g, 1u);
    ctx->rodata_globals[rid] = g;
    return g;
}

static bool ir_str_cache_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const IrContext *ctx = (const IrContext *)eq_ctx;
    const StringView *bytes = (const StringView *)key;
    return ae_string_view_equal(ctx->string_cache.data[existing_idx].bytes, *bytes);
}

LLVMValueRef ir_get_or_create_string_global(IrContext *ctx, StringView bytes) {
    if (bytes.length == 0 || bytes.data == NULL) {
        return LLVMConstPointerNull(ctx->ptr_ty);
    }

    uint64_t h = ae_hash_sv(bytes);
    uint32_t found = ae_hash_index_find(&ctx->string_cache_index, h, &bytes, ir_str_cache_eq_sv, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return ctx->string_cache.data[found].global_ptr;
    }

    LLVMValueRef init = ir_const_bytes(ctx->llvm_ctx, bytes.data, bytes.length);
    char name[64];
    snprintf(name, sizeof(name), ".str.%zu", ctx->string_cache.count);
    LLVMValueRef g = LLVMAddGlobal(ctx->module, LLVMTypeOf(init), name);
    LLVMSetInitializer(g, init);
    LLVMSetLinkage(g, LLVMPrivateLinkage);
    LLVMSetGlobalConstant(g, 1);
    LLVMSetUnnamedAddress(g, LLVMGlobalUnnamedAddr);
    LLVMSetAlignment(g, 1u);

    uint8_t *copy = (uint8_t *)ae_arena_memdup(ctx->scratch_arena, bytes.data, bytes.length);
    IrStringCacheEntry entry = {{copy, bytes.length}, g};
    uint32_t idx = (uint32_t)ctx->string_cache.count;
    ir_str_cache_vec_push(&ctx->string_cache, entry);
    ae_hash_index_insert_unique(&ctx->string_cache_index, h, idx);
    return g;
}

bool ir_declare_globals(IrContext *ctx) {
    if (ctx->skip_all_decls) return true;
    size_t rcnt = ctx->program->rodata.count;
    if (rcnt > 0) {
        ctx->rodata_globals = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, rcnt, sizeof(LLVMValueRef));
        /* Emit rodata eagerly only in non-pruned whole-program mode; otherwise lazily on demand */
        if (!ir_is_split_module(ctx) && !ctx->options->prune_unreachable) {
            for (size_t i = 0; i < rcnt; ++i) {
                if (ir_get_rodata_global(ctx, (SemanticRodataId)i) == NULL) return false;
            }
        }
    }

    size_t gcnt = ctx->program->globals.count;
    if (gcnt == 0) return true;
    ctx->globals = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, gcnt, sizeof(LLVMValueRef));

    for (size_t i = 0; i < gcnt; ++i) {
        if (!ir_global_is_reachable(ctx, (SemanticGlobalId)i)) continue;
        const SemanticGlobal *g = &ctx->program->globals.data[i];
        LLVMTypeRef sty = ir_get_llvm_type(ctx, g->storage_type_id);
        if (sty == NULL) {
            ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, g->source, g->span, "missing global storage type");
            return false;
        }
        bool is_external_decl = (g->storage_kind == SEMANTIC_GLOBAL_EXTERNAL) ||
                                !ir_project_is_local(ctx, g->project_id);
        const SemanticType *st = &ctx->program->types.data[g->storage_type_id];
        char *lname = ir_sv_to_cstr(ctx->scratch_arena, g->link_name);

        LLVMValueRef existing = LLVMGetNamedGlobal(ctx->module, lname);
        if (existing != NULL) {
            if (is_external_decl) {
                ctx->globals[i] = existing;
                continue;
            }
            /* Local definition takes precedence over an earlier @import declaration of the same C symbol */
            LLVMValueRef gv = existing;
            if (LLVMGlobalGetValueType(existing) != sty) {
                gv = LLVMAddGlobal(ctx->module, sty, "");
                LLVMReplaceAllUsesWith(existing, gv);
                LLVMDeleteGlobal(existing);
                LLVMSetValueName2(gv, (const char *)g->link_name.data, g->link_name.length);
                for (size_t k = 0; k < i; ++k) {
                    if (ctx->globals[k] == existing) ctx->globals[k] = gv;
                }
            }
            if (st->is_complete && st->align > 0u) {
                LLVMSetAlignment(gv, ir_align_u(st->align));
            }
            LLVMSetGlobalConstant(gv, g->storage_kind == SEMANTIC_GLOBAL_STATIC_CONST ? 1 : 0);
            if (g->storage_kind == SEMANTIC_GLOBAL_THREAD_LOCAL) {
                LLVMSetThreadLocal(gv, 1);
            }
            apply_global_linkage_and_vis(ctx, gv, g->linkage, g->is_entry_project, true);
            ctx->globals[i] = gv;
            continue;
        }

        LLVMValueRef gv = LLVMAddGlobal(ctx->module, sty, lname);
        if (st->is_complete && st->align > 0u) {
            LLVMSetAlignment(gv, ir_align_u(st->align));
        }
        if (g->storage_kind == SEMANTIC_GLOBAL_STATIC_CONST && !is_external_decl) {
            LLVMSetGlobalConstant(gv, 1);
        } else {
            /* Never mark SEMANTIC_GLOBAL_EXTERNAL as constant */
            LLVMSetGlobalConstant(gv, 0);
        }
        if (g->storage_kind == SEMANTIC_GLOBAL_THREAD_LOCAL) {
            LLVMSetThreadLocal(gv, 1);
        }

        apply_global_linkage_and_vis(ctx, gv, g->linkage, g->is_entry_project, !is_external_decl);
        ctx->globals[i] = gv;
    }

    return true;
}

LLVMValueRef ir_lower_const_value(IrContext *ctx, const SemanticConstValue *cv) {
    if (cv == NULL || cv->type_id >= ctx->program->types.count) {
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, NULL, (Span){0, 0}, "invalid SemanticConstValue");
        return NULL;
    }

    const SemanticType *t = &ctx->program->types.data[cv->type_id];
    LLVMTypeRef lty = ir_get_llvm_type(ctx, cv->type_id);

    switch (cv->kind) {
    case SEMANTIC_CONST_ZERO:
        return LLVMConstNull(lty);

    case SEMANTIC_CONST_BOOL:
        return LLVMConstInt(ctx->i8_ty, cv->data.bool_val ? 1u : 0u, 0);

    case SEMANTIC_CONST_INT:
        return LLVMConstInt(lty, cv->data.int_bits, 0);

    case SEMANTIC_CONST_FLOAT:
        if (t->kind == SEMANTIC_TYPE_F32) {
            LLVMValueRef bits = LLVMConstInt(ctx->i32_ty, cv->data.float_bits & 0xFFFFFFFFu, 0);
            return LLVMConstBitCast(bits, ctx->f32_ty);
        } else {
            LLVMValueRef bits = LLVMConstInt(ctx->i64_ty, cv->data.float_bits, 0);
            return LLVMConstBitCast(bits, ctx->f64_ty);
        }

    case SEMANTIC_CONST_NULL_REF:
        return LLVMConstPointerNull(ctx->ptr_ty);

    case SEMANTIC_CONST_NUMERIC_ADDR: {
        LLVMValueRef iv = LLVMConstInt(ctx->usize_ty, cv->data.addr_bits, 0);
        return LLVMConstIntToPtr(iv, ctx->ptr_ty);
    }

    case SEMANTIC_CONST_RODATA_PTR: {
        LLVMValueRef base = ir_get_rodata_global(ctx, cv->data.rodata_ptr.rodata_id);
        if (base == NULL) return NULL;
        if (cv->data.rodata_ptr.byte_offset == 0u) return base;
        LLVMValueRef off = LLVMConstInt(ctx->usize_ty, cv->data.rodata_ptr.byte_offset, 0);
        return LLVMConstGEP2(ctx->i8_ty, base, &off, 1);
    }

    case SEMANTIC_CONST_GLOBAL_ADDR: {
        if (cv->data.global_addr.global_id >= ctx->program->globals.count) {
            ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, NULL, (Span){0, 0}, "invalid global_id in const");
            return NULL;
        }
        LLVMValueRef base = ctx->globals[cv->data.global_addr.global_id];
        if (cv->data.global_addr.byte_offset == 0u) return base;
        LLVMValueRef off = LLVMConstInt(ctx->usize_ty, cv->data.global_addr.byte_offset, 0);
        return LLVMConstGEP2(ctx->i8_ty, base, &off, 1);
    }

    case SEMANTIC_CONST_FUNC_ADDR:
        if (cv->data.func_id >= ctx->program->functions.count) {
            ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, NULL, (Span){0, 0}, "invalid func_id in const");
            return NULL;
        }
        return ctx->functions[cv->data.func_id];

    case SEMANTIC_CONST_UNION_BYTES: {
        LLVMValueRef raw = ir_const_bytes(
            ctx->llvm_ctx,
            cv->data.union_bytes.data,
            cv->data.union_bytes.length
        );
        return LLVMConstStructInContext(ctx->llvm_ctx, &raw, 1, 1);
    }

    case SEMANTIC_CONST_COMPOSITE: {
        if (t->kind == SEMANTIC_TYPE_STRUCT) {
            const IrStructFieldMap *map = &ctx->struct_maps[cv->type_id];
            size_t fc = cv->data.composite.elements.count;
            uint32_t ecnt = map->llvm_elem_count;
            LLVMValueRef *elems = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, ecnt, sizeof(LLVMValueRef));
            LLVMValueRef *field_vals = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, fc > 0 ? fc : 1u, sizeof(LLVMValueRef));
            for (uint32_t k = 0; k < ecnt; ++k) {
                LLVMTypeRef ety = LLVMStructGetTypeAtIndex(lty, k);
                elems[k] = LLVMConstNull(ety);
            }
            bool exact_named = true;
            for (size_t i = 0; i < fc; ++i) {
                LLVMValueRef fv = ir_lower_const_value(ctx, &cv->data.composite.elements.data[i]);
                if (fv == NULL) return NULL;
                field_vals[i] = fv;
                uint32_t lidx = map->llvm_indices[i];
                if (LLVMTypeOf(fv) != LLVMStructGetTypeAtIndex(lty, lidx)) {
                    exact_named = false;
                }
                elems[lidx] = fv;
            }
            if (exact_named) {
                return LLVMConstNamedStruct(lty, elems, ecnt);
            }
            /* Exact packed fallback using semantic field offsets so alignment changes in nested
             * packed union/variant/array relocatable constants can never shift field offsets. */
            LLVMValueRef *packed_elems = (LLVMValueRef *)ae_arena_calloc(
                ctx->scratch_arena, fc * 2u + 1u, sizeof(LLVMValueRef)
            );
            unsigned pcnt = 0;
            uint64_t cur = 0;
            for (size_t i = 0; i < fc; ++i) {
                uint64_t foff = t->data.record.fields.data[i].offset;
                if (foff < cur) {
                    ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0},
                                  "struct const field offset precedes cursor");
                    return NULL;
                }
                if (foff > cur) {
                    packed_elems[pcnt++] = LLVMConstNull(LLVMArrayType2(ctx->i8_ty, foff - cur));
                    cur = foff;
                }
                packed_elems[pcnt++] = field_vals[i];
                cur += LLVMABISizeOfType(ctx->target_data, LLVMTypeOf(field_vals[i]));
            }
            if (cur > t->size) {
                ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0},
                              "struct const exceeds semantic size");
                return NULL;
            }
            if (t->size > cur) {
                packed_elems[pcnt++] = LLVMConstNull(LLVMArrayType2(ctx->i8_ty, t->size - cur));
            }
            return LLVMConstStructInContext(ctx->llvm_ctx, packed_elems, pcnt, 1);
        }

        if (t->kind == SEMANTIC_TYPE_ARRAY) {
            size_t len = cv->data.composite.elements.count;
            LLVMTypeRef ety = ir_get_llvm_type(ctx, t->data.array_info.element_type_id);
            LLVMValueRef *elems = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, len, sizeof(LLVMValueRef));
            bool exact_arr = true;
            for (size_t i = 0; i < len; ++i) {
                elems[i] = ir_lower_const_value(ctx, &cv->data.composite.elements.data[i]);
                if (elems[i] == NULL) return NULL;
                if (LLVMTypeOf(elems[i]) != ety) exact_arr = false;
            }
            if (exact_arr) {
                return LLVMConstArray2(ety, elems, (uint64_t)len);
            }
            return LLVMConstStructInContext(ctx->llvm_ctx, elems, (unsigned)len, 1);
        }

        if (t->kind == SEMANTIC_TYPE_SIMD || t->kind == SEMANTIC_TYPE_SIMD_MASK) {
            size_t len = cv->data.composite.elements.count;
            LLVMValueRef *elems = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, len, sizeof(LLVMValueRef));
            for (size_t i = 0; i < len; ++i) {
                elems[i] = ir_lower_const_value(ctx, &cv->data.composite.elements.data[i]);
                if (elems[i] == NULL) return NULL;
            }
            return LLVMConstVector(elems, (unsigned)len);
        }

        if (t->kind == SEMANTIC_TYPE_VARIANT) {
            uint32_t cidx = cv->data.composite.variant_case_index;
            const SemanticVariantCaseLayout *vc = &t->data.variant_info.cases.data[cidx];
            SemanticTypeId tag_tid = t->data.variant_info.tag_type_id;
            LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, tag_tid);
            uint64_t tag_sz = ctx->program->types.data[tag_tid].size;
            uint64_t poff = t->data.variant_info.payload_offset;
            const IrVariantLayoutInfo *vinfo = &ctx->variant_info[cv->type_id];

            LLVMValueRef pv = NULL;
            if (cv->data.composite.elements.count == 1) {
                pv = ir_lower_const_value(ctx, &cv->data.composite.elements.data[0]);
                if (pv == NULL) return NULL;
            }

            /* Emit non-packed constant matching lty directly when layout & payload type match */
            if (vinfo->is_unit_only) {
                unsigned ecnt = LLVMCountStructElementTypes(lty);
                LLVMValueRef parts[2];
                parts[0] = LLVMConstInt(tag_ty, vc->tag_value, 0);
                for (unsigned k = 1u; k < ecnt; ++k) {
                    parts[k] = LLVMConstNull(LLVMStructGetTypeAtIndex(lty, k));
                }
                return LLVMConstStructInContext(ctx->llvm_ctx, parts, ecnt, 0);
            }
            if (vinfo->is_direct_payload) {
                LLVMTypeRef expected_pty = LLVMStructGetTypeAtIndex(lty, vinfo->payload_index);
                if (pv == NULL || LLVMTypeOf(pv) == expected_pty) {
                    unsigned ecnt = LLVMCountStructElementTypes(lty);
                    LLVMValueRef parts[3];
                    parts[0] = LLVMConstInt(tag_ty, vc->tag_value, 0);
                    parts[vinfo->payload_index] = (pv != NULL) ? pv : LLVMConstNull(expected_pty);
                    for (unsigned k = vinfo->payload_index + 1u; k < ecnt; ++k) {
                        parts[k] = LLVMConstNull(LLVMStructGetTypeAtIndex(lty, k));
                    }
                    return LLVMConstStructInContext(ctx->llvm_ctx, parts, ecnt, 0);
                }
            }

            LLVMValueRef parts[4];
            unsigned pcnt = 0;
            parts[pcnt++] = LLVMConstInt(tag_ty, vc->tag_value, 0);
            if (poff > tag_sz) {
                parts[pcnt++] = LLVMConstNull(LLVMArrayType2(ctx->i8_ty, poff - tag_sz));
            }
            uint64_t cur = poff;
            if (pv != NULL) {
                parts[pcnt++] = pv;
                cur += LLVMABISizeOfType(ctx->target_data, LLVMTypeOf(pv));
            }
            if (t->size > cur) {
                parts[pcnt++] = LLVMConstNull(LLVMArrayType2(ctx->i8_ty, t->size - cur));
            }
            return LLVMConstStructInContext(ctx->llvm_ctx, parts, pcnt, 1);
        }

        if (t->kind == SEMANTIC_TYPE_UNION) {
            if (cv->data.composite.elements.count != 1) {
                ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, NULL, (Span){0, 0}, "union const must have 1 active field");
                return NULL;
            }
            LLVMValueRef fv = ir_lower_const_value(ctx, &cv->data.composite.elements.data[0]);
            if (fv == NULL) return NULL;
            uint64_t fsz = LLVMABISizeOfType(ctx->target_data, LLVMTypeOf(fv));
            LLVMValueRef parts[2];
            unsigned pcnt = 0;
            parts[pcnt++] = fv;
            if (t->size > fsz) {
                parts[pcnt++] = LLVMConstNull(LLVMArrayType2(ctx->i8_ty, t->size - fsz));
            }
            return LLVMConstStructInContext(ctx->llvm_ctx, parts, pcnt, 1);
        }
    }
    }

    ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, NULL, (Span){0, 0}, "unsupported SemanticConstKind");
    return NULL;
}

bool ir_init_globals(IrContext *ctx) {
    if (ctx->skip_all_decls) return true;
    size_t gcnt = ctx->program->globals.count;
    for (size_t i = 0; i < gcnt; ++i) {
        if (!ir_global_is_reachable(ctx, (SemanticGlobalId)i)) continue;
        const SemanticGlobal *g = &ctx->program->globals.data[i];
        if (!g->has_initializer || g->storage_kind == SEMANTIC_GLOBAL_EXTERNAL) continue;
        if (!ir_project_is_local(ctx, g->project_id)) continue;

        LLVMValueRef init_val = ir_lower_const_value(ctx, &g->initializer);
        if (init_val == NULL || ctx->has_error) return false;

        LLVMValueRef gv = ctx->globals[i];
        LLVMTypeRef decl_ty = LLVMGlobalGetValueType(gv);
        LLVMTypeRef init_ty = LLVMTypeOf(init_val);

        if (init_ty != decl_ty) {
            /* Concrete packed union/variant initializer with relocatable ptr: swap global value type safely */
            uint64_t expected_sz = ctx->program->types.data[g->storage_type_id].size;
            uint64_t actual_sz = LLVMABISizeOfType(ctx->target_data, init_ty);
            if (actual_sz != expected_sz) {
                char msg[256];
                snprintf(msg, sizeof(msg), "global initializer size mismatch: LLVM=%llu semantic=%llu",
                         (unsigned long long)actual_sz, (unsigned long long)expected_sz);
                ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, g->source, g->span, msg);
                return false;
            }
            LLVMValueRef new_gv = LLVMAddGlobal(ctx->module, init_ty, "");
            LLVMSetAlignment(new_gv, ir_align_u(ctx->program->types.data[g->storage_type_id].align));
            LLVMSetGlobalConstant(new_gv, g->storage_kind == SEMANTIC_GLOBAL_STATIC_CONST ? 1 : 0);
            if (g->storage_kind == SEMANTIC_GLOBAL_THREAD_LOCAL) {
                LLVMSetThreadLocal(new_gv, 1);
            }
            apply_global_linkage_and_vis(ctx, new_gv, g->linkage, g->is_entry_project, true);
            LLVMSetInitializer(new_gv, init_val);
            LLVMReplaceAllUsesWith(gv, new_gv);
            LLVMDeleteGlobal(gv);
            LLVMSetValueName2(new_gv, (const char *)g->link_name.data, g->link_name.length);
            for (size_t k = 0; k < gcnt; ++k) {
                if (ctx->globals[k] == gv) {
                    ctx->globals[k] = new_gv;
                }
            }
        } else {
            LLVMSetInitializer(gv, init_val);
        }

        ir_debug_emit_global(ctx, g, ctx->globals[i]);
    }
    return true;
}
