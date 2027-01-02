#include "ir_internal.h"

#include <string.h>

/* ========================================================================= */
/* Whole-program reachability analysis (BFS from @entry / @test / @export)   */
/* ========================================================================= */
typedef struct IrReachState {
    const SemanticProgram *prog;
    bool *fn_vis;
    bool *glob_vis;
    SemanticFunctionId *fn_q;
    size_t fn_q_tail;
    SemanticGlobalId *glob_q;
    size_t glob_q_tail;
} IrReachState;

static void reach_mark_fn(IrReachState *st, SemanticFunctionId fid) {
    if (fid >= st->prog->functions.count) return;
    if (!st->fn_vis[fid]) {
        st->fn_vis[fid] = true;
        st->fn_q[st->fn_q_tail++] = fid;
    }
}

static void reach_mark_glob(IrReachState *st, SemanticGlobalId gid) {
    if (gid >= st->prog->globals.count) return;
    if (!st->glob_vis[gid]) {
        st->glob_vis[gid] = true;
        st->glob_q[st->glob_q_tail++] = gid;
    }
}

static void reach_walk_const(IrReachState *st, const SemanticConstValue *cv) {
    if (cv == NULL) return;
    switch (cv->kind) {
    case SEMANTIC_CONST_GLOBAL_ADDR:
        reach_mark_glob(st, cv->data.global_addr.global_id);
        break;
    case SEMANTIC_CONST_FUNC_ADDR:
        reach_mark_fn(st, cv->data.func_id);
        break;
    case SEMANTIC_CONST_COMPOSITE:
        for (size_t i = 0; i < cv->data.composite.elements.count; ++i) {
            reach_walk_const(st, &cv->data.composite.elements.data[i]);
        }
        break;
    case SEMANTIC_CONST_ZERO:
    case SEMANTIC_CONST_BOOL:
    case SEMANTIC_CONST_INT:
    case SEMANTIC_CONST_FLOAT:
    case SEMANTIC_CONST_NULL_REF:
    case SEMANTIC_CONST_NUMERIC_ADDR:
    case SEMANTIC_CONST_RODATA_PTR:
        break;
    }
}

static void reach_walk_expr(IrReachState *st, const SemanticExpr *e) {
    if (e == NULL) return;
    switch (e->kind) {
    case SEMANTIC_EXPR_CONST:
        reach_walk_const(st, &e->data.const_val);
        break;
    case SEMANTIC_EXPR_LOCAL_REF:
        break;
    case SEMANTIC_EXPR_GLOBAL_REF:
        reach_mark_glob(st, e->data.global_id);
        break;
    case SEMANTIC_EXPR_FUNC_REF:
        reach_mark_fn(st, e->data.func_id);
        break;
    case SEMANTIC_EXPR_UNARY:
        reach_walk_expr(st, e->data.unary.operand);
        break;
    case SEMANTIC_EXPR_BINARY: {
        bool lv = false;
        if (e->data.binary.op == SYNTAX_OPERATOR_LOGICAL_AND &&
            ir_expr_const_bool(e->data.binary.left, &lv) && !lv) {
            break;
        }
        if (e->data.binary.op == SYNTAX_OPERATOR_LOGICAL_OR &&
            ir_expr_const_bool(e->data.binary.left, &lv) && lv) {
            break;
        }
        reach_walk_expr(st, e->data.binary.left);
        reach_walk_expr(st, e->data.binary.right);
        break;
    }
    case SEMANTIC_EXPR_FIELD_ACCESS:
        reach_walk_expr(st, e->data.field_access.base);
        break;
    case SEMANTIC_EXPR_INDEX:
        reach_walk_expr(st, e->data.index_expr.base);
        reach_walk_expr(st, e->data.index_expr.index);
        break;
    case SEMANTIC_EXPR_CALL:
        reach_walk_expr(st, e->data.call.callee);
        for (size_t i = 0; i < e->data.call.arguments.count; ++i) {
            reach_walk_expr(st, e->data.call.arguments.data[i]);
        }
        break;
    case SEMANTIC_EXPR_VARIANT_IS:
        reach_walk_expr(st, e->data.variant_op.base);
        break;
    case SEMANTIC_EXPR_COMPOSITE:
        for (size_t i = 0; i < e->data.composite.items.count; ++i) {
            reach_walk_expr(st, e->data.composite.items.data[i].value);
        }
        break;
    case SEMANTIC_EXPR_BUILTIN:
        reach_walk_expr(st, e->data.builtin.operand);
        reach_walk_expr(st, e->data.builtin.second_operand);
        break;
    case SEMANTIC_EXPR_UNINIT:
        break;
    case SEMANTIC_EXPR_ARRAY_FILL:
        reach_walk_expr(st, e->data.array_fill.element);
        break;
    }
}

static void reach_walk_stmt(IrReachState *st, const SemanticStmt *s) {
    if (s == NULL) return;
    switch (s->kind) {
    case SEMANTIC_STMT_BLOCK:
        for (size_t i = 0; i < s->data.block.statements.count; ++i) {
            reach_walk_stmt(st, s->data.block.statements.data[i]);
        }
        break;
    case SEMANTIC_STMT_LOCAL_INIT:
        reach_walk_expr(st, s->data.local_init.initializer);
        break;
    case SEMANTIC_STMT_SET:
        reach_walk_expr(st, s->data.set_stmt.lhs);
        reach_walk_expr(st, s->data.set_stmt.rhs);
        break;
    case SEMANTIC_STMT_IF: {
        bool const_cond = false;
        if (ir_expr_const_bool(s->data.if_stmt.condition, &const_cond)) {
            if (const_cond) {
                reach_walk_stmt(st, s->data.if_stmt.then_block);
            } else {
                reach_walk_stmt(st, s->data.if_stmt.else_branch);
            }
            break;
        }
        reach_walk_expr(st, s->data.if_stmt.condition);
        reach_walk_stmt(st, s->data.if_stmt.then_block);
        reach_walk_stmt(st, s->data.if_stmt.else_branch);
        break;
    }
    case SEMANTIC_STMT_MATCH:
        reach_walk_expr(st, s->data.match_stmt.scrutinee);
        for (size_t i = 0; i < s->data.match_stmt.arms.count; ++i) {
            reach_walk_stmt(st, s->data.match_stmt.arms.data[i].body_block);
        }
        reach_walk_stmt(st, s->data.match_stmt.else_block);
        break;
    case SEMANTIC_STMT_WHILE:
        reach_walk_expr(st, s->data.while_stmt.condition);
        reach_walk_stmt(st, s->data.while_stmt.body_block);
        break;
    case SEMANTIC_STMT_DEFER:
        reach_walk_stmt(st, s->data.defer_stmt.statement);
        break;
    case SEMANTIC_STMT_RETURN:
        reach_walk_expr(st, s->data.return_stmt.value);
        break;
    case SEMANTIC_STMT_EXPR:
        reach_walk_expr(st, s->data.expr_stmt.expression);
        break;
    case SEMANTIC_STMT_BREAK:
    case SEMANTIC_STMT_CONTINUE:
        break;
    }
}

void ir_compute_reachability_masks(
    const SemanticProgram *prog,
    Arena *arena,
    bool emit_entry_wrapper_any,
    bool emit_trap_runtime_any,
    bool emit_test_runner_any,
    bool **out_fn_reachable,
    bool **out_global_reachable
) {
    size_t fcnt = prog->functions.count;
    size_t gcnt = prog->globals.count;

    IrReachState st;
    memset(&st, 0, sizeof(st));
    st.prog = prog;
    if (fcnt > 0) {
        st.fn_vis = (bool *)ae_arena_calloc(arena, fcnt, sizeof(bool));
        st.fn_q = (SemanticFunctionId *)ae_arena_calloc(arena, fcnt, sizeof(SemanticFunctionId));
    }
    if (gcnt > 0) {
        st.glob_vis = (bool *)ae_arena_calloc(arena, gcnt, sizeof(bool));
        st.glob_q = (SemanticGlobalId *)ae_arena_calloc(arena, gcnt, sizeof(SemanticGlobalId));
    }

    /* Seed roots:
     *  - Test builds: all entry @test cases + runtime test hooks/dispatcher
     *  - Normal builds: @entry (when present)
     *  - Hosted runtime builds: __ae_trap / __ae_trap_at (backtrace pulled transitively via @debug_info())
     *  - All builds: all @export functions and globals across all projects */
    if (prog->kind == SEMANTIC_BUILD_KIND_TEST || emit_test_runner_any) {
        for (size_t i = 0; i < prog->tests.count; ++i) {
            reach_mark_fn(&st, prog->tests.data[i].function_id);
        }
        if (prog->rt_test_fail_id != SEMANTIC_INVALID_ID) reach_mark_fn(&st, prog->rt_test_fail_id);
        if (prog->rt_test_abort_id != SEMANTIC_INVALID_ID) reach_mark_fn(&st, prog->rt_test_abort_id);
        if (prog->rt_test_log_id != SEMANTIC_INVALID_ID) reach_mark_fn(&st, prog->rt_test_log_id);
        if (prog->rt_test_main_id != SEMANTIC_INVALID_ID) reach_mark_fn(&st, prog->rt_test_main_id);
    }
    if (prog->has_entry &&
        (prog->kind == SEMANTIC_BUILD_KIND_NORMAL || emit_entry_wrapper_any)) {
        reach_mark_fn(&st, prog->entry_function_id);
    }
    if (emit_trap_runtime_any || emit_test_runner_any) {
        if (prog->rt_trap_id != SEMANTIC_INVALID_ID) reach_mark_fn(&st, prog->rt_trap_id);
        if (prog->rt_trap_at_id != SEMANTIC_INVALID_ID) reach_mark_fn(&st, prog->rt_trap_at_id);
    }
    for (size_t i = 0; i < fcnt; ++i) {
        if (prog->functions.data[i].linkage == SEMANTIC_LINKAGE_EXPORT) {
            reach_mark_fn(&st, (SemanticFunctionId)i);
        }
    }
    for (size_t i = 0; i < gcnt; ++i) {
        if (prog->globals.data[i].linkage == SEMANTIC_LINKAGE_EXPORT) {
            reach_mark_glob(&st, (SemanticGlobalId)i);
        }
    }

    size_t fn_head = 0u;
    size_t glob_head = 0u;
    while (fn_head < st.fn_q_tail || glob_head < st.glob_q_tail) {
        while (fn_head < st.fn_q_tail) {
            SemanticFunctionId fid = st.fn_q[fn_head++];
            const SemanticFunction *fn = &prog->functions.data[fid];
            if (fn->body != NULL) {
                reach_walk_stmt(&st, fn->body);
            }
        }
        while (glob_head < st.glob_q_tail) {
            SemanticGlobalId gid = st.glob_q[glob_head++];
            const SemanticGlobal *g = &prog->globals.data[gid];
            if (g->has_initializer && g->storage_kind != SEMANTIC_GLOBAL_EXTERNAL) {
                reach_walk_const(&st, &g->initializer);
            }
        }
    }

    *out_fn_reachable = st.fn_vis;
    *out_global_reachable = st.glob_vis;
}

bool ir_compute_module_skip_all_decls(const IrContext *ctx) {
    if (!ctx->options->prune_unreachable || ctx->fn_reachable == NULL) {
        return false;
    }
    /* Fast path: split dependency module with zero reachable local definitions and no runtime hooks */
    if (!ir_is_split_module(ctx) ||
        ctx->options->emit_entry_wrapper ||
        ctx->options->emit_trap_runtime ||
        ctx->options->emit_test_runner) {
        return false;
    }
    const SemanticProgram *prog = ctx->program;
    size_t fcnt = prog->functions.count;
    size_t gcnt = prog->globals.count;
    for (size_t i = 0; i < fcnt; ++i) {
        const SemanticFunction *fn = &prog->functions.data[i];
        if (ctx->fn_reachable[i] && fn->body != NULL && ir_project_is_local(ctx, fn->project_id)) {
            return false;
        }
    }
    for (size_t i = 0; i < gcnt; ++i) {
        const SemanticGlobal *g = &prog->globals.data[i];
        if (ctx->global_reachable[i] && g->has_initializer &&
            g->storage_kind != SEMANTIC_GLOBAL_EXTERNAL &&
            ir_project_is_local(ctx, g->project_id)) {
            return false;
        }
    }
    return true;
}

