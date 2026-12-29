#include "ir_internal.h"

#include <stdio.h>
#include <string.h>

static LLVMTypeRef lower_type_recursive(IrContext *ctx, SemanticTypeId tid);

static LLVMTypeRef lower_complete_struct(IrContext *ctx, const SemanticType *t) {
    LLVMTypeRef st = ctx->llvm_types[t->id];
    size_t fc = t->data.record.fields.count;

    /* First resolve all field LLVM types */
    LLVMTypeRef *ftys = NULL;
    if (fc > 0) {
        ftys = (LLVMTypeRef *)ae_arena_calloc(ctx->scratch_arena, fc, sizeof(LLVMTypeRef));
        for (size_t i = 0; i < fc; ++i) {
            ftys[i] = lower_type_recursive(ctx, t->data.record.fields.data[i].type_id);
            if (ftys[i] == NULL || ctx->has_error) return NULL;
        }
    }

    /* Check if natural (non-packed) layout matches every field offset without interior padding adjustments.
     * IMPORTANT: Never call LLVMStructSetBody more than once after querying LLVMABISizeOfType,
     * because LLVM DataLayout caches StructLayout by StructType* pointer on first query. */
    bool natural_matches = true;
    uint64_t nat_off = 0;
    uint64_t max_nat_align = 1;
    for (size_t i = 0; i < fc; ++i) {
        unsigned fa = LLVMABIAlignmentOfType(ctx->target_data, ftys[i]);
        if (fa == 0u) fa = 1u;
        if ((uint64_t)fa > max_nat_align) max_nat_align = (uint64_t)fa;
        uint64_t rem = nat_off % (uint64_t)fa;
        if (rem != 0u) nat_off += (uint64_t)fa - rem;
        if (nat_off != t->data.record.fields.data[i].offset) {
            natural_matches = false;
            break;
        }
        nat_off += LLVMABISizeOfType(ctx->target_data, ftys[i]);
    }

    uint64_t nat_abi_sz = nat_off;
    if (nat_abi_sz % max_nat_align != 0u) {
        nat_abi_sz += max_nat_align - (nat_abi_sz % max_nat_align);
    }

    uint32_t *idx_map = NULL;
    if (fc > 0) {
        idx_map = (uint32_t *)ae_arena_calloc(ctx->scratch_arena, fc, sizeof(uint32_t));
    }

    if (natural_matches && nat_abi_sz <= t->size) {
        /* Natural layout (with optional explicit trailing pad if @align enlarged struct size) */
        LLVMTypeRef *elems = (LLVMTypeRef *)ae_arena_calloc(ctx->scratch_arena, fc + 1u, sizeof(LLVMTypeRef));
        for (size_t i = 0; i < fc; ++i) {
            elems[i] = ftys[i];
            idx_map[i] = (uint32_t)i;
        }
        unsigned elem_cnt = (unsigned)fc;
        if (nat_abi_sz < t->size) {
            uint64_t pad = t->size - nat_off;
            if (pad > 0u) {
                elems[elem_cnt++] = LLVMArrayType2(ctx->i8_ty, pad);
            }
        }
        LLVMStructSetBody(st, elems, elem_cnt, 0);

        /* Mandatory layout verification against LLVM DataLayout */
        uint64_t abi_sz = LLVMABISizeOfType(ctx->target_data, st);
        if (abi_sz != t->size) {
            char msg[256];
            snprintf(msg, sizeof(msg), "struct type %u size mismatch: LLVM=%llu semantic=%llu",
                     (unsigned)t->id, (unsigned long long)abi_sz, (unsigned long long)t->size);
            ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
            return NULL;
        }
        for (size_t i = 0; i < fc; ++i) {
            uint64_t off = LLVMOffsetOfElement(ctx->target_data, st, idx_map[i]);
            if (off != t->data.record.fields.data[i].offset) {
                char msg[256];
                snprintf(msg, sizeof(msg), "struct type %u field %zu offset mismatch: LLVM=%llu semantic=%llu",
                         (unsigned)t->id, i, (unsigned long long)off,
                         (unsigned long long)t->data.record.fields.data[i].offset);
                ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
                return NULL;
            }
        }
        ctx->struct_maps[t->id].llvm_indices = idx_map;
        ctx->struct_maps[t->id].llvm_elem_count = elem_cnt;
        ctx->struct_maps[t->id].is_packed = false;
        return st;
    }

    /* Fall back to exact packed layout with explicit interior & trailing [pad x i8]
     * (e.g. when a field is a union/variant or @align(N) struct whose LLVM natural align differs from SemanticType.align) */
    LLVMTypeRef *elems = (LLVMTypeRef *)ae_arena_calloc(ctx->scratch_arena, fc * 2u + 1u, sizeof(LLVMTypeRef));
    uint32_t elem_cnt = 0;
    uint64_t cur_off = 0;
    for (size_t i = 0; i < fc; ++i) {
        uint64_t foff = t->data.record.fields.data[i].offset;
        if (foff < cur_off) {
            char msg[256];
            snprintf(msg, sizeof(msg), "struct field %zu offset %llu precedes cursor %llu",
                     i, (unsigned long long)foff, (unsigned long long)cur_off);
            ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
            return NULL;
        }
        if (foff > cur_off) {
            elems[elem_cnt++] = LLVMArrayType2(ctx->i8_ty, foff - cur_off);
            cur_off = foff;
        }
        idx_map[i] = elem_cnt;
        elems[elem_cnt++] = ftys[i];
        cur_off += LLVMABISizeOfType(ctx->target_data, ftys[i]);
    }
    if (cur_off > t->size) {
        char msg[256];
        snprintf(msg, sizeof(msg), "struct size %llu smaller than fields end %llu",
                 (unsigned long long)t->size, (unsigned long long)cur_off);
        ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
        return NULL;
    }
    if (t->size > cur_off) {
        elems[elem_cnt++] = LLVMArrayType2(ctx->i8_ty, t->size - cur_off);
    }

    LLVMStructSetBody(st, elems, elem_cnt, 1);

    /* Mandatory layout verification against LLVM DataLayout */
    uint64_t abi_sz = LLVMABISizeOfType(ctx->target_data, st);
    if (abi_sz != t->size) {
        char msg[256];
        snprintf(msg, sizeof(msg), "struct type %u size mismatch: LLVM=%llu semantic=%llu",
                 (unsigned)t->id, (unsigned long long)abi_sz, (unsigned long long)t->size);
        ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
        return NULL;
    }
    for (size_t i = 0; i < fc; ++i) {
        uint64_t off = LLVMOffsetOfElement(ctx->target_data, st, idx_map[i]);
        if (off != t->data.record.fields.data[i].offset) {
            char msg[256];
            snprintf(msg, sizeof(msg), "struct type %u field %zu offset mismatch: LLVM=%llu semantic=%llu",
                     (unsigned)t->id, i, (unsigned long long)off,
                     (unsigned long long)t->data.record.fields.data[i].offset);
            ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
            return NULL;
        }
    }

    ctx->struct_maps[t->id].llvm_indices = idx_map;
    ctx->struct_maps[t->id].llvm_elem_count = elem_cnt;
    ctx->struct_maps[t->id].is_packed = true;
    return st;
}

static LLVMTypeRef lower_type_recursive(IrContext *ctx, SemanticTypeId tid) {
    if (tid >= ctx->program->types.count) {
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, NULL, (Span){0, 0}, "invalid SemanticTypeId");
        return NULL;
    }
    const SemanticType *t = &ctx->program->types.data[tid];

    /* Complete structs are pre-created as opaque; finish body on first demand */
    if (ctx->llvm_types[tid] != NULL) {
        if (t->kind == SEMANTIC_TYPE_STRUCT && t->is_complete && LLVMIsOpaqueStruct(ctx->llvm_types[tid])) {
            return lower_complete_struct(ctx, t);
        }
        return ctx->llvm_types[tid];
    }

    LLVMTypeRef ty = NULL;
    switch (t->kind) {
    case SEMANTIC_TYPE_BOOL:
    case SEMANTIC_TYPE_I8:
    case SEMANTIC_TYPE_U8:
        ty = ctx->i8_ty;
        break;
    case SEMANTIC_TYPE_I16:
    case SEMANTIC_TYPE_U16:
        ty = ctx->i16_ty;
        break;
    case SEMANTIC_TYPE_I32:
    case SEMANTIC_TYPE_U32:
        ty = ctx->i32_ty;
        break;
    case SEMANTIC_TYPE_I64:
    case SEMANTIC_TYPE_U64:
        ty = ctx->i64_ty;
        break;
    case SEMANTIC_TYPE_ISIZE:
    case SEMANTIC_TYPE_USIZE:
        ty = ctx->usize_ty;
        break;
    case SEMANTIC_TYPE_F32:
        ty = ctx->f32_ty;
        break;
    case SEMANTIC_TYPE_F64:
        ty = ctx->f64_ty;
        break;
    case SEMANTIC_TYPE_SIMD: {
        LLVMTypeRef elem = lower_type_recursive(ctx, t->data.simd_info.element_type_id);
        if (elem == NULL) return NULL;
        ty = LLVMVectorType(elem, t->data.simd_info.lane_count);
        uint64_t abi_sz = LLVMABISizeOfType(ctx->target_data, ty);
        uint64_t abi_al = LLVMABIAlignmentOfType(ctx->target_data, ty);
        if (abi_sz != t->size || abi_al != t->align) {
            char msg[256];
            snprintf(msg, sizeof(msg), "simd type %u layout mismatch: LLVM=(%llu,%llu) semantic=(%llu,%llu)",
                     (unsigned)tid, (unsigned long long)abi_sz, (unsigned long long)abi_al,
                     (unsigned long long)t->size, (unsigned long long)t->align);
            ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
            return NULL;
        }
        break;
    }
    case SEMANTIC_TYPE_SIMD_MASK: {
        const SemanticType *et = &ctx->program->types.data[t->data.simd_info.element_type_id];
        LLVMTypeRef lane_ty = ctx->i8_ty;
        if (et->size == 2u) lane_ty = ctx->i16_ty;
        else if (et->size == 4u) lane_ty = ctx->i32_ty;
        else if (et->size == 8u) lane_ty = ctx->i64_ty;
        ty = LLVMVectorType(lane_ty, t->data.simd_info.lane_count);
        uint64_t abi_sz = LLVMABISizeOfType(ctx->target_data, ty);
        uint64_t abi_al = LLVMABIAlignmentOfType(ctx->target_data, ty);
        if (abi_sz != t->size || abi_al != t->align) {
            char msg[256];
            snprintf(msg, sizeof(msg), "simd mask type %u layout mismatch: LLVM=(%llu,%llu) semantic=(%llu,%llu)",
                     (unsigned)tid, (unsigned long long)abi_sz, (unsigned long long)abi_al,
                     (unsigned long long)t->size, (unsigned long long)t->align);
            ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
            return NULL;
        }
        break;
    }
    case SEMANTIC_TYPE_ENUM:
        ty = lower_type_recursive(ctx, t->data.enum_info.underlying_type_id);
        break;
    case SEMANTIC_TYPE_REFERENCE:
    case SEMANTIC_TYPE_FUNCTION:
        ty = ctx->ptr_ty;
        break;
    case SEMANTIC_TYPE_ARRAY: {
        LLVMTypeRef elem = lower_type_recursive(ctx, t->data.array_info.element_type_id);
        if (elem == NULL) return NULL;
        ty = LLVMArrayType2(elem, t->data.array_info.length);
        uint64_t abi_sz = LLVMABISizeOfType(ctx->target_data, ty);
        if (abi_sz != t->size) {
            char msg[256];
            snprintf(msg, sizeof(msg), "array type %u size mismatch: LLVM=%llu semantic=%llu",
                     (unsigned)tid, (unsigned long long)abi_sz, (unsigned long long)t->size);
            ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
            return NULL;
        }
        break;
    }
    case SEMANTIC_TYPE_UNION: {
        LLVMTypeRef bytes_arr = LLVMArrayType2(ctx->i8_ty, t->size);
        ty = LLVMStructTypeInContext(ctx->llvm_ctx, &bytes_arr, 1, 1);
        uint64_t abi_sz = LLVMABISizeOfType(ctx->target_data, ty);
        if (abi_sz != t->size) {
            char msg[256];
            snprintf(msg, sizeof(msg), "union type %u size mismatch: LLVM=%llu semantic=%llu",
                     (unsigned)tid, (unsigned long long)abi_sz, (unsigned long long)t->size);
            ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
            return NULL;
        }
        break;
    }
    case SEMANTIC_TYPE_VARIANT: {
        LLVMTypeRef tag_ty = lower_type_recursive(ctx, t->data.variant_info.tag_type_id);
        if (tag_ty == NULL) return NULL;
        uint64_t tag_sz = ctx->program->types.data[t->data.variant_info.tag_type_id].size;
        uint64_t poff = t->data.variant_info.payload_offset;
        LLVMTypeRef elems[3];
        unsigned cnt = 0;
        elems[cnt++] = tag_ty;
        if (poff > tag_sz) {
            elems[cnt++] = LLVMArrayType2(ctx->i8_ty, poff - tag_sz);
        }
        if (t->size > poff) {
            elems[cnt++] = LLVMArrayType2(ctx->i8_ty, t->size - poff);
        }
        ty = LLVMStructTypeInContext(ctx->llvm_ctx, elems, cnt, 1);
        uint64_t abi_sz = LLVMABISizeOfType(ctx->target_data, ty);
        if (abi_sz != t->size) {
            char msg[256];
            snprintf(msg, sizeof(msg), "variant type %u size mismatch: LLVM=%llu semantic=%llu",
                     (unsigned)tid, (unsigned long long)abi_sz, (unsigned long long)t->size);
            ir_emit_error(ctx, IR_ERROR_LAYOUT_MISMATCH, NULL, (Span){0, 0}, msg);
            return NULL;
        }
        break;
    }
    case SEMANTIC_TYPE_STRUCT:
        /* Already pre-created in pass 1 */
        return lower_complete_struct(ctx, t);
    }

    ctx->llvm_types[tid] = ty;
    return ty;
}

bool ir_lower_types(IrContext *ctx) {
    size_t n = ctx->program->types.count;
    if (n == 0) return true;

    ctx->llvm_types = (LLVMTypeRef *)ae_arena_calloc(ctx->scratch_arena, n, sizeof(LLVMTypeRef));
    ctx->struct_maps = (IrStructFieldMap *)ae_arena_calloc(ctx->scratch_arena, n, sizeof(IrStructFieldMap));
    ctx->abi_sigs = (IrAbiFnSig **)ae_arena_calloc(ctx->scratch_arena, n, sizeof(IrAbiFnSig *));

    /* Pass 1: pre-create named opaque structs so cyclic &Struct references resolve cleanly */
    for (size_t i = 0; i < n; ++i) {
        const SemanticType *t = &ctx->program->types.data[i];
        if (t->kind == SEMANTIC_TYPE_STRUCT) {
            char name[64];
            snprintf(name, sizeof(name), "struct.%zu", i);
            ctx->llvm_types[i] = LLVMStructCreateNamed(ctx->llvm_ctx, name);
        }
    }

    /* Pass 2: lower all types and verify layouts against LLVM DataLayout */
    for (size_t i = 0; i < n; ++i) {
        if (lower_type_recursive(ctx, (SemanticTypeId)i) == NULL || ctx->has_error) {
            return false;
        }
    }

    return true;
}

LLVMTypeRef ir_get_llvm_type(const IrContext *ctx, SemanticTypeId tid) {
    if (tid >= ctx->program->types.count) return NULL;
    return ctx->llvm_types[tid];
}
