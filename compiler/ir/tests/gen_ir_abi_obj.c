/*
 * IR-ABI-02 generator: compiles a comprehensive aelang C-ABI interop module
 * targeting the current host platform into a native object file (.obj / .o)
 * to be linked directly against host-compiled c_abi_interop.c.
 */
#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/ir/ir.h>
#include <ae/semantic/semantic.h>
#include <ae/syntax/syntax.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core_fixture.h"

static const char *const kAeAbiPart1 =
    "struct S1 { a: u8 }\n"
    "struct S2 { a: u8, b: u8 }\n"
    "struct S3 { a: u8, b: u8, c: u8 }\n"
    "struct S4 { a: u32 }\n"
    "struct S5 { a: u8, b: u8, c: u8, d: u8, e: u8 }\n"
    "struct S7 { b: Array$[u8, 7u] }\n"
    "struct S8 { a: u32, b: i32 }\n"
    "struct S9 { b: Array$[u8, 9u] }\n"
    "struct S12 { a: u32, b: u32, c: u32 }\n"
    "struct S16 { a: i64, b: i64 }\n"
    "struct S20 { a: u32, b: u32, c: u32, d: u32, e: u32 }\n"
    "struct S24 { a: i64, b: i64, c: i64 }\n"
    "struct PairF32 { x: f32, y: f32 }\n"
    "struct Hfa4F32 { v: Array$[f32, 4u] }\n"
    "struct Hfa3F64 { x: f64, y: f64, z: f64 }\n"
    "struct Mixed8 { a: i32, b: f32 }\n"
    "struct Mixed16 { a: i64, b: f64 }\n"
    "@align(16u) struct Aligned16 { a: u64, b: u32 }\n"
    "union Union8 { i: u64, f: f64, b: Array$[u8, 8u] }\n"
    "union Union16 { pair: S16, bytes: Array$[u8, 16u] }\n"
    "\n"
    "// Direction A: C calls aelang by value and receives aggregates by value\n"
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
    "    return S7{ b = Array$[u8, 7u]{ v.b[6u], v.b[5u], v.b[4u], v.b[3u] + 10u8, v.b[2u], v.b[1u], v.b[0u] } };\n"
    "}\n"
    "@export(\"sl_s8\") func sl_s8(v: S8) cdecl: S8 {\n"
    "    return S8{ a = v.a + 7u32, b = v.b - 13 };\n"
    "}\n"
    "@export(\"sl_s9\") func sl_s9(v: S9) cdecl: S9 {\n"
    "    return S9{ b = Array$[u8, 9u]{\n"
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
    "    return Hfa4F32{ v = Array$[f32, 4u]{ v.v[0u] * 2.0f32, v.v[1u] + 1.0f32, v.v[2u] - 0.5f32, v.v[3u] + v.v[0u] } };\n"
    "}\n"
    "@export(\"sl_hfa3_f64\") func sl_hfa3_f64(v: Hfa3F64) cdecl: Hfa3F64 {\n"
    "    return Hfa3F64{ x = v.x + 1.25f64, y = v.y * 2.0f64, z = v.z - v.x };\n"
    "}\n";

static const char *const kAeAbiPart2 =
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
    "    let bonus: &i64 = var flag;\n"
    "    if (a1) { set bonus = 1000i64; }\n"
    "    let sum0: i64 = a0 + *bonus + @itoi(i64, a2.a) + @itoi(i64, a2.b) + @itoi(i64, a2.c)\n"
    "                  + @itoi(i64, a3.a) + @itoi(i64, a3.b);\n"
    "    let sum1: i64 = @itoi(i64, a4.a) + @itoi(i64, a4.b) + @itoi(i64, a4.c)\n"
    "                  + a5.a + a5.b + @ftoi(i64, a7.x + a7.y) + @ftoi(i64, a8);\n"
    "    let sum2: i64 = a6.a + a6.b + a6.c + @itoi(i64, a9.a) + @itoi(i64, a9.b);\n"
    "    return S24{ a = sum0, b = sum1, c = sum2 };\n"
    "}\n"
    "\n"
    "// Direction B: aelang calls C functions implemented in c_abi_interop.c\n"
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

static const char *const kAeAbiPart3 =
    "\n"
    "// Direction D: SysV/Win64 over-aligned & gapped-float ABI + runtime codegen execution\n"
    "@align(8u) struct Pad8F32 { x: f32 }\n"
    "struct TwoF32Gap { a: f32, b: Pad8F32 }\n"
    "@align(16u) struct Over1 { a: u8 }\n"
    "@align(16u) struct OverF32 { a: f32 }\n"
    "struct Pad8 { a: u8, b: u32 }\n"
    "union BigZeroU { p: Pad8, raw: Array$[u8, 32u] }\n"
    "union RelocU { p: &readonly u32, raw: Array$[u64, 2u] }\n"
    "struct RelocBox { u: RelocU, tag: u32 }\n"
    "@const let RT_VAL: &readonly u32 = var 0xCAFE_BABEu32;\n"
    "@const let RT_FWD_PTR: &readonly &readonly RelocBox = var RT_BOX;\n"
    "@const let RT_FWD_TAG: &readonly &readonly u32 = var RT_BOX.tag;\n"
    "@const let RT_BOX: &readonly RelocBox = var RelocBox{ u = RelocU{ p = RT_VAL }, tag = 777u32 };\n"
    "\n"
    "@export(\"sl_two_f32_gap\") func sl_two_f32_gap(v: TwoF32Gap) cdecl: TwoF32Gap {\n"
    "    return TwoF32Gap{ a = v.a + 1.5f32, b = Pad8F32{ x = v.b.x * 2.0f32 } };\n"
    "}\n"
    "@export(\"sl_over1\") func sl_over1(v: Over1) cdecl: Over1 {\n"
    "    return Over1{ a = v.a + 5u8 };\n"
    "}\n"
    "@export(\"sl_over_f32\") func sl_over_f32(v: OverF32) cdecl: OverF32 {\n"
    "    return OverF32{ a = v.a - 3.25f32 };\n"
    "}\n"
    "@export(\"sl_rt_bitcast_zeroed\") func sl_rt_bitcast_zeroed() cdecl: u64 {\n"
    "    let p = @bitcast(Pad8, @zeroed(Pad8));\n"
    "    let raw = @bitcast(u64, @zeroed(Pad8));\n"
    "    let v4 = @bitcast(Simd$[i32, 4u], @zeroed(Simd$[u32, 4u]));\n"
    "    let a4 = @bitcast(Array$[i32, 4u], @zeroed(Array$[u32, 4u]));\n"
    "    let bu = BigZeroU{ p = @zeroed(Pad8) };\n"
    "    let pad_sum = @itoi(u64, bu.raw[0u]) + @itoi(u64, bu.raw[1u]) + @itoi(u64, bu.raw[2u]) + @itoi(u64, bu.raw[3u])\n"
    "                + @itoi(u64, bu.raw[4u]) + @itoi(u64, bu.raw[5u]) + @itoi(u64, bu.raw[6u]) + @itoi(u64, bu.raw[7u]);\n"
    "    return raw + pad_sum + @itoi(u64, p.a) + @itoi(u64, p.b)\n"
    "         + @itoi(u64, Simd$[i32, 4u]::extract(v4, 2u)) + @itoi(u64, a4[3u]);\n"
    "}\n"
    "@export(\"sl_rt_defer_and_alias\") func sl_rt_defer_and_alias(side: &i64) cdecl: S24 {\n"
    "    let s = var S24{ a = 10i64, b = 20i64, c = 30i64 };\n"
    "    set s = S24{ a = (*s).c, b = (*s).b, c = (*s).a };\n"
    "    set s = *s;\n"
    "    let i = var 0i64;\n"
    "    while (*i < 5i64) {\n"
    "        defer set side = *side * 10i64 + *i;\n"
    "        set i = *i + 1i64;\n"
    "        if (*i == 2i64) { continue; }\n"
    "        if (*i == 4i64) { break; }\n"
    "    }\n"
    "    defer set s.a = 999i64;\n"
    "    return *s;\n"
    "}\n"
    "@export(\"sl_rt_reloc_fwd\") func sl_rt_reloc_fwd() cdecl: u64 {\n"
    "    let box_p = *RT_FWD_PTR;\n"
    "    let v = *((*(box_p.u)).p);\n"
    "    let t = **RT_FWD_TAG;\n"
    "    return @itoi(u64, v) + @itoi(u64, t);\n"
    "}\n"
    "@export(\"sl_rt_simd_sat_f32_i32\") func sl_rt_simd_sat_f32_i32(inp: &readonly f32, out: &writeonly i32) cdecl {\n"
    "    let v = Simd$[f32, 4u]::unaligned_load(inp);\n"
    "    Simd$[i32, 4u]::unaligned_store(Simd$[f32, 4u]::cast$[i32](v), out);\n"
    "}\n"
    "@export(\"sl_rt_simd_sat_f32_u32\") func sl_rt_simd_sat_f32_u32(inp: &readonly f32, out: &writeonly u32) cdecl {\n"
    "    let v = Simd$[f32, 4u]::unaligned_load(inp);\n"
    "    Simd$[u32, 4u]::unaligned_store(Simd$[f32, 4u]::cast$[u32](v), out);\n"
    "}\n"
    "@export(\"sl_rt_simd_sat_f64_u32\") func sl_rt_simd_sat_f64_u32(inp: &readonly f64, out: &writeonly u32) cdecl {\n"
    "    let v = Simd$[f64, 4u]::unaligned_load(inp);\n"
    "    Simd$[u32, 4u]::unaligned_store(Simd$[f64, 4u]::cast$[u32](v), out);\n"
    "}\n"
    "@export(\"sl_rt_simd_mask64_and_swz\") func sl_rt_simd_mask64_and_swz(\n"
    "    bits: u64, tbl: &readonly u8, idx: &readonly u8, out: &writeonly u8\n"
    ") cdecl: u64 {\n"
    "    let m = SimdMask$[u8, 64u]::from_bitmask(bits);\n"
    "    let m2 = SimdMask$[u8, 64u]::replace(m, 63u, !SimdMask$[u8, 64u]::extract(m, 63u));\n"
    "    let t = Simd$[u8, 16u]::unaligned_load(tbl);\n"
    "    let iv = Simd$[u8, 16u]::unaligned_load(idx);\n"
    "    Simd$[u8, 16u]::unaligned_store(Simd$[u8, 16u]::swizzle(t, iv), out);\n"
    "    return SimdMask$[u8, 64u]::to_bitmask(m2);\n"
    "}\n";

static SemanticOptions host_semantic_options(void) {
    SemanticOptions o;
    memset(&o, 0, sizeof(o));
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

    SourceManager *sm = ae_source_manager_create();
    Arena *ast_arena = ae_arena_create();
    Arena *sem_arena = ae_arena_create();
    Arena *ir_arena = ae_arena_create();

    SemanticUnitInputSlice core_units = {NULL, 0};
    if (!ae_test_load_core_units(AE_CORE_LIB_DIR, sm, ast_arena, &core_units)) {
        fprintf(stderr, "gen_ir_abi_obj: failed to load core project from %s\n", AE_CORE_LIB_DIR);
        return 1;
    }

    size_t len1 = strlen(kAeAbiPart1);
    size_t len2 = strlen(kAeAbiPart2);
    size_t len3 = strlen(kAeAbiPart3);
    char *combined = (char *)ae_arena_calloc(ast_arena, len1 + len2 + len3 + 1u, 1u);
    memcpy(combined, kAeAbiPart1, len1);
    memcpy(combined + len1, kAeAbiPart2, len2);
    memcpy(combined + len1 + len2, kAeAbiPart3, len3);
    combined[len1 + len2 + len3] = '\0';

    const Source *app_src = ae_source_manager_add_buffer(
        sm, "abi_interop.ae", (StringView){(const uint8_t *)combined, len1 + len2 + len3}
    );
    SyntaxParseResult app_pr = ae_syntax_parse(app_src, ast_arena);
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
    app_unit.rel_path = ae_string_view_from_cstr("abi_interop.ae");
    app_unit.is_test_unit = false;

    SemanticProjectDepInput dep;
    dep.dep_key = ae_string_view_from_cstr("core");
    dep.target_project_id = 0u;

    SemanticProjectInput projs[2];
    memset(projs, 0, sizeof(projs));
    projs[0].project_id = 0u;
    projs[0].project_key = ae_string_view_from_cstr("core");
    projs[0].is_core = true;
    projs[0].is_entry = false;
    projs[0].dependencies = ae_semantic_proj_dep_slice_make(NULL, 0);
    projs[0].embeds = ae_semantic_embed_input_slice_make(NULL, 0);
    projs[0].libraries = ae_semantic_lib_input_slice_make(NULL, 0);
    projs[0].units = core_units;

    projs[1].project_id = 1u;
    projs[1].project_key = ae_string_view_from_cstr("abi_interop");
    projs[1].is_core = false;
    projs[1].is_entry = true;
    projs[1].dependencies = ae_semantic_proj_dep_slice_make(&dep, 1);
    projs[1].embeds = ae_semantic_embed_input_slice_make(NULL, 0);
    projs[1].libraries = ae_semantic_lib_input_slice_make(NULL, 0);
    projs[1].units = ae_semantic_unit_input_slice_make(&app_unit, 1);

    SemanticInput sem_in;
    sem_in.projects = ae_semantic_proj_input_slice_make(projs, 2);
    SemanticOptions sem_opts = host_semantic_options();

    SemanticAnalyzeResult sem_res = ae_semantic_analyze(&sem_in, &sem_opts, sem_arena);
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
    ir_opts.module_name = ae_string_view_from_cstr("abi_interop");
    ir_opts.emit_flags = IR_EMIT_OBJECT;
    ir_opts.artifact = IR_ARTIFACT_STATIC_LIB;
    ir_opts.emit_project_id = SEMANTIC_INVALID_ID;
    ir_opts.opt_level = IR_OPT_DEFAULT;
    ir_opts.reloc_mode = IR_RELOC_DEFAULT;
    ir_opts.code_model = IR_CODE_MODEL_DEFAULT;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = false;

    IrEmitResult ir_res = ae_ir_emit(sem_res.program, &ir_opts, ir_arena);
    if (!ir_res.ok || ir_res.output.object.count == 0) {
        fprintf(stderr, "gen_ir_abi_obj: ae_ir_emit failed (%zu diags)\n", ir_res.diagnostics.count);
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

    ae_arena_destroy(ir_arena);
    ae_arena_destroy(sem_arena);
    ae_arena_destroy(ast_arena);
    ae_source_manager_destroy(sm);
    return 0;
}
