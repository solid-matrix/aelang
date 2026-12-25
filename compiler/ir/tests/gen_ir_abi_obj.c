/*
 * IR-ABI-02 generator: compiles a comprehensive SOLID-LANG C-ABI interop module
 * targeting the current host platform into a native object file (.obj / .o)
 * to be linked directly against host-compiled c_abi_interop.c.
 */
#include <solid/common/memory.h>
#include <solid/common/source.h>
#include <solid/ir/ir.h>
#include <solid/semantic/semantic.h>
#include <solid/syntax/syntax.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const kRealCoreRelPaths[23] = {
    "bool.sl",
    "cstring.sl",
    "f32.sl",
    "f64.sl",
    "i8.sl",
    "i16.sl",
    "i32.sl",
    "i64.sl",
    "isize.sl",
    "u8.sl",
    "u16.sl",
    "u32.sl",
    "u64.sl",
    "usize.sl",
    "opaque.sl",
    "option.sl",
    "result.sl",
    "slice.sl",
    "string.sl",
    "trap.sl",
    "mem/fence.sl",
    "mem/unaligned.sl",
    "mem/volatile.sl",
};

static const char *const kSolidAbiPart1 =
    "struct S1 { a: u8 }\n"
    "struct S2 { a: u8, b: u8 }\n"
    "struct S3 { a: u8, b: u8, c: u8 }\n"
    "struct S4 { a: u32 }\n"
    "struct S5 { a: u8, b: u8, c: u8, d: u8, e: u8 }\n"
    "struct S7 { b: [7u]u8 }\n"
    "struct S8 { a: u32, b: i32 }\n"
    "struct S9 { b: [9u]u8 }\n"
    "struct S12 { a: u32, b: u32, c: u32 }\n"
    "struct S16 { a: i64, b: i64 }\n"
    "struct S20 { a: u32, b: u32, c: u32, d: u32, e: u32 }\n"
    "struct S24 { a: i64, b: i64, c: i64 }\n"
    "struct PairF32 { x: f32, y: f32 }\n"
    "struct Hfa4F32 { v: [4u]f32 }\n"
    "struct Hfa3F64 { x: f64, y: f64, z: f64 }\n"
    "struct Mixed8 { a: i32, b: f32 }\n"
    "struct Mixed16 { a: i64, b: f64 }\n"
    "@align(16u) struct Aligned16 { a: u64, b: u32 }\n"
    "union Union8 { i: u64, f: f64, b: [8u]u8 }\n"
    "union Union16 { pair: S16, bytes: [16u]u8 }\n"
    "\n"
    "// Direction A: C calls SOLID by value and receives aggregates by value\n"
    "@export(\"sl_s1\") func sl_s1(v: S1) cdecl: S1 {\n"
    "    return S1{ a = v.a + 1u8 };\n"
    "}\n"
    "@export(\"sl_s2\") func sl_s2(v: S2) cdecl: S2 {\n"
    "    return S2{ a = v.b, b = v.a + 2u8 };\n"
    "}\n"
    "@export(\"sl_s3\") func sl_s3(v: S3) cdecl: S3 {\n"
    "    return S3{ a = v.c, b = v.b + 1u8, c = v.a + 2u8 };\n"
    "}\n"
    "@export(\"sl_s4\") func sl_s4(v: S4) cdecl: S4 {\n"
    "    return S4{ a = v.a ^ 0xA5A55A5Au32 };\n"
    "}\n"
    "@export(\"sl_s5\") func sl_s5(v: S5) cdecl: S5 {\n"
    "    return S5{ a = v.e, b = v.d, c = v.c + 3u8, d = v.b, e = v.a };\n"
    "}\n"
    "@export(\"sl_s7\") func sl_s7(v: S7) cdecl: S7 {\n"
    "    return S7{ b = [7u]u8{ v.b[6u], v.b[5u], v.b[4u], v.b[3u] + 10u8, v.b[2u], v.b[1u], v.b[0u] } };\n"
    "}\n"
    "@export(\"sl_s8\") func sl_s8(v: S8) cdecl: S8 {\n"
    "    return S8{ a = v.a + 7u32, b = v.b - 13 };\n"
    "}\n"
    "@export(\"sl_s9\") func sl_s9(v: S9) cdecl: S9 {\n"
    "    return S9{ b = [9u]u8{\n"
    "        v.b[8u] + 1u8, v.b[7u], v.b[6u], v.b[5u], v.b[4u] + 5u8,\n"
    "        v.b[3u], v.b[2u], v.b[1u], v.b[0u] + 9u8\n"
    "    } };\n"
    "}\n"
    "@export(\"sl_s12\") func sl_s12(v: S12) cdecl: S12 {\n"
    "    return S12{ a = v.c + 1u32, b = v.b + 2u32, c = v.a + 3u32 };\n"
    "}\n"
    "@export(\"sl_s16\") func sl_s16(v: S16) cdecl: S16 {\n"
    "    return S16{ a = v.a + v.b, b = v.a - v.b };\n"
    "}\n"
    "@export(\"sl_s20\") func sl_s20(v: S20) cdecl: S20 {\n"
    "    return S20{ a = v.e, b = v.d, c = v.c + 100u32, d = v.b, e = v.a };\n"
    "}\n"
    "@export(\"sl_s24\") func sl_s24(v: S24) cdecl: S24 {\n"
    "    return S24{ a = v.a + 1i64, b = v.b + 2i64, c = v.c + 3i64 };\n"
    "}\n"
    "@export(\"sl_pair_f32\") func sl_pair_f32(v: PairF32) cdecl: PairF32 {\n"
    "    return PairF32{ x = v.x + v.y, y = v.x - v.y };\n"
    "}\n"
    "@export(\"sl_hfa4_f32\") func sl_hfa4_f32(v: Hfa4F32) cdecl: Hfa4F32 {\n"
    "    return Hfa4F32{ v = [4u]f32{ v.v[0u] * 2.0f32, v.v[1u] + 1.0f32, v.v[2u] - 0.5f32, v.v[3u] + v.v[0u] } };\n"
    "}\n"
    "@export(\"sl_hfa3_f64\") func sl_hfa3_f64(v: Hfa3F64) cdecl: Hfa3F64 {\n"
    "    return Hfa3F64{ x = v.x + 1.25f64, y = v.y * 2.0f64, z = v.z - v.x };\n"
    "}\n";

static const char *const kSolidAbiPart2 =
    "@export(\"sl_mixed8\") func sl_mixed8(v: Mixed8) cdecl: Mixed8 {\n"
    "    return Mixed8{ a = v.a + 11, b = v.b + 2.5f32 };\n"
    "}\n"
    "@export(\"sl_mixed16\") func sl_mixed16(v: Mixed16) cdecl: Mixed16 {\n"
    "    return Mixed16{ a = v.a * 3i64, b = v.b - 4.25f64 };\n"
    "}\n"
    "@export(\"sl_aligned16\") func sl_aligned16(v: Aligned16) cdecl: Aligned16 {\n"
    "    return Aligned16{ a = v.a + 0x1000u64, b = v.b + 0x20u32 };\n"
    "}\n"
    "@export(\"sl_union8\") func sl_union8(u: Union8) cdecl: Union8 {\n"
    "    return Union8{ i = u.i ^ 0x0123456789ABCDEFu64 };\n"
    "}\n"
    "@export(\"sl_union16\") func sl_union16(u: Union16) cdecl: Union16 {\n"
    "    return Union16{ pair = S16{ a = u.pair.b, b = u.pair.a + 42i64 } };\n"
    "}\n"
    "@export(\"sl_bool\") func sl_bool(a: bool, b: bool) cdecl: bool {\n"
    "    return a != b;\n"
    "}\n"
    "@export(\"sl_many_args\") func sl_many_args(\n"
    "    a0: i64, a1: bool, a2: S3, a3: S8, a4: S12,\n"
    "    a5: S16, a6: S24, a7: PairF32, a8: f64, a9: Aligned16\n"
    ") cdecl: S24 {\n"
    "    let flag: i64 = 0i64;\n"
    "    let bonus: &i64 = @var(flag);\n"
    "    if (a1) { set bonus = 1000i64; }\n"
    "    let sum0: i64 = a0 + *bonus + @itoi(i64, a2.a) + @itoi(i64, a2.b) + @itoi(i64, a2.c)\n"
    "                  + @itoi(i64, a3.a) + @itoi(i64, a3.b);\n"
    "    let sum1: i64 = @itoi(i64, a4.a) + @itoi(i64, a4.b) + @itoi(i64, a4.c)\n"
    "                  + a5.a + a5.b + @ftoi(i64, a7.x + a7.y) + @ftoi(i64, a8);\n"
    "    let sum2: i64 = a6.a + a6.b + a6.c + @itoi(i64, a9.a) + @itoi(i64, a9.b);\n"
    "    return S24{ a = sum0, b = sum1, c = sum2 };\n"
    "}\n"
    "\n"
    "// Direction B: SOLID calls C functions implemented in c_abi_interop.c\n"
    "@import(\"c_cb_s3\") func c_cb_s3(v: S3) cdecl: S3;\n"
    "@import(\"c_cb_s9\") func c_cb_s9(v: S9) cdecl: S9;\n"
    "@import(\"c_cb_s12\") func c_cb_s12(v: S12) cdecl: S12;\n"
    "@import(\"c_cb_s16\") func c_cb_s16(v: S16) cdecl: S16;\n"
    "@import(\"c_cb_s24\") func c_cb_s24(v: S24) cdecl: S24;\n"
    "@import(\"c_cb_pair_f32\") func c_cb_pair_f32(v: PairF32) cdecl: PairF32;\n"
    "@import(\"c_cb_hfa4_f32\") func c_cb_hfa4_f32(v: Hfa4F32) cdecl: Hfa4F32;\n"
    "@import(\"c_cb_hfa3_f64\") func c_cb_hfa3_f64(v: Hfa3F64) cdecl: Hfa3F64;\n"
    "@import(\"c_cb_mixed16\") func c_cb_mixed16(v: Mixed16) cdecl: Mixed16;\n"
    "@import(\"c_cb_aligned16\") func c_cb_aligned16(v: Aligned16) cdecl: Aligned16;\n"
    "@import(\"c_cb_union8\") func c_cb_union8(v: Union8) cdecl: Union8;\n"
    "@import(\"c_cb_many_args\") func c_cb_many_args(\n"
    "    a0: i64, a1: bool, a2: S3, a3: S8, a4: S12,\n"
    "    a5: S16, a6: S24, a7: PairF32, a8: f64, a9: Aligned16\n"
    ") cdecl: S24;\n"
    "\n"
    "@export(\"sl_call_c_s3\") func sl_call_c_s3(v: S3) cdecl: S3 { return c_cb_s3(v); }\n"
    "@export(\"sl_call_c_s9\") func sl_call_c_s9(v: S9) cdecl: S9 { return c_cb_s9(v); }\n"
    "@export(\"sl_call_c_s12\") func sl_call_c_s12(v: S12) cdecl: S12 { return c_cb_s12(v); }\n"
    "@export(\"sl_call_c_s16\") func sl_call_c_s16(v: S16) cdecl: S16 { return c_cb_s16(v); }\n"
    "@export(\"sl_call_c_s24\") func sl_call_c_s24(v: S24) cdecl: S24 { return c_cb_s24(v); }\n"
    "@export(\"sl_call_c_pair_f32\") func sl_call_c_pair_f32(v: PairF32) cdecl: PairF32 { return c_cb_pair_f32(v); }\n"
    "@export(\"sl_call_c_hfa4_f32\") func sl_call_c_hfa4_f32(v: Hfa4F32) cdecl: Hfa4F32 { return c_cb_hfa4_f32(v); }\n"
    "@export(\"sl_call_c_hfa3_f64\") func sl_call_c_hfa3_f64(v: Hfa3F64) cdecl: Hfa3F64 { return c_cb_hfa3_f64(v); }\n"
    "@export(\"sl_call_c_mixed16\") func sl_call_c_mixed16(v: Mixed16) cdecl: Mixed16 { return c_cb_mixed16(v); }\n"
    "@export(\"sl_call_c_aligned16\") func sl_call_c_aligned16(v: Aligned16) cdecl: Aligned16 { return c_cb_aligned16(v); }\n"
    "@export(\"sl_call_c_union8\") func sl_call_c_union8(v: Union8) cdecl: Union8 { return c_cb_union8(v); }\n"
    "@export(\"sl_call_c_many_args\") func sl_call_c_many_args(\n"
    "    a0: i64, a1: bool, a2: S3, a3: S8, a4: S12,\n"
    "    a5: S16, a6: S24, a7: PairF32, a8: f64, a9: Aligned16\n"
    ") cdecl: S24 {\n"
    "    return c_cb_many_args(a0, a1, a2, a3, a4, a5, a6, a7, a8, a9);\n"
    "}\n"
    "\n"
    "// Direction C: indirect C function pointer callback\n"
    "@export(\"sl_invoke_cb\") func sl_invoke_cb(\n"
    "    cb: &func(S16, PairF32) cdecl: S24,\n"
    "    a: S16,\n"
    "    b: PairF32\n"
    ") cdecl: S24 {\n"
    "    return cb(a, b);\n"
    "}\n";

static SemanticOptions host_semantic_options(void) {
    SemanticOptions o;
#if defined(_WIN32)
    o.target.os = SEMANTIC_OS_WINDOWS;
    o.target.abi = SEMANTIC_ABI_MSVC;
#elif defined(__APPLE__)
    o.target.os = SEMANTIC_OS_MACOS;
    o.target.abi = SEMANTIC_ABI_DARWIN;
#else
    o.target.os = SEMANTIC_OS_LINUX;
    o.target.abi = SEMANTIC_ABI_GNU;
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
    o.target.arch = SEMANTIC_ARCH_AARCH64;
#elif defined(__x86_64__) || defined(_M_X64)
    o.target.arch = SEMANTIC_ARCH_X86_64;
#else
    o.target.arch = SEMANTIC_ARCH_X86;
#endif

#ifdef NDEBUG
    o.mode = SEMANTIC_BUILD_MODE_RELEASE;
#else
    o.mode = SEMANTIC_BUILD_MODE_DEBUG;
#endif
    o.kind = SEMANTIC_BUILD_KIND_NORMAL;
    return o;
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <output-obj-path>\n", argc > 0 ? argv[0] : "gen_ir_abi_obj");
        return 2;
    }
    const char *out_path = argv[1];

    SourceManager *sm = solid_source_manager_create();
    Arena *ast_arena = solid_arena_create();
    Arena *sem_arena = solid_arena_create();
    Arena *ir_arena = solid_arena_create();

    SemanticUnitInput core_units[23];
    for (size_t i = 0; i < 23; ++i) {
        char full_path[512];
        snprintf(full_path, sizeof(full_path), "%s/src/%s", SOLID_CORE_LIB_DIR, kRealCoreRelPaths[i]);
        const Source *src = solid_source_manager_load_file(sm, full_path);
        if (src == NULL) {
            fprintf(stderr, "gen_ir_abi_obj: failed to load %s\n", full_path);
            return 1;
        }
        SyntaxParseResult pr = solid_syntax_parse(src, ast_arena);
        if (pr.program == NULL) {
            fprintf(stderr, "gen_ir_abi_obj: failed to parse %s\n", full_path);
            return 1;
        }
        core_units[i].source = src;
        core_units[i].ast = pr.program;
        core_units[i].rel_path = solid_string_view_from_cstr(kRealCoreRelPaths[i]);
        core_units[i].is_test_unit = false;
    }

    size_t len1 = strlen(kSolidAbiPart1);
    size_t len2 = strlen(kSolidAbiPart2);
    char *combined = (char *)solid_arena_calloc(ast_arena, len1 + len2 + 1u, 1u);
    memcpy(combined, kSolidAbiPart1, len1);
    memcpy(combined + len1, kSolidAbiPart2, len2);
    combined[len1 + len2] = '\0';

    const Source *app_src = solid_source_manager_add_buffer(
        sm, "abi_interop.sl", (StringView){(const uint8_t *)combined, len1 + len2}
    );
    SyntaxParseResult app_pr = solid_syntax_parse(app_src, ast_arena);
    if (app_pr.program == NULL || app_pr.diagnostics.count > 0) {
        fprintf(stderr, "gen_ir_abi_obj: syntax parse error (%zu diags)\n", app_pr.diagnostics.count);
        for (size_t i = 0; i < app_pr.diagnostics.count; ++i) {
            fprintf(stderr, "  syntax[%zu]: code=%u %.*s\n",
                    i, app_pr.diagnostics.data[i].code,
                    (int)app_pr.diagnostics.data[i].message.length,
                    (const char *)app_pr.diagnostics.data[i].message.data);
        }
        return 1;
    }

    SemanticUnitInput app_unit;
    app_unit.source = app_src;
    app_unit.ast = app_pr.program;
    app_unit.rel_path = solid_string_view_from_cstr("abi_interop.sl");
    app_unit.is_test_unit = false;

    SemanticProjectDepInput dep;
    dep.dep_key = solid_string_view_from_cstr("core");
    dep.target_project_id = 0u;

    SemanticProjectInput projs[2];
    projs[0].project_id = 0u;
    projs[0].project_key = solid_string_view_from_cstr("core");
    projs[0].is_core = true;
    projs[0].is_entry = false;
    projs[0].dependencies = solid_semantic_proj_dep_slice_make(NULL, 0);
    projs[0].embeds = solid_semantic_embed_input_slice_make(NULL, 0);
    projs[0].libraries = solid_semantic_lib_input_slice_make(NULL, 0);
    projs[0].units = solid_semantic_unit_input_slice_make(core_units, 23);

    projs[1].project_id = 1u;
    projs[1].project_key = solid_string_view_from_cstr("abi_interop");
    projs[1].is_core = false;
    projs[1].is_entry = true;
    projs[1].dependencies = solid_semantic_proj_dep_slice_make(&dep, 1);
    projs[1].embeds = solid_semantic_embed_input_slice_make(NULL, 0);
    projs[1].libraries = solid_semantic_lib_input_slice_make(NULL, 0);
    projs[1].units = solid_semantic_unit_input_slice_make(&app_unit, 1);

    SemanticInput sem_in;
    sem_in.projects = solid_semantic_proj_input_slice_make(projs, 2);
    SemanticOptions sem_opts = host_semantic_options();

    SemanticAnalyzeResult sem_res = solid_semantic_analyze(&sem_in, &sem_opts, sem_arena);
    if (sem_res.program == NULL) {
        fprintf(stderr, "gen_ir_abi_obj: semantic analyze failed (%zu diags)\n", sem_res.diagnostics.count);
        for (size_t i = 0; i < sem_res.diagnostics.count; ++i) {
            fprintf(stderr, "  sema[%zu]: code=%u %.*s\n",
                    i, sem_res.diagnostics.data[i].code,
                    (int)sem_res.diagnostics.data[i].message.length,
                    (const char *)sem_res.diagnostics.data[i].message.data);
        }
        return 1;
    }

    IrEmitOptions ir_opts;
    memset(&ir_opts, 0, sizeof(ir_opts));
    ir_opts.module_name = solid_string_view_from_cstr("abi_interop");
    ir_opts.emit_flags = IR_EMIT_OBJECT;
    ir_opts.artifact = IR_ARTIFACT_STATIC_LIB;
    ir_opts.emit_project_id = SEMANTIC_INVALID_ID;
    ir_opts.opt_level = IR_OPT_DEFAULT;
    ir_opts.reloc_mode = IR_RELOC_DEFAULT;
    ir_opts.code_model = IR_CODE_MODEL_DEFAULT;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = false;

    IrEmitResult ir_res = solid_ir_emit(sem_res.program, &ir_opts, ir_arena);
    if (!ir_res.ok || ir_res.output.object.count == 0) {
        fprintf(stderr, "gen_ir_abi_obj: solid_ir_emit failed (%zu diags)\n", ir_res.diagnostics.count);
        for (size_t i = 0; i < ir_res.diagnostics.count; ++i) {
            fprintf(stderr, "  ir[%zu]: code=%u %.*s\n",
                    i, ir_res.diagnostics.data[i].code,
                    (int)ir_res.diagnostics.data[i].message.length,
                    (const char *)ir_res.diagnostics.data[i].message.data);
        }
        return 1;
    }

    FILE *fp = fopen(out_path, "wb");
    if (fp == NULL) {
        fprintf(stderr, "gen_ir_abi_obj: failed to open %s for writing\n", out_path);
        return 1;
    }
    size_t written = fwrite(ir_res.output.object.data, 1, ir_res.output.object.count, fp);
    int close_rc = fclose(fp);
    if (written != ir_res.output.object.count || close_rc != 0) {
        fprintf(stderr, "gen_ir_abi_obj: failed to write %s\n", out_path);
        return 1;
    }

    solid_arena_destroy(ir_arena);
    solid_arena_destroy(sem_arena);
    solid_arena_destroy(ast_arena);
    solid_source_manager_destroy(sm);
    return 0;
}
