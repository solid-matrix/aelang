#include <stdio.h>
#include <string.h>

#include "test_syntax_helpers.h"

/* Declarations (25) */
static void test_decls(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    /* DECL-001..012: struct/union/variant/enum */
    {
        SyntaxParseResult r = test_parse_str(sm, arena, "d1.ae", "struct S;", NULL);
        const SyntaxStructDecl *d = (const SyntaxStructDecl *)r.program->declarations.data[0];
        TEST_ASSERT_FALSE(d->has_body);
        TEST_ASSERT_EQUAL_size_t(0, d->fields.count);

        r = test_parse_str(sm, arena, "d2.ae", "struct S {}", NULL);
        d = (const SyntaxStructDecl *)r.program->declarations.data[0];
        TEST_ASSERT_TRUE(d->has_body);
        TEST_ASSERT_EQUAL_size_t(0, d->fields.count);

        r = test_parse_str(sm, arena, "d3.ae", "struct S {a:T,}", NULL);
        d = (const SyntaxStructDecl *)r.program->declarations.data[0];
        TEST_ASSERT_TRUE(d->has_body);
        TEST_ASSERT_EQUAL_size_t(1, d->fields.count);
        test_assert_ident(((const SyntaxField *)d->fields.data[0])->name, "a", "DECL-003");

        r = test_parse_str(sm, arena, "d4.ae", "union S;", NULL);
        const SyntaxUnionDecl *u = (const SyntaxUnionDecl *)r.program->declarations.data[0];
        TEST_ASSERT_FALSE(u->has_body);
        r = test_parse_str(sm, arena, "d5.ae", "union S {}", NULL);
        u = (const SyntaxUnionDecl *)r.program->declarations.data[0];
        TEST_ASSERT_TRUE(u->has_body);
        r = test_parse_str(sm, arena, "d6.ae", "union S {a:T,}", NULL);
        u = (const SyntaxUnionDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(1, u->fields.count);

        r = test_parse_str(sm, arena, "d7.ae", "variant S:u8;", NULL);
        const SyntaxVariantDecl *v = (const SyntaxVariantDecl *)r.program->declarations.data[0];
        TEST_ASSERT_FALSE(v->has_body);
        r = test_parse_str(sm, arena, "d8.ae", "variant S:u8 {}", NULL);
        v = (const SyntaxVariantDecl *)r.program->declarations.data[0];
        TEST_ASSERT_TRUE(v->has_body);
        r = test_parse_str(sm, arena, "d9.ae", "variant S:u8 {A,B:T,}", NULL);
        v = (const SyntaxVariantDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(2, v->cases.count);
        TEST_ASSERT_NULL(((const SyntaxVariantCase *)v->cases.data[0])->payload_type);
        TEST_ASSERT_NOT_NULL(((const SyntaxVariantCase *)v->cases.data[1])->payload_type);

        r = test_parse_str(sm, arena, "d10.ae", "enum S:u8;", NULL);
        const SyntaxEnumDecl *e = (const SyntaxEnumDecl *)r.program->declarations.data[0];
        TEST_ASSERT_FALSE(e->has_body);
        TEST_ASSERT_NOT_NULL(e->underlying_type);
        r = test_parse_str(sm, arena, "d11.ae", "enum S:u8 {}", NULL);
        e = (const SyntaxEnumDecl *)r.program->declarations.data[0];
        TEST_ASSERT_TRUE(e->has_body);
        r = test_parse_str(sm, arena, "d12.ae", "enum S:u8 {A,B=2,}", NULL);
        e = (const SyntaxEnumDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(2, e->members.count);
        TEST_ASSERT_NULL(((const SyntaxEnumMember *)e->members.data[0])->value);
        TEST_ASSERT_NOT_NULL(((const SyntaxEnumMember *)e->members.data[1])->value);
    }

    /* DECL-013..025 */
    {
        SyntaxParseResult r = test_parse_str(sm, arena, "d13.ae", "let x:T;", NULL);
        const SyntaxLetDecl *l = (const SyntaxLetDecl *)r.program->declarations.data[0];
        TEST_ASSERT_NULL(l->associated);
        TEST_ASSERT_NULL(l->initializer);

        r = test_parse_str(sm, arena, "d14.ae", "let A::x:T=0;", NULL);
        l = (const SyntaxLetDecl *)r.program->declarations.data[0];
        TEST_ASSERT_NOT_NULL(l->associated);
        test_assert_ident(l->associated->type_name, "A", "DECL-014");
        TEST_ASSERT_NOT_NULL(l->initializer);

        r = test_parse_str(sm, arena, "d15.ae", "func f();", NULL);
        const SyntaxFuncDecl *f = (const SyntaxFuncDecl *)r.program->declarations.data[0];
        TEST_ASSERT_NULL(f->body);
        TEST_ASSERT_NULL(f->associated);
        TEST_ASSERT_NULL(f->calling_convention);
        TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_NONE, f->return_kind);
        TEST_ASSERT_NULL(f->return_type);

        r = test_parse_str(sm, arena, "d16.ae", "func f() {}", NULL);
        f = (const SyntaxFuncDecl *)r.program->declarations.data[0];
        TEST_ASSERT_NOT_NULL(f->body);
        TEST_ASSERT_EQUAL_size_t(0, f->body->statements.count);

        r = test_parse_str(sm, arena, "d17.ae", "func A::f();", NULL);
        f = (const SyntaxFuncDecl *)r.program->declarations.data[0];
        test_assert_ident(f->associated->type_name, "A", "DECL-017");
        TEST_ASSERT_EQUAL_size_t(0, f->associated->generic_names.count);

        r = test_parse_str(sm, arena, "d18.ae", "func A$[T]::f$[U]();", NULL);
        f = (const SyntaxFuncDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(1, f->associated->generic_names.count);
        TEST_ASSERT_EQUAL_size_t(1, f->generic_parameters.count);

        r = test_parse_str(sm, arena, "d19.ae", "func f(@a x:T,y:U) c:T;", NULL);
        f = (const SyntaxFuncDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(2, f->parameters.count);
        TEST_ASSERT_EQUAL_size_t(1, ((const SyntaxCallParameter *)f->parameters.data[0])->annotations.count);
        test_assert_ident(f->calling_convention, "c", "DECL-019");
        TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_TYPE, f->return_kind);
        TEST_ASSERT_NOT_NULL(f->return_type);

        r = test_parse_str(sm, arena, "d20.ae", "func f() require T::f() require U::g(T):U;", NULL);
        f = (const SyntaxFuncDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(2, f->require_clauses.count);
        const SyntaxCapabilityRequire *rc0 = (const SyntaxCapabilityRequire *)f->require_clauses.data[0];
        const SyntaxCapabilityRequire *rc1 = (const SyntaxCapabilityRequire *)f->require_clauses.data[1];
        TEST_ASSERT_EQUAL_size_t(0, rc0->parameter_types.count);
        TEST_ASSERT_NULL(rc0->calling_convention);
        TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_NONE, rc0->return_kind);
        TEST_ASSERT_NULL(rc0->return_type);
        TEST_ASSERT_EQUAL_size_t(1, rc1->parameter_types.count);
        TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_TYPE, rc1->return_kind);
        TEST_ASSERT_NOT_NULL(rc1->return_type);

        r = test_parse_str(sm, arena, "d21.ae", "@a @b(1) struct S$[T,N:usize]{@x v:T}", NULL);
        const SyntaxStructDecl *sd = (const SyntaxStructDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(2, sd->annotations.count);
        TEST_ASSERT_EQUAL_size_t(2, sd->generic_parameters.count);
        TEST_ASSERT_NULL(((const SyntaxGenericParameter *)sd->generic_parameters.data[0])->type);
        TEST_ASSERT_NOT_NULL(((const SyntaxGenericParameter *)sd->generic_parameters.data[1])->type);
        TEST_ASSERT_EQUAL_size_t(1, ((const SyntaxField *)sd->fields.data[0])->annotations.count);

        r = test_parse_str(sm, arena, "d22.ae", "union U$[T]{x:T} variant V$[T]:u8{@a A:T} enum E:u8{@b X}", NULL);
        TEST_ASSERT_EQUAL_size_t(3, r.program->declarations.count);

        test_assert_ok_str("let x:Unknown=999999999999999999999999999;");

        r = test_parse_str(sm, arena, "d24.ae", "func f() require T::f(i32) cdecl: i32 require U::g() system;", NULL);
        f = (const SyntaxFuncDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(2, f->require_clauses.count);
        test_assert_ident(((const SyntaxCapabilityRequire *)f->require_clauses.data[0])->calling_convention, "cdecl", "DECL-024a");
        test_assert_ident(((const SyntaxCapabilityRequire *)f->require_clauses.data[1])->calling_convention, "system", "DECL-024b");
        TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_NONE, ((const SyntaxCapabilityRequire *)f->require_clauses.data[1])->return_kind);
        TEST_ASSERT_NULL(((const SyntaxCapabilityRequire *)f->require_clauses.data[1])->return_type);

        r = test_parse_str(sm, arena, "d25.ae", "func f$[T](x: T): T;", NULL);
        f = (const SyntaxFuncDecl *)r.program->declarations.data[0];
        TEST_ASSERT_NULL(f->associated);
        test_assert_ident(f->name, "f", "DECL-025");
        TEST_ASSERT_EQUAL_size_t(1, f->generic_parameters.count);
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

/* Names & Generics (19) */
static void test_names(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    static const char *const ok_name_exprs[] = {
        "let x: T = x;",
        "let x: T = A::B;",
        "let x: T = A::B::C;",
        "let x: T = A$[T]::B$[U];",
        "let x: T = A.x;",
        "let x: T = A::x;",
        "let x: T = @foo(1);",
        "let x: T = @foo();",
        "let x: T = @foo(x);",
        "let x: T = @foo(x)(y);",
        "let x: T = @foo(A::B);",
        "let x: T = @foo(&T);",
        "let x: T = @foo(Array$[T, 4u]);",
        "let x: T = @foo(Array$[T, 4u]{});",
        "let x: T = @foo(&func());",
        "let x: T = A$[T,1+2,&U];",
        "let x: T = @unknown(1,2);",
        "let x: T = @foo(Array$[T, 4u]{}[0]);",
        "let x: T = @foo(Array$[T, 4u]{} == a);",
    };
    const SyntaxKind expected_root_kinds[] = {
        SYNTAX_KIND_NAMED,
        SYNTAX_KIND_NAMED,
        SYNTAX_KIND_NAMED,
        SYNTAX_KIND_NAMED,
        SYNTAX_KIND_DOT_EXPR,
        SYNTAX_KIND_NAMED,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_CALL_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_NAMED,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
        SYNTAX_KIND_BUILTIN_EXPR,
    };

    for (size_t i = 0; i < sizeof(ok_name_exprs) / sizeof(ok_name_exprs[0]); ++i) {
        char path[32];
        snprintf(path, sizeof(path), "nm_%zu.ae", i);
        SyntaxParseResult r = test_parse_str(sm, arena, path, ok_name_exprs[i], NULL);
        TEST_ASSERT_NOT_NULL_MESSAGE(r.program, ok_name_exprs[i]);
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_INT_MESSAGE(expected_root_kinds[i], d->initializer->kind, ok_name_exprs[i]);
        if (i == 6 || i == 7) {
            TEST_ASSERT_EQUAL_size_t(i == 6 ? 1 : 0, ((const SyntaxBuiltinExpr *)d->initializer)->arguments.count);
        } else if (i == 11) {
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_REFERENCE_TYPE, ((const SyntaxBuiltinExpr *)d->initializer)->arguments.data[0]->kind);
        } else if (i == 12) {
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_NAMED, ((const SyntaxBuiltinExpr *)d->initializer)->arguments.data[0]->kind);
        } else if (i == 13) {
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_COMPOSITE_LITERAL_EXPR, ((const SyntaxBuiltinExpr *)d->initializer)->arguments.data[0]->kind);
        } else if (i == 14) {
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_FUNC_TYPE, ((const SyntaxBuiltinExpr *)d->initializer)->arguments.data[0]->kind);
        } else if (i == 17) {
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INDEX_EXPR, ((const SyntaxBuiltinExpr *)d->initializer)->arguments.data[0]->kind);
        } else if (i == 18) {
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, ((const SyntaxBuiltinExpr *)d->initializer)->arguments.data[0]->kind);
        }
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

/* Types (17) */
static void test_types(void) {
    static const struct {
        const char *code;
        SyntaxKind kind;
    } ok_types[] = {
        {"let x:T;", SYNTAX_KIND_NAMED},
        {"let x:A::B;", SYNTAX_KIND_NAMED},
        {"let x:&T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&readonly T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&writeonly T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&noaccess T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:& &T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&&T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&&readonly T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&&func();", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&&&T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&&&&T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&readonly &&T;", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:Array$[T, 4u];", SYNTAX_KIND_NAMED},
        {"let x:Array$[T, N+1];", SYNTAX_KIND_NAMED},
        {"let x:Array$[Array$[T, 3u], 2u];", SYNTAX_KIND_NAMED},
        {"let x:&func();", SYNTAX_KIND_FUNC_TYPE},
        {"let x:&func(T,U)c:V;", SYNTAX_KIND_FUNC_TYPE},
        {"let x:& &func();", SYNTAX_KIND_REFERENCE_TYPE},
        {"let x:&func():&T;", SYNTAX_KIND_FUNC_TYPE},
        {"let x:&readonly Array$[T, 4u];", SYNTAX_KIND_REFERENCE_TYPE},
    };
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    for (size_t i = 0; i < sizeof(ok_types) / sizeof(ok_types[0]); ++i) {
        char path[32];
        snprintf(path, sizeof(path), "ty_%zu.ae", i);
        SyntaxParseResult r = test_parse_str(sm, arena, path, ok_types[i].code, NULL);
        TEST_ASSERT_NOT_NULL_MESSAGE(r.program, ok_types[i].code);
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_INT_MESSAGE(ok_types[i].kind, d->type->kind, ok_types[i].code);
        if (i == 2) TEST_ASSERT_EQUAL_INT(SYNTAX_REFERENCE_MODIFIER_READWRITE, ((const SyntaxReferenceType *)d->type)->modifier);
        if (i == 3) TEST_ASSERT_EQUAL_INT(SYNTAX_REFERENCE_MODIFIER_READONLY, ((const SyntaxReferenceType *)d->type)->modifier);
        if (i == 4) TEST_ASSERT_EQUAL_INT(SYNTAX_REFERENCE_MODIFIER_WRITEONLY, ((const SyntaxReferenceType *)d->type)->modifier);
        if (i == 5) TEST_ASSERT_EQUAL_INT(SYNTAX_REFERENCE_MODIFIER_NOACCESS, ((const SyntaxReferenceType *)d->type)->modifier);
        if (i == 7) {
            /* &&T: exact 1-byte spans for outer [6,9) and inner [7,9) */
            const SyntaxReferenceType *outer = (const SyntaxReferenceType *)d->type;
            TEST_ASSERT_EQUAL_INT(SYNTAX_REFERENCE_MODIFIER_READWRITE, outer->modifier);
            test_assert_span(outer->header.span, 6, 9, "&&T outer");
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_REFERENCE_TYPE, outer->referenced_type->kind);
            const SyntaxReferenceType *inner = (const SyntaxReferenceType *)outer->referenced_type;
            TEST_ASSERT_EQUAL_INT(SYNTAX_REFERENCE_MODIFIER_READWRITE, inner->modifier);
            test_assert_span(inner->header.span, 7, 9, "&&T inner");
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_NAMED, inner->referenced_type->kind);
        }
        if (i == 8) {
            /* &&readonly T: outer RW, inner RO */
            const SyntaxReferenceType *outer = (const SyntaxReferenceType *)d->type;
            TEST_ASSERT_EQUAL_INT(SYNTAX_REFERENCE_MODIFIER_READWRITE, outer->modifier);
            const SyntaxReferenceType *inner = (const SyntaxReferenceType *)outer->referenced_type;
            TEST_ASSERT_EQUAL_INT(SYNTAX_REFERENCE_MODIFIER_READONLY, inner->modifier);
        }
        if (i == 9) {
            /* &&func(): outer RW ref to FuncType */
            const SyntaxReferenceType *outer = (const SyntaxReferenceType *)d->type;
            TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_FUNC_TYPE, outer->referenced_type->kind);
            test_assert_span(outer->referenced_type->span, 7, 14, "&&func() inner");
        }
        if (i == 18) TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_FUNC_TYPE, ((const SyntaxReferenceType *)d->type)->referenced_type->kind);
    }
    /* &&T in TypeOrExpr position (generic args & builtins) + coexistence with binary && */
    {
        SyntaxParseResult r = test_parse_str(
            sm, arena, "amp_amp_expr.ae",
            "let x: Option$[&&T] = @null(&&func());\n"
            "let b: bool = p && q;\n",
            NULL
        );
        TEST_ASSERT_NOT_NULL(r.program);
        TEST_ASSERT_EQUAL_size_t(2u, r.program->declarations.count);
        const SyntaxLetDecl *d0 = (const SyntaxLetDecl *)r.program->declarations.data[0];
        const SyntaxNameSegment *seg = (const SyntaxNameSegment *)((const SyntaxNamed *)d0->type)->segments.data[0];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_REFERENCE_TYPE, seg->generic_arguments.data[0]->kind);
        const SyntaxBuiltinExpr *bi = (const SyntaxBuiltinExpr *)d0->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_REFERENCE_TYPE, bi->arguments.data[0]->kind);
        const SyntaxLetDecl *d1 = (const SyntaxLetDecl *)r.program->declarations.data[1];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, d1->initializer->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_LOGICAL_AND, ((const SyntaxBinaryExpr *)d1->initializer)->op);
    }
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);

    test_assert_err_str("let x:&&;", SYNTAX_ERROR_EXPECTED_TYPE, 8, 8);
    test_assert_err_str("let x:&&never;", SYNTAX_ERROR_EXPECTED_TYPE, 8, 8);
    test_assert_err_str("let x:[4]T;", SYNTAX_ERROR_EXPECTED_TYPE, 6, 6);
    test_assert_err_str("let x:T=[4]T{};", SYNTAX_ERROR_EXPECTED_EXPRESSION, 8, 8);
}

/* Expressions (43) */
static void test_exprs(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    /* EXPR-001..005: Unary (unary '+' is forbidden) */
    test_assert_err_str("let x: T = +b;", SYNTAX_ERROR_EXPECTED_EXPRESSION, 11, 11);
    static const struct { const char *code; SyntaxOperator op; } unaries[] = {
        {"let x: T = -b;", SYNTAX_OPERATOR_NEGATIVE},
        {"let x: T = !b;", SYNTAX_OPERATOR_LOGICAL_NOT},
        {"let x: T = ~b;", SYNTAX_OPERATOR_BITWISE_NOT},
        {"let x: T = *b;", SYNTAX_OPERATOR_DEREFERENCE},
    };
    for (size_t i = 0; i < 4; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "u_%zu.ae", i);
        SyntaxParseResult r = test_parse_str(sm, arena, path, unaries[i].code, NULL);
        const SyntaxUnaryExpr *u = (const SyntaxUnaryExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_UNARY_EXPR, u->header.kind);
        TEST_ASSERT_EQUAL_INT(unaries[i].op, u->op);
    }

    /* EXPR-006..023: Binary */
    static const struct { const char *code; SyntaxOperator op; } binaries[] = {
        {"let x: T = a+b;", SYNTAX_OPERATOR_ADD},
        {"let x: T = a-b;", SYNTAX_OPERATOR_SUBTRACT},
        {"let x: T = a*b;", SYNTAX_OPERATOR_MULTIPLY},
        {"let x: T = a/b;", SYNTAX_OPERATOR_DIVIDE},
        {"let x: T = a%b;", SYNTAX_OPERATOR_REMAINDER},
        {"let x: T = a&b;", SYNTAX_OPERATOR_BITWISE_AND},
        {"let x: T = a|b;", SYNTAX_OPERATOR_BITWISE_OR},
        {"let x: T = a^b;", SYNTAX_OPERATOR_BITWISE_XOR},
        {"let x: T = a<<b;", SYNTAX_OPERATOR_SHIFT_LEFT},
        {"let x: T = a>>b;", SYNTAX_OPERATOR_SHIFT_RIGHT},
        {"let x: T = a==b;", SYNTAX_OPERATOR_EQUAL},
        {"let x: T = a!=b;", SYNTAX_OPERATOR_NOT_EQUAL},
        {"let x: T = a<b;", SYNTAX_OPERATOR_LESS},
        {"let x: T = a>b;", SYNTAX_OPERATOR_GREATER},
        {"let x: T = a<=b;", SYNTAX_OPERATOR_LESS_EQUAL},
        {"let x: T = a>=b;", SYNTAX_OPERATOR_GREATER_EQUAL},
        {"let x: T = a&&b;", SYNTAX_OPERATOR_LOGICAL_AND},
        {"let x: T = a||b;", SYNTAX_OPERATOR_LOGICAL_OR},
    };
    for (size_t i = 0; i < 18; ++i) {
        char path[32];
        snprintf(path, sizeof(path), "b_%zu.ae", i);
        SyntaxParseResult r = test_parse_str(sm, arena, path, binaries[i].code, NULL);
        const SyntaxBinaryExpr *b = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, b->header.kind);
        TEST_ASSERT_EQUAL_INT(binaries[i].op, b->op);
        test_assert_span(b->op_span, b->left->span.end, b->right->span.begin, binaries[i].code);
    }

    /* EXPR-024..043 */
    test_assert_ok_str("let x: T = -42;");
    test_assert_err_str("let x: T = +42;", SYNTAX_ERROR_EXPECTED_EXPRESSION, 11, 11);
    test_assert_ok_str("let x: T = ((x));");
    test_assert_ok_str("let x: T = true;");
    test_assert_ok_str("let x: T = false;");
    test_assert_ok_str("let x: T = T{};");
    test_assert_ok_str("let x: T = T{1,2,};");
    test_assert_ok_str("let x: T = T{x=1,y=2,};");
    test_assert_ok_str("let x: T = Array$[T, 2u]{1,2};");
    test_assert_ok_str("let x: T = f();");
    test_assert_ok_str("let x: T = !-a;");

    /* Precedence & associativity assertions: 027, 028, 029, 030, 037, 040, 041, 042, 043 */
    {
        SyntaxParseResult r = test_parse_str(sm, arena, "e27.ae", "let x: T = a-b-c;", NULL);
        const SyntaxBinaryExpr *b = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_SUBTRACT, b->op);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, b->left->kind);

        r = test_parse_str(sm, arena, "e28.ae", "let x: T = a+b*c;", NULL);
        b = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_ADD, b->op);
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_MULTIPLY, ((const SyntaxBinaryExpr *)b->right)->op);

        r = test_parse_str(sm, arena, "e29.ae", "let x: T = a as ::A is ::B;", NULL);
        const SyntaxIsExpr *ie = (const SyntaxIsExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_IS_EXPR, ie->header.kind);
        test_assert_ident(ie->case_name, "B", "e29 is case");
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_AS_EXPR, ie->expression->kind);
        test_assert_ident(((const SyntaxAsExpr *)ie->expression)->case_name, "A", "e29 as case");

        r = test_parse_str(sm, arena, "e30.ae", "let x: T = foo.bar(42)[0];", NULL);
        const SyntaxIndexExpr *idx = (const SyntaxIndexExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INDEX_EXPR, idx->header.kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_CALL_EXPR, idx->expression->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_DOT_EXPR, ((const SyntaxCallExpr *)idx->expression)->callee->kind);

        r = test_parse_str(sm, arena, "e37.ae", "let x: T = a+a;", NULL);
        b = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_NOT_EQUAL(b->left, b->right);
        TEST_ASSERT_NOT_EQUAL(b->left->span.begin, b->right->span.begin);

        r = test_parse_str(sm, arena, "e40.ae", "let x: T = a|b&c;", NULL);
        b = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_BITWISE_OR, b->op);
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_BITWISE_AND, ((const SyntaxBinaryExpr *)b->right)->op);

        r = test_parse_str(sm, arena, "e41.ae", "let x: T = a<<b+c;", NULL);
        b = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_SHIFT_LEFT, b->op);
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_ADD, ((const SyntaxBinaryExpr *)b->right)->op);

        r = test_parse_str(sm, arena, "e42.ae", "let x: T = a||b&&c;", NULL);
        b = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_LOGICAL_OR, b->op);
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_LOGICAL_AND, ((const SyntaxBinaryExpr *)b->right)->op);

        r = test_parse_str(sm, arena, "e43.ae", "let x: T = 0x1.fp2;", NULL);
        const SyntaxDotExpr *dot = (const SyntaxDotExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_DOT_EXPR, dot->header.kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INTEGER_LITERAL_EXPR, dot->expression->kind);
        test_assert_ident(dot->member, "fp2", "EXPR-043");
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

/* Statements (22) */
static void test_stmts(void) {
    static const char *const ok_stmts[] = {
        "func f(){}",
        "func f(){{}}",
        "func f(){let x:T=1;}",
        "func f(){set x=y;}",
        "func f(){set a[i]=f();}",
        "func f(){set 1=2;}",
        "func f(){if(x){}}",
        "func f(){if((x)){}}",
        "func f(){if(x){}else{}}",
        "func f(){if(x){}else if(y){}}",
        "func f(){while(x){}}",
        "func f(){while((x)){break;}}",
        "func f(){break;}",
        "func f(){continue;}",
        "func f(){return;}",
        "func f(){return unknown;}",
        "func f(){defer f();}",
        "func f(){defer {}}",
        "func f(){defer return;}",
        "func f(){1;}",
        "func f(){break;continue;return unknown;}",
        "func f(){return;return;}",
    };
    for (size_t i = 0; i < sizeof(ok_stmts) / sizeof(ok_stmts[0]); ++i) {
        test_assert_ok_str(ok_stmts[i]);
    }

    /* Optional local let type annotation + `var` expression; top-level let still requires : Type */
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    SyntaxParseResult r = test_parse_str(
        sm, arena, "let_inferred.ae",
        "@static let G: &i32 = var 0;\n"
        "func f(){let x=1;let p=var 42+1;let y:T=2;let q:&T=var @uninit(T);let r=(var 0);g(var 1);return var 2;}",
        NULL
    );
    TEST_ASSERT_NOT_NULL(r.program);
    TEST_ASSERT_EQUAL_size_t(2u, r.program->declarations.count);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_LET_DECL, r.program->declarations.data[0]->kind);
    const SyntaxLetDecl *gd = (const SyntaxLetDecl *)r.program->declarations.data[0];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_VAR_EXPR, gd->initializer->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INTEGER_LITERAL_EXPR, ((const SyntaxVarExpr *)gd->initializer)->initializer->kind);

    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_FUNC_DECL, r.program->declarations.data[1]->kind);
    const SyntaxFuncDecl *fn = (const SyntaxFuncDecl *)r.program->declarations.data[1];
    TEST_ASSERT_EQUAL_size_t(7u, fn->body->statements.count);
    const SyntaxLetStmt *s0 = (const SyntaxLetStmt *)fn->body->statements.data[0];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_LET_STMT, s0->header.kind);
    test_assert_ident(s0->name, "x", "STMT-024 name");
    TEST_ASSERT_NULL(s0->type);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INTEGER_LITERAL_EXPR, s0->initializer->kind);

    const SyntaxLetStmt *s1 = (const SyntaxLetStmt *)fn->body->statements.data[1];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_LET_STMT, s1->header.kind);
    test_assert_ident(s1->name, "p", "STMT-024b name");
    TEST_ASSERT_NULL(s1->type);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_VAR_EXPR, s1->initializer->kind);
    /* Lowest precedence: `var 42+1` parses as `var (42+1)`, NOT `(var 42)+1` */
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, ((const SyntaxVarExpr *)s1->initializer)->initializer->kind);

    const SyntaxLetStmt *s2 = (const SyntaxLetStmt *)fn->body->statements.data[2];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_LET_STMT, s2->header.kind);
    test_assert_ident(s2->name, "y", "STMT-003 name");
    TEST_ASSERT_NOT_NULL(s2->type);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INTEGER_LITERAL_EXPR, s2->initializer->kind);

    const SyntaxLetStmt *s3 = (const SyntaxLetStmt *)fn->body->statements.data[3];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_LET_STMT, s3->header.kind);
    test_assert_ident(s3->name, "q", "STMT-024c name");
    TEST_ASSERT_NOT_NULL(s3->type);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_VAR_EXPR, s3->initializer->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BUILTIN_EXPR, ((const SyntaxVarExpr *)s3->initializer)->initializer->kind);

    const SyntaxLetStmt *s4 = (const SyntaxLetStmt *)fn->body->statements.data[4];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_PARENTHESIZED_EXPR, s4->initializer->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_VAR_EXPR, ((const SyntaxParenthesizedExpr *)s4->initializer)->expression->kind);

    const SyntaxExprStmt *s5 = (const SyntaxExprStmt *)fn->body->statements.data[5];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_VAR_EXPR, ((const SyntaxCallExpr *)s5->expression)->arguments.data[0]->kind);

    const SyntaxReturnStmt *s6 = (const SyntaxReturnStmt *)fn->body->statements.data[6];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_VAR_EXPR, s6->value->kind);

    test_assert_err_str("func f(){let x:=1;}", SYNTAX_ERROR_EXPECTED_TYPE, 15, 15);
    test_assert_err_str("func f(){let x;}", SYNTAX_ERROR_EXPECTED_EQUAL, 14, 14);
    test_assert_err_str("let x = 1;", SYNTAX_ERROR_EXPECTED_COLON, 6, 6);
    test_assert_err_str("let A::x = 1;", SYNTAX_ERROR_EXPECTED_COLON, 9, 9);

    /* MatchStmt AST structure: exhaustive, binding, multi-case, else, nested, defer, adjacent */
    {
        const char *msrc =
            "func f(r: R) {\n"
            "    match (r)\n"
            "    ::Value as v { return; }\n"
            "    ::A, ::B { return; }\n"
            "    else { return; }\n"
            "    defer match (r) ::Value { return; }\n"
            "    match (r) ::Value { match (r) ::A {} } ::B {}\n"
            "}\n";
        SyntaxParseResult mr = test_parse_str(sm, arena, "match.ae", msrc, NULL);
        TEST_ASSERT_NOT_NULL(mr.program);
        const SyntaxFuncDecl *mfn = (const SyntaxFuncDecl *)mr.program->declarations.data[0];
        TEST_ASSERT_EQUAL_size_t(3u, mfn->body->statements.count);

        const SyntaxMatchStmt *m0 = (const SyntaxMatchStmt *)mfn->body->statements.data[0];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_MATCH_STMT, m0->header.kind);
        TEST_ASSERT_EQUAL_size_t(2u, m0->arms.count);
        TEST_ASSERT_NOT_NULL(m0->else_branch);

        const SyntaxMatchArm *a0 = (const SyntaxMatchArm *)m0->arms.data[0];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_MATCH_ARM, a0->header.kind);
        TEST_ASSERT_EQUAL_size_t(1u, a0->cases.count);
        const SyntaxMatchCase *c0 = (const SyntaxMatchCase *)a0->cases.data[0];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_MATCH_CASE, c0->header.kind);
        test_assert_ident(c0->case_name, "Value", "match arm0 case");
        test_assert_ident(c0->binding_name, "v", "match arm0 binding");

        const SyntaxMatchArm *a1 = (const SyntaxMatchArm *)m0->arms.data[1];
        TEST_ASSERT_EQUAL_size_t(2u, a1->cases.count);
        const SyntaxMatchCase *c10 = (const SyntaxMatchCase *)a1->cases.data[0];
        const SyntaxMatchCase *c11 = (const SyntaxMatchCase *)a1->cases.data[1];
        test_assert_ident(c10->case_name, "A", "match arm1 case0");
        TEST_ASSERT_NULL(c10->binding_name);
        test_assert_ident(c11->case_name, "B", "match arm1 case1");
        TEST_ASSERT_NULL(c11->binding_name);

        const SyntaxDeferStmt *d1 = (const SyntaxDeferStmt *)mfn->body->statements.data[1];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_DEFER_STMT, d1->header.kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_MATCH_STMT, d1->statement->kind);

        const SyntaxMatchStmt *m2 = (const SyntaxMatchStmt *)mfn->body->statements.data[2];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_MATCH_STMT, m2->header.kind);
        TEST_ASSERT_EQUAL_size_t(2u, m2->arms.count);
        TEST_ASSERT_NULL(m2->else_branch);
        const SyntaxMatchArm *m2_a0 = (const SyntaxMatchArm *)m2->arms.data[0];
        TEST_ASSERT_EQUAL_size_t(1u, m2_a0->body->statements.count);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_MATCH_STMT, m2_a0->body->statements.data[0]->kind);
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

/* Source Spans (21) */
static void test_spans(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    SyntaxParseResult r = test_parse_str(sm, arena, "sp1.ae", "  let x:T; //a", NULL);
    test_assert_span(r.program->header.span, 0, 14, "SPAN-001");
    test_assert_span(r.program->declarations.data[0]->span, 2, 10, "SPAN-002");

    r = test_parse_str(sm, arena, "sp3.ae", "let x: i32 = 42;", NULL);
    const SyntaxLetDecl *ld = (const SyntaxLetDecl *)r.program->declarations.data[0];
    test_assert_span(ld->name->header.span, 4, 5, "SPAN-003");
    test_assert_span(ld->type->span, 7, 10, "SPAN-004");
    test_assert_span(ld->initializer->span, 13, 15, "SPAN-005");

    r = test_parse_str(sm, arena, "sp6.ae", "@a let x:T;", NULL);
    test_assert_span(r.program->declarations.data[0]->span, 0, 11, "SPAN-006");

    r = test_parse_str(sm, arena, "sp7.ae", "func A$[T]::f();", NULL);
    test_assert_span(((const SyntaxFuncDecl *)r.program->declarations.data[0])->associated->header.span, 5, 10, "SPAN-007");

    r = test_parse_str(sm, arena, "sp8.ae", "struct S{@a x:T,}", NULL);
    test_assert_span(((const SyntaxStructDecl *)r.program->declarations.data[0])->fields.data[0]->span, 9, 15, "SPAN-008");

    r = test_parse_str(sm, arena, "sp9.ae", "func f(@z a:T);", NULL);
    test_assert_span(((const SyntaxFuncDecl *)r.program->declarations.data[0])->parameters.data[0]->span, 7, 13, "SPAN-009");

    r = test_parse_str(sm, arena, "sp10.ae", "func f() require A::g(T):U;", NULL);
    test_assert_span(((const SyntaxFuncDecl *)r.program->declarations.data[0])->require_clauses.data[0]->span, 9, 26, "SPAN-010");

    r = test_parse_str(sm, arena, "sp11.ae", "let x:T=A$[B]::C;", NULL);
    const SyntaxNamed *nm = (const SyntaxNamed *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
    test_assert_span(nm->segments.data[0]->span, 8, 13, "SPAN-011");

    r = test_parse_str(sm, arena, "sp12.ae", "let x:T=@f(x)(y);", NULL);
    const SyntaxCallExpr *ce = (const SyntaxCallExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
    test_assert_span(ce->callee->span, 8, 13, "SPAN-012");

    r = test_parse_str(sm, arena, "sp13.ae", "let x:T=a + // c\n b;", NULL);
    test_assert_span(((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer->span, 8, 19, "SPAN-013");

    r = test_parse_str(sm, arena, "sp14.ae", "let x:T=T{x=1,};", NULL);
    const SyntaxCompositeLiteralExpr *cl = (const SyntaxCompositeLiteralExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
    test_assert_span(cl->elements.data[0]->span, 10, 13, "SPAN-014");

    r = test_parse_str(sm, arena, "sp15.ae", "func f(){return;}", NULL);
    test_assert_span(((const SyntaxFuncDecl *)r.program->declarations.data[0])->body->statements.data[0]->span, 9, 16, "SPAN-015");

    r = test_parse_str(sm, arena, "sp16.ae", "let x:T=\"\xE4\xB8\xAD\";", NULL);
    test_assert_span(((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer->span, 8, 13, "SPAN-016");

    r = test_parse_str(sm, arena, "sp17.ae", "let x:T=0x_FF_u8;", NULL);
    test_assert_span(((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer->span, 8, 16, "SPAN-017");

    r = test_parse_str(sm, arena, "sp18.ae", "func f(){if(x){}else{}}", NULL);
    test_assert_span(((const SyntaxFuncDecl *)r.program->declarations.data[0])->body->statements.data[0]->span, 9, 22, "SPAN-018");

    r = test_parse_str(sm, arena, "sp19.ae", "let x:T=f(1)[2];", NULL);
    test_assert_span(((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer->span, 8, 15, "SPAN-019");

    r = test_parse_str(sm, arena, "sp20.ae", "let x:T=((a));", NULL);
    const SyntaxParenthesizedExpr *pe = (const SyntaxParenthesizedExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
    test_assert_span(pe->expression->span, 9, 12, "SPAN-020");

    r = test_parse_str(sm, arena, "sp21.ae", "func f() require A::g() cdecl;", NULL);
    const SyntaxCapabilityRequire *rc = (const SyntaxCapabilityRequire *)((const SyntaxFuncDecl *)r.program->declarations.data[0])->require_clauses.data[0];
    test_assert_span(rc->header.span, 9, 29, "SPAN-021 rc");
    test_assert_span(rc->calling_convention->header.span, 24, 29, "SPAN-021 cc");

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static const SyntaxNode *parse_single_decl(
    SourceManager *sm, Arena *arena, const char *path, const char *code, SyntaxKind kind
) {
    SyntaxParseResult r = test_parse_str(sm, arena, path, code, NULL);
    TEST_ASSERT_NOT_NULL_MESSAGE(r.program, code);
    TEST_ASSERT_EQUAL_size_t(1, r.program->declarations.count);
    const SyntaxNode *decl = r.program->declarations.data[0];
    TEST_ASSERT_EQUAL_INT(kind, decl->kind);
    return decl;
}

static void test_generic_constraints(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const SyntaxFuncDecl *fn = (const SyntaxFuncDecl *)parse_single_decl(
        sm, arena, "assoc.ae", "func A $[ T ] :: f $[ U ] ();", SYNTAX_KIND_FUNC_DECL
    );
    test_assert_ok_str("func f$[@a T,N:usize]();");
    test_assert_ok_str("let A$[T]::x:T;");
    TEST_ASSERT_NOT_NULL(fn->associated);
    TEST_ASSERT_EQUAL_size_t(1, fn->associated->generic_names.count);
    TEST_ASSERT_EQUAL_size_t(1, fn->generic_parameters.count);
    test_assert_ident((const SyntaxIdentifier *)fn->associated->generic_names.data[0], "T", "owner");
    test_assert_ident(((const SyntaxGenericParameter *)fn->generic_parameters.data[0])->name, "U", "func");

    const SyntaxVariantDecl *v = (const SyntaxVariantDecl *)parse_single_decl(
        sm, arena, "tag.ae", "variant V$[T]:u8 require (true) {A,B:T,}", SYNTAX_KIND_VARIANT_DECL
    );
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_NAMED, v->tag_type->kind);
    test_assert_span(v->tag_type->span, 14, 16, "tag type");
    TEST_ASSERT_EQUAL_size_t(2, v->cases.count);
    TEST_ASSERT_EQUAL_size_t(1, v->require_clauses.count);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_STATIC_REQUIRE, v->require_clauses.data[0]->kind);
    test_assert_span(v->require_clauses.data[0]->span, 17, 31, "static condition");

    const SyntaxStructDecl *s = (const SyntaxStructDecl *)parse_single_decl(
        sm, arena, "size.ae", "struct S$[N:usize] require (N>0u) {v:Array$[u8, N]}", SYNTAX_KIND_STRUCT_DECL
    );
    TEST_ASSERT_EQUAL_size_t(1, s->require_clauses.count);
    const SyntaxStaticRequire *req = (const SyntaxStaticRequire *)s->require_clauses.data[0];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, req->condition->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_GREATER, ((const SyntaxBinaryExpr *)req->condition)->op);

    const SyntaxUnionDecl *u = (const SyntaxUnionDecl *)parse_single_decl(
        sm, arena, "type.ae", "union U$[T] require (@is_type(T,u8)) {x:T}", SYNTAX_KIND_UNION_DECL
    );
    TEST_ASSERT_EQUAL_size_t(1, u->require_clauses.count);
    req = (const SyntaxStaticRequire *)u->require_clauses.data[0];
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BUILTIN_EXPR, req->condition->kind);

    fn = (const SyntaxFuncDecl *)parse_single_decl(
        sm, arena, "mixed.ae", "func f$[T]() require (true) require T::g() system:never require (false);",
        SYNTAX_KIND_FUNC_DECL
    );
    TEST_ASSERT_EQUAL_size_t(3, fn->require_clauses.count);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_STATIC_REQUIRE, fn->require_clauses.data[0]->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_CAPABILITY_REQUIRE, fn->require_clauses.data[1]->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_STATIC_REQUIRE, fn->require_clauses.data[2]->kind);
    const SyntaxCapabilityRequire *cap = (const SyntaxCapabilityRequire *)fn->require_clauses.data[1];
    test_assert_ident(cap->calling_convention, "system", "capability convention");
    TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_NEVER, cap->return_kind);
    TEST_ASSERT_NULL(cap->return_type);
    TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_NONE, fn->return_kind);
    test_assert_span(cap->header.span, 28, 55, "capability");
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_return_specs(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const SyntaxFuncDecl *fn = (const SyntaxFuncDecl *)parse_single_decl(
        sm, arena, "stop.ae", "func f():never;", SYNTAX_KIND_FUNC_DECL
    );
    TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_NEVER, fn->return_kind);
    TEST_ASSERT_NULL(fn->return_type);
    const SyntaxLetDecl *binding = (const SyntaxLetDecl *)parse_single_decl(
        sm, arena, "ptr.ae", "let f:&func() cdecl:never;", SYNTAX_KIND_LET_DECL
    );
    const SyntaxFuncType *ft = (const SyntaxFuncType *)binding->type;
    TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_NEVER, ft->return_kind);
    TEST_ASSERT_NULL(ft->return_type);
    test_assert_ident(ft->calling_convention, "cdecl", "reference convention");
    test_assert_span(ft->header.span, 6, 25, "function reference");
    fn = (const SyntaxFuncDecl *)parse_single_decl(
        sm, arena, "nested.ae", "func f():&func():never;", SYNTAX_KIND_FUNC_DECL
    );
    TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_TYPE, fn->return_kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_FUNC_TYPE, fn->return_type->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_RETURN_NEVER, ((const SyntaxFuncType *)fn->return_type)->return_kind);
    binding = (const SyntaxLetDecl *)parse_single_decl(
        sm, arena, "prefix.ae", "let nevermore:T;", SYNTAX_KIND_LET_DECL
    );
    test_assert_ident(binding->name, "nevermore", "keyword boundary");
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_builtin_forms(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const SyntaxFuncDecl *fn = (const SyntaxFuncDecl *)parse_single_decl(
        sm, arena, "annotations.ae", "@a @b() func f();", SYNTAX_KIND_FUNC_DECL
    );
    TEST_ASSERT_EQUAL_size_t(2, fn->annotations.count);
    for (size_t i = 0; i < fn->annotations.count; ++i) {
        SyntaxKind kind = fn->annotations.data[i]->kind;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_ANNOTATION, kind);
        TEST_ASSERT_TRUE(ae_syntax_kind_is_aux(kind));
        TEST_ASSERT_FALSE(ae_syntax_kind_is_expr(kind));
    }
    TEST_ASSERT_FALSE(((const SyntaxAnnotation *)fn->annotations.data[0])->has_argument_list);
    TEST_ASSERT_TRUE(((const SyntaxAnnotation *)fn->annotations.data[1])->has_argument_list);

    fn = (const SyntaxFuncDecl *)parse_single_decl(
        sm, arena, "queries.ae", "func f(){@line();@column();@function();@location();}", SYNTAX_KIND_FUNC_DECL
    );
    TEST_ASSERT_EQUAL_size_t(4, fn->body->statements.count);
    for (size_t i = 0; i < 4; ++i) {
        const SyntaxExprStmt *stmt = (const SyntaxExprStmt *)fn->body->statements.data[i];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BUILTIN_EXPR, stmt->expression->kind);
        const SyntaxBuiltinExpr *query = (const SyntaxBuiltinExpr *)stmt->expression;
        TEST_ASSERT_FALSE(ae_syntax_kind_is_aux(query->header.kind));
        TEST_ASSERT_EQUAL_size_t(0, query->arguments.count);
    }
    static const char *const calls[] = {
        "func f(){trap(@location(\"bad\"));}",
        "func f():never {trap(@location());}",
    };
    for (size_t i = 0; i < 2; ++i) {
        fn = (const SyntaxFuncDecl *)parse_single_decl(
            sm, arena, i == 0 ? "bad.ae" : "halt.ae", calls[i], SYNTAX_KIND_FUNC_DECL
        );
        TEST_ASSERT_EQUAL_INT(i == 1 ? SYNTAX_RETURN_NEVER : SYNTAX_RETURN_NONE, fn->return_kind);
        const SyntaxExprStmt *stmt = (const SyntaxExprStmt *)fn->body->statements.data[0];
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_EXPR_STMT, stmt->header.kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_CALL_EXPR, stmt->expression->kind);
        const SyntaxCallExpr *call = (const SyntaxCallExpr *)stmt->expression;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_NAMED, call->callee->kind);
        TEST_ASSERT_EQUAL_size_t(1, call->arguments.count);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BUILTIN_EXPR, call->arguments.data[0]->kind);
        if (i == 0) test_assert_span(call->arguments.data[0]->span, 14, 30, "location");
    }
    test_assert_ok_str("func f(){@location(x);}");
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_expression_boundaries(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const SyntaxLetDecl *d = (const SyntaxLetDecl *)parse_single_decl(
        sm, arena, "not.ae", "let x:T=!a;", SYNTAX_KIND_LET_DECL
    );
    TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_LOGICAL_NOT, ((const SyntaxUnaryExpr *)d->initializer)->op);
    d = (const SyntaxLetDecl *)parse_single_decl(
        sm, arena, "dot.ae", "let x:T=(v as ::X).a;", SYNTAX_KIND_LET_DECL
    );
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_DOT_EXPR, d->initializer->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_PARENTHESIZED_EXPR, ((const SyntaxDotExpr *)d->initializer)->expression->kind);
    d = (const SyntaxLetDecl *)parse_single_decl(
        sm, arena, "eq.ae", "let x:T=T{a==b,};", SYNTAX_KIND_LET_DECL
    );
    const SyntaxCompositeLiteralExpr *lit = (const SyntaxCompositeLiteralExpr *)d->initializer;
    TEST_ASSERT_EQUAL_size_t(1, lit->elements.count);
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, lit->elements.data[0]->kind);
    TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_EQUAL, ((const SyntaxBinaryExpr *)lit->elements.data[0])->op);
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_operator_spans(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const SyntaxLetDecl *decl = (const SyntaxLetDecl *)parse_single_decl(
        sm, arena, "operators.ae", "let x:T=f // comment\n (a) [i] as ::A is ::B != b;", SYNTAX_KIND_LET_DECL
    );
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, decl->initializer->kind);
    const SyntaxBinaryExpr *binary = (const SyntaxBinaryExpr *)decl->initializer;
    test_assert_span(binary->op_span, 44, 46, "!=");
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_IS_EXPR, binary->left->kind);
    const SyntaxIsExpr *test = (const SyntaxIsExpr *)binary->left;
    test_assert_span(test->op_span, 37, 39, "is");
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_AS_EXPR, test->expression->kind);
    const SyntaxAsExpr *extract = (const SyntaxAsExpr *)test->expression;
    test_assert_span(extract->op_span, 30, 32, "as");
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INDEX_EXPR, extract->expression->kind);
    const SyntaxIndexExpr *index = (const SyntaxIndexExpr *)extract->expression;
    test_assert_span(index->op_span, 26, 27, "[");
    TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_CALL_EXPR, index->expression->kind);
    const SyntaxCallExpr *call = (const SyntaxCallExpr *)index->expression;
    test_assert_span(call->op_span, 22, 23, "(");
    test_assert_span(call->header.span, 8, 25, "call");
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_precedence_and_disambiguation_edges(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    /* Complete adjacent precedence hierarchy:
     * postfix > unary > is/as > mul/div/rem > add/sub > shift > & > ^ > | > cmp > && > || */
    {
        /* *p is ::A parses as (*p) is ::A */
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "p1.ae", "let x:T=*p is ::A;", SYNTAX_KIND_LET_DECL
        );
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_IS_EXPR, d->initializer->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_UNARY_EXPR, ((const SyntaxIsExpr *)d->initializer)->expression->kind);

        /* a as ::A * b parses as (a as ::A) * b */
        d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "p2.ae", "let x:T=a as ::A * b;", SYNTAX_KIND_LET_DECL
        );
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, d->initializer->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_MULTIPLY, ((const SyntaxBinaryExpr *)d->initializer)->op);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_AS_EXPR, ((const SyntaxBinaryExpr *)d->initializer)->left->kind);

        /* a | b ^ c & d << e + f * g */
        d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "p3.ae", "let x:T=a|b^c&d<<e+f*g;", SYNTAX_KIND_LET_DECL
        );
        const SyntaxBinaryExpr *b_or = (const SyntaxBinaryExpr *)d->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_BITWISE_OR, b_or->op);
        const SyntaxBinaryExpr *b_xor = (const SyntaxBinaryExpr *)b_or->right;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_BITWISE_XOR, b_xor->op);
        const SyntaxBinaryExpr *b_and = (const SyntaxBinaryExpr *)b_xor->right;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_BITWISE_AND, b_and->op);
        const SyntaxBinaryExpr *b_shl = (const SyntaxBinaryExpr *)b_and->right;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_SHIFT_LEFT, b_shl->op);
        const SyntaxBinaryExpr *b_add = (const SyntaxBinaryExpr *)b_shl->right;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_ADD, b_add->op);
        const SyntaxBinaryExpr *b_mul = (const SyntaxBinaryExpr *)b_add->right;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_MULTIPLY, b_mul->op);

        /* a | b == c && d != e || f */
        d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "p4.ae", "let x:T=a|b==c&&d!=e||f;", SYNTAX_KIND_LET_DECL
        );
        const SyntaxBinaryExpr *lor = (const SyntaxBinaryExpr *)d->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_LOGICAL_OR, lor->op);
        const SyntaxBinaryExpr *land = (const SyntaxBinaryExpr *)lor->left;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_LOGICAL_AND, land->op);
        const SyntaxBinaryExpr *eq = (const SyntaxBinaryExpr *)land->left;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_EQUAL, eq->op);
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_BITWISE_OR, ((const SyntaxBinaryExpr *)eq->left)->op);
        const SyntaxBinaryExpr *ne = (const SyntaxBinaryExpr *)land->right;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_NOT_EQUAL, ne->op);

        /* Chained right-associative unary operators */
        d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "p5.ae", "let x:T=!~-*p;", SYNTAX_KIND_LET_DECL
        );
        const SyntaxUnaryExpr *u0 = (const SyntaxUnaryExpr *)d->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_LOGICAL_NOT, u0->op);
        const SyntaxUnaryExpr *u1 = (const SyntaxUnaryExpr *)u0->operand;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_BITWISE_NOT, u1->op);
        const SyntaxUnaryExpr *u2 = (const SyntaxUnaryExpr *)u1->operand;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_NEGATIVE, u2->op);
        const SyntaxUnaryExpr *u3 = (const SyntaxUnaryExpr *)u2->operand;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_DEREFERENCE, u3->op);
    }

    /* Generic Array composite literal as TypeOrExpr inside generic args */
    {
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "arr_arg.ae", "let x: A$[Array$[u8, 2u], Array$[u8, 2u]{1u8, 2u8}[0u] + 1u8];", SYNTAX_KIND_LET_DECL
        );
        const SyntaxNamed *nm = (const SyntaxNamed *)d->type;
        const SyntaxNameSegment *seg = (const SyntaxNameSegment *)nm->segments.data[0];
        TEST_ASSERT_EQUAL_size_t(2u, seg->generic_arguments.count);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_NAMED, seg->generic_arguments.data[0]->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, seg->generic_arguments.data[1]->kind);
    }

    /* Non-recursive iterative stress (2000 chained '+' terms and 2000 '.a' chains must succeed) */
    {
        const size_t n = 2000u;
        size_t cap = 16u + n * 2u + 4u;
        char *buf = (char *)ae_malloc(cap);
        size_t pos = 0;
        memcpy(buf + pos, "let x:T=a", 9); pos += 9;
        for (size_t i = 0; i < n; ++i) { buf[pos++] = '+'; buf[pos++] = 'a'; }
        buf[pos++] = ';'; buf[pos] = '\0';
        SyntaxParseResult r = test_parse_str(sm, arena, "long_add.ae", buf, NULL);
        TEST_ASSERT_NOT_NULL(r.program);

        pos = 0;
        memcpy(buf + pos, "let x:T=a", 9); pos += 9;
        for (size_t i = 0; i < n; ++i) { buf[pos++] = '.'; buf[pos++] = 'a'; }
        buf[pos++] = ';'; buf[pos] = '\0';
        r = test_parse_str(sm, arena, "long_dot.ae", buf, NULL);
        TEST_ASSERT_NOT_NULL(r.program);
        ae_free(buf);
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_method_call_syntax(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    /* Basic receiver call + generic args + spans */
    {
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "mc1.ae", "let x: T = a->foo$[u32, 4u](1, 2);", SYNTAX_KIND_LET_DECL
        );
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_METHOD_CALL_EXPR, d->initializer->kind);
        const SyntaxMethodCallExpr *mc = (const SyntaxMethodCallExpr *)d->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_NAMED, mc->receiver->kind);
        test_assert_span(mc->arrow_span, 12, 14, "->");
        TEST_ASSERT_EQUAL_STRING_LEN("foo", (const char *)mc->method->identifier->value.data, 3);
        TEST_ASSERT_EQUAL_size_t(2u, mc->method->generic_arguments.count);
        test_assert_span(mc->op_span, 27, 28, "(");
        TEST_ASSERT_EQUAL_size_t(2u, mc->arguments.count);
        test_assert_span(mc->header.span, 11, 33, "mc1");
    }

    /* Chained postfix mix: a->f()->g(1).field[0u]->h() */
    {
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "mc_chain.ae", "let x: T = a->f()->g(1).field[0u]->h();", SYNTAX_KIND_LET_DECL
        );
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_METHOD_CALL_EXPR, d->initializer->kind);
        const SyntaxMethodCallExpr *h = (const SyntaxMethodCallExpr *)d->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INDEX_EXPR, h->receiver->kind);
        const SyntaxIndexExpr *idx = (const SyntaxIndexExpr *)h->receiver;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_DOT_EXPR, idx->expression->kind);
        const SyntaxDotExpr *dot = (const SyntaxDotExpr *)idx->expression;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_METHOD_CALL_EXPR, dot->expression->kind);
        const SyntaxMethodCallExpr *g = (const SyntaxMethodCallExpr *)dot->expression;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_METHOD_CALL_EXPR, g->receiver->kind);
    }

    /* Precedence: *list->at(0u) parses as *(list->at(0u)), and a->get() is ::Some parses as (a->get()) is ::Some */
    {
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "mc_prec1.ae", "let x: T = *list->at(0u);", SYNTAX_KIND_LET_DECL
        );
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_UNARY_EXPR, d->initializer->kind);
        const SyntaxUnaryExpr *u = (const SyntaxUnaryExpr *)d->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_DEREFERENCE, u->op);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_METHOD_CALL_EXPR, u->operand->kind);

        d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "mc_prec2.ae", "let x: T = a->get() is ::Some;", SYNTAX_KIND_LET_DECL
        );
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_IS_EXPR, d->initializer->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_METHOD_CALL_EXPR, ((const SyntaxIsExpr *)d->initializer)->expression->kind);

        /* Non-collision with '-' and '>' */
        d = (const SyntaxLetDecl *)parse_single_decl(
            sm, arena, "mc_minus_gt.ae", "let x: bool = a - b > c;", SYNTAX_KIND_LET_DECL
        );
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_BINARY_EXPR, d->initializer->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_OPERATOR_GREATER, ((const SyntaxBinaryExpr *)d->initializer)->op);
    }

    /* Statements: expr stmt, defer, set target */
    {
        const SyntaxFuncDecl *fn = (const SyntaxFuncDecl *)parse_single_decl(
            sm, arena, "mc_stmt.ae",
            "func f() { a->destroy(); defer b->close(); set c->at(0u) = 1; }",
            SYNTAX_KIND_FUNC_DECL
        );
        TEST_ASSERT_EQUAL_size_t(3u, fn->body->statements.count);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_EXPR_STMT, fn->body->statements.data[0]->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_METHOD_CALL_EXPR, ((const SyntaxExprStmt *)fn->body->statements.data[0])->expression->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_DEFER_STMT, fn->body->statements.data[1]->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_SET_STMT, fn->body->statements.data[2]->kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_METHOD_CALL_EXPR, ((const SyntaxSetStmt *)fn->body->statements.data[2])->lhs->kind);
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

void run_syntax_ast_tests(void) {
    RUN_TEST(test_operator_spans);
    RUN_TEST(test_generic_constraints);
    RUN_TEST(test_return_specs);
    RUN_TEST(test_builtin_forms);
    RUN_TEST(test_expression_boundaries);
    RUN_TEST(test_decls);
    RUN_TEST(test_names);
    RUN_TEST(test_types);
    RUN_TEST(test_exprs);
    RUN_TEST(test_stmts);
    RUN_TEST(test_spans);
    RUN_TEST(test_precedence_and_disambiguation_edges);
    RUN_TEST(test_method_call_syntax);
}
