#ifndef AE_SEMANTIC_SEMANTIC_H
#define AE_SEMANTIC_SEMANTIC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/slice.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>
#include <ae/syntax/syntax.h>

#define SEMANTIC_INVALID_ID UINT32_MAX

typedef uint32_t SemanticTypeId;
typedef uint32_t SemanticRodataId;
typedef uint32_t SemanticGlobalId;
typedef uint32_t SemanticFunctionId;
typedef uint32_t SemanticLocalId;

typedef enum SemanticOs {
    SEMANTIC_OS_LINUX = 0,
    SEMANTIC_OS_WINDOWS = 1,
    SEMANTIC_OS_MACOS = 2,
} SemanticOs;

typedef enum SemanticArch {
    SEMANTIC_ARCH_X86 = 0,
    SEMANTIC_ARCH_X86_64 = 1,
    SEMANTIC_ARCH_AARCH64 = 2,
} SemanticArch;

typedef enum SemanticAbi {
    SEMANTIC_ABI_GNU = 0,
    SEMANTIC_ABI_MUSL = 1,
    SEMANTIC_ABI_MSVC = 2,
    SEMANTIC_ABI_DARWIN = 3,
} SemanticAbi;

typedef enum SemanticEndianness {
    SEMANTIC_ENDIAN_LITTLE = 0,
    SEMANTIC_ENDIAN_BIG = 1,
} SemanticEndianness;

typedef enum SemanticBuildMode {
    SEMANTIC_BUILD_MODE_DEBUG = 0,
    SEMANTIC_BUILD_MODE_RELEASE = 1,
} SemanticBuildMode;

typedef enum SemanticBuildKind {
    SEMANTIC_BUILD_KIND_NORMAL = 0,
    SEMANTIC_BUILD_KIND_TEST = 1,
} SemanticBuildKind;

typedef struct SemanticTarget {
    SemanticOs os;
    SemanticArch arch;
    SemanticAbi abi;
} SemanticTarget;

typedef struct SemanticTargetLayout {
    SemanticTarget target;
    SemanticEndianness endianness;
    uint8_t pointer_size;    /* 4 or 8 */
    uint8_t pointer_align;   /* 4 or 8 */
    uint8_t align_i16;       /* 2 */
    uint8_t align_i32;       /* 4 */
    uint8_t align_i64;       /* 4 or 8 */
    uint8_t align_f32;       /* 4 */
    uint8_t align_f64;       /* 4 or 8 */
    uint64_t max_type_size;  /* isize::MAX */
    uint64_t max_align;      /* Object-format alignment upper bound */
    uint8_t max_atomic_size; /* Max lock-free atomic width in bytes */
} SemanticTargetLayout;

typedef enum SemanticTargetFeature {
    SEMANTIC_FEATURE_SSE2      = 1ull << 0,
    SEMANTIC_FEATURE_SSSE3     = 1ull << 1,
    SEMANTIC_FEATURE_SSE4_1    = 1ull << 2,
    SEMANTIC_FEATURE_SSE4_2    = 1ull << 3,
    SEMANTIC_FEATURE_POPCNT    = 1ull << 4,
    SEMANTIC_FEATURE_LZCNT     = 1ull << 5,
    SEMANTIC_FEATURE_BMI1      = 1ull << 6,
    SEMANTIC_FEATURE_BMI2      = 1ull << 7,
    SEMANTIC_FEATURE_AVX       = 1ull << 8,
    SEMANTIC_FEATURE_AVX2      = 1ull << 9,
    SEMANTIC_FEATURE_FMA       = 1ull << 10,
    SEMANTIC_FEATURE_AES       = 1ull << 11,
    SEMANTIC_FEATURE_PCLMULQDQ = 1ull << 12,
    SEMANTIC_FEATURE_AVX512F   = 1ull << 13,
    SEMANTIC_FEATURE_NEON      = 1ull << 14,
    SEMANTIC_FEATURE_CRC       = 1ull << 15,
    SEMANTIC_FEATURE_PMULL     = 1ull << 16,
    SEMANTIC_FEATURE_SHA2      = 1ull << 17,
    SEMANTIC_FEATURE_DOTPROD   = 1ull << 18,
} SemanticTargetFeature;

typedef enum SemanticDebugInfo {
    SEMANTIC_DEBUG_INFO_DEFAULT = 0, /* Enabled in debug mode, disabled in release mode */
    SEMANTIC_DEBUG_INFO_NONE = 1,
    SEMANTIC_DEBUG_INFO_ENABLED = 2,
} SemanticDebugInfo;

typedef struct SemanticOptions {
    SemanticTarget target;
    SemanticBuildMode mode;
    SemanticBuildKind kind;
    SemanticDebugInfo debug_info;
    uint64_t target_feature_mask; /* Bitwise OR of SemanticTargetFeature; 0 => baseline for target */
} SemanticOptions;

typedef enum SemanticLibraryKind {
    SEMANTIC_LIBRARY_STATIC = 0,
    SEMANTIC_LIBRARY_DYNAMIC = 1,
    SEMANTIC_LIBRARY_FRAMEWORK = 2,
} SemanticLibraryKind;

typedef struct SemanticLibraryInput {
    StringView key; /* Non-empty active [library] logical key */
    SemanticLibraryKind kind;
} SemanticLibraryInput;

typedef struct SemanticEmbedInput {
    StringView key;   /* Non-empty active [embed] key */
    StringView bytes; /* Raw file bytes; {NULL, 0} when empty */
} SemanticEmbedInput;

typedef struct SemanticProjectDepInput {
    StringView dep_key;
    uint32_t target_project_id;
} SemanticProjectDepInput;

typedef struct SemanticUnitInput {
    const Source *source;
    const SyntaxProgram *ast;
    StringView rel_path; /* Normalized relative path under sources.dir or tests.dir using '/' */
    bool is_test_unit;   /* true only for entry project's [test] units in TEST build */
} SemanticUnitInput;

AE_SLICE_DECLARE(SemanticLibraryInputSlice, ae_semantic_lib_input_slice, SemanticLibraryInput);
AE_SLICE_DECLARE(SemanticEmbedInputSlice, ae_semantic_embed_input_slice, SemanticEmbedInput);
AE_SLICE_DECLARE(SemanticProjectDepInputSlice, ae_semantic_proj_dep_slice, SemanticProjectDepInput);
AE_SLICE_DECLARE(SemanticUnitInputSlice, ae_semantic_unit_input_slice, SemanticUnitInput);

typedef struct SemanticProjectInput {
    uint32_t project_id;    /* Must equal index in SemanticInput.projects */
    StringView project_key; /* Stable unique ASCII identifier for internal symbol mangling */
    bool is_core;
    bool is_runtime;        /* Optional hidden compiler runtime package (depends only on core) */
    bool is_entry;
    SemanticProjectDepInputSlice dependencies;
    SemanticEmbedInputSlice embeds;
    SemanticLibraryInputSlice libraries; /* Only entries with non-empty key; anonymous libs omitted */
    SemanticUnitInputSlice units;
} SemanticProjectInput;

AE_SLICE_DECLARE(SemanticProjectInputSlice, ae_semantic_proj_input_slice, SemanticProjectInput);

typedef struct SemanticInput {
    SemanticProjectInputSlice projects;
} SemanticInput;

typedef enum SemanticCallConv {
    SEMANTIC_CALL_CONV_DEFAULT = 0,
    SEMANTIC_CALL_CONV_CDECL = 1,
    SEMANTIC_CALL_CONV_SYSTEM = 2,
} SemanticCallConv;

typedef enum SemanticReturnKind {
    SEMANTIC_RETURN_NONE = 0,  /* Omitted return spec */
    SEMANTIC_RETURN_VALUE = 1, /* Returns value of return_type_id */
    SEMANTIC_RETURN_NEVER = 2, /* `: never` */
} SemanticReturnKind;

typedef enum SemanticLinkage {
    SEMANTIC_LINKAGE_INTERNAL = 0,       /* Project/module-private symbol (hidden) */
    SEMANTIC_LINKAGE_EXPORT = 1,         /* @export("sym"); enters dylib export table iff is_entry_project */
    SEMANTIC_LINKAGE_IMPORT_STATIC = 2,  /* @import("sym") or @import(lib, "sym") with kind = "static" */
    SEMANTIC_LINKAGE_IMPORT_DYNAMIC = 3, /* @import(lib, "sym") with kind = "dynamic" or "framework" */
    SEMANTIC_LINKAGE_INTRINSIC = 4,      /* @intrinsic function in core */
} SemanticLinkage;

typedef enum SemanticMemoryOrder {
    SEMANTIC_MEMORDER_NONE = 0,
    SEMANTIC_MEMORDER_RELAXED = 1,
    SEMANTIC_MEMORDER_ACQUIRE = 2,
    SEMANTIC_MEMORDER_RELEASE = 3,
    SEMANTIC_MEMORDER_ACQ_REL = 4,
    SEMANTIC_MEMORDER_SEQ_CST = 5,
} SemanticMemoryOrder;

typedef enum SemanticIntrinsicKind {
    SEMANTIC_INTRINSIC_NONE = 0,
    SEMANTIC_INTRINSIC_TRAP,
    SEMANTIC_INTRINSIC_FRAME_ADDRESS,
    SEMANTIC_INTRINSIC_COUNT_ONES,
    SEMANTIC_INTRINSIC_LEADING_ZEROS,
    SEMANTIC_INTRINSIC_TRAILING_ZEROS,
    SEMANTIC_INTRINSIC_BYTE_SWAP,
    SEMANTIC_INTRINSIC_BIT_REVERSE,
    SEMANTIC_INTRINSIC_MUL_HIGH,
    SEMANTIC_INTRINSIC_FABS,
    SEMANTIC_INTRINSIC_COPYSIGN,
    SEMANTIC_INTRINSIC_SQRT,
    SEMANTIC_INTRINSIC_MUL_ADD,
    SEMANTIC_INTRINSIC_FMA,
    SEMANTIC_INTRINSIC_FLOOR,
    SEMANTIC_INTRINSIC_CEIL,
    SEMANTIC_INTRINSIC_TRUNC,
    SEMANTIC_INTRINSIC_ROUND_EVEN,
    SEMANTIC_INTRINSIC_UNALIGNED_LOAD,
    SEMANTIC_INTRINSIC_UNALIGNED_STORE,
    SEMANTIC_INTRINSIC_VOLATILE_LOAD,
    SEMANTIC_INTRINSIC_VOLATILE_STORE,
    SEMANTIC_INTRINSIC_COPY_BYTES,
    SEMANTIC_INTRINSIC_MOVE_BYTES,
    SEMANTIC_INTRINSIC_FILL_BYTES,
    SEMANTIC_INTRINSIC_ATOMIC_LOAD,
    SEMANTIC_INTRINSIC_ATOMIC_STORE,
    SEMANTIC_INTRINSIC_ATOMIC_SWAP,
    SEMANTIC_INTRINSIC_ATOMIC_FETCH_ADD,
    SEMANTIC_INTRINSIC_ATOMIC_FETCH_SUB,
    SEMANTIC_INTRINSIC_ATOMIC_FETCH_AND,
    SEMANTIC_INTRINSIC_ATOMIC_FETCH_OR,
    SEMANTIC_INTRINSIC_ATOMIC_FETCH_XOR,
    SEMANTIC_INTRINSIC_ATOMIC_CAS,
    SEMANTIC_INTRINSIC_ATOMIC_CAS_WEAK,
    SEMANTIC_INTRINSIC_ATOMIC_FENCE,
    SEMANTIC_INTRINSIC_COMPILER_FENCE,
    SEMANTIC_INTRINSIC_ATOMIC_SPIN_LOOP,

    /* Simd$[T, N] intrinsics (57) */
    SEMANTIC_INTRINSIC_SIMD_SPLAT,
    SEMANTIC_INTRINSIC_SIMD_FROM_ARRAY,
    SEMANTIC_INTRINSIC_SIMD_TO_ARRAY,
    SEMANTIC_INTRINSIC_SIMD_LOAD,
    SEMANTIC_INTRINSIC_SIMD_UNALIGNED_LOAD,
    SEMANTIC_INTRINSIC_SIMD_STORE,
    SEMANTIC_INTRINSIC_SIMD_UNALIGNED_STORE,
    SEMANTIC_INTRINSIC_SIMD_EXTRACT,
    SEMANTIC_INTRINSIC_SIMD_REPLACE,
    SEMANTIC_INTRINSIC_SIMD_ADD,
    SEMANTIC_INTRINSIC_SIMD_SUB,
    SEMANTIC_INTRINSIC_SIMD_MUL,
    SEMANTIC_INTRINSIC_SIMD_MIN,
    SEMANTIC_INTRINSIC_SIMD_MAX,
    SEMANTIC_INTRINSIC_SIMD_NEGATE,
    SEMANTIC_INTRINSIC_SIMD_ABS,
    SEMANTIC_INTRINSIC_SIMD_DIV,
    SEMANTIC_INTRINSIC_SIMD_SQRT,
    SEMANTIC_INTRINSIC_SIMD_MUL_ADD,
    SEMANTIC_INTRINSIC_SIMD_FMA,
    SEMANTIC_INTRINSIC_SIMD_FLOOR,
    SEMANTIC_INTRINSIC_SIMD_CEIL,
    SEMANTIC_INTRINSIC_SIMD_TRUNC,
    SEMANTIC_INTRINSIC_SIMD_ROUND_EVEN,
    SEMANTIC_INTRINSIC_SIMD_IS_NAN,
    SEMANTIC_INTRINSIC_SIMD_IS_FINITE,
    SEMANTIC_INTRINSIC_SIMD_BIT_AND,
    SEMANTIC_INTRINSIC_SIMD_BIT_OR,
    SEMANTIC_INTRINSIC_SIMD_BIT_XOR,
    SEMANTIC_INTRINSIC_SIMD_BIT_NOT,
    SEMANTIC_INTRINSIC_SIMD_BIT_AND_NOT,
    SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT,
    SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT,
    SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT_LANES,
    SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT_LANES,
    SEMANTIC_INTRINSIC_SIMD_SATURATING_ADD,
    SEMANTIC_INTRINSIC_SIMD_SATURATING_SUB,
    SEMANTIC_INTRINSIC_SIMD_LANES_EQUAL,
    SEMANTIC_INTRINSIC_SIMD_LANES_NOT_EQUAL,
    SEMANTIC_INTRINSIC_SIMD_LANES_LESS_THAN,
    SEMANTIC_INTRINSIC_SIMD_LANES_LESS_EQUAL,
    SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_THAN,
    SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_EQUAL,
    SEMANTIC_INTRINSIC_SIMD_SELECT,
    SEMANTIC_INTRINSIC_SIMD_REDUCE_ADD,
    SEMANTIC_INTRINSIC_SIMD_REDUCE_MIN,
    SEMANTIC_INTRINSIC_SIMD_REDUCE_MAX,
    SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_AND,
    SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_OR,
    SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_XOR,
    SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_LOW,
    SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_HIGH,
    SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_EVEN,
    SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_ODD,
    SEMANTIC_INTRINSIC_SIMD_REVERSE,
    SEMANTIC_INTRINSIC_SIMD_SPLAT_LANE,
    SEMANTIC_INTRINSIC_SIMD_ROTATE_LEFT,
    SEMANTIC_INTRINSIC_SIMD_SWIZZLE,
    SEMANTIC_INTRINSIC_SIMD_LOW_HALF,
    SEMANTIC_INTRINSIC_SIMD_HIGH_HALF,
    SEMANTIC_INTRINSIC_SIMD_FROM_HALVES,
    SEMANTIC_INTRINSIC_SIMD_CAST,

    /* SimdMask$[T, N] intrinsics (18) */
    SEMANTIC_INTRINSIC_SIMD_MASK_SPLAT,
    SEMANTIC_INTRINSIC_SIMD_MASK_FROM_ARRAY,
    SEMANTIC_INTRINSIC_SIMD_MASK_TO_ARRAY,
    SEMANTIC_INTRINSIC_SIMD_MASK_FROM_BITMASK,
    SEMANTIC_INTRINSIC_SIMD_MASK_TO_BITMASK,
    SEMANTIC_INTRINSIC_SIMD_MASK_CAST,
    SEMANTIC_INTRINSIC_SIMD_MASK_EXTRACT,
    SEMANTIC_INTRINSIC_SIMD_MASK_REPLACE,
    SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND,
    SEMANTIC_INTRINSIC_SIMD_MASK_BIT_OR,
    SEMANTIC_INTRINSIC_SIMD_MASK_BIT_XOR,
    SEMANTIC_INTRINSIC_SIMD_MASK_BIT_NOT,
    SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND_NOT,
    SEMANTIC_INTRINSIC_SIMD_MASK_ANY,
    SEMANTIC_INTRINSIC_SIMD_MASK_ALL,
    SEMANTIC_INTRINSIC_SIMD_MASK_LOW_HALF,
    SEMANTIC_INTRINSIC_SIMD_MASK_HIGH_HALF,
    SEMANTIC_INTRINSIC_SIMD_MASK_FROM_HALVES,
} SemanticIntrinsicKind;

typedef struct SemanticIntrinsicInfo {
    SemanticIntrinsicKind kind;
    SemanticMemoryOrder success_order;    /* Used by ATOMIC_* and *_FENCE */
    SemanticMemoryOrder failure_order;    /* Used by ATOMIC_CAS / ATOMIC_CAS_WEAK */
    SemanticTypeId target_type_id;        /* Operand type T or owner Simd/SimdMask type */
    SemanticTypeId aux_type_id;           /* Target Simd/SimdMask type for cast$[U] or half type */
    uint64_t const_arg;                   /* Const generic arg for splat_lane$[IDX] / rotate_left$[AMOUNT] */
} SemanticIntrinsicInfo;

typedef enum SemanticTypeKind {
    SEMANTIC_TYPE_BOOL = 0,
    SEMANTIC_TYPE_I8,
    SEMANTIC_TYPE_I16,
    SEMANTIC_TYPE_I32,
    SEMANTIC_TYPE_I64,
    SEMANTIC_TYPE_ISIZE,
    SEMANTIC_TYPE_U8,
    SEMANTIC_TYPE_U16,
    SEMANTIC_TYPE_U32,
    SEMANTIC_TYPE_U64,
    SEMANTIC_TYPE_USIZE,
    SEMANTIC_TYPE_F32,
    SEMANTIC_TYPE_F64,
    SEMANTIC_TYPE_SIMD,
    SEMANTIC_TYPE_SIMD_MASK,
    SEMANTIC_TYPE_STRUCT,
    SEMANTIC_TYPE_UNION,
    SEMANTIC_TYPE_ENUM,
    SEMANTIC_TYPE_VARIANT,
    SEMANTIC_TYPE_ARRAY,
    SEMANTIC_TYPE_REFERENCE,
    SEMANTIC_TYPE_FUNCTION,
} SemanticTypeKind;

typedef struct SemanticFieldLayout {
    StringView name;
    SemanticTypeId type_id;
    uint64_t offset;
} SemanticFieldLayout;

typedef struct SemanticVariantCaseLayout {
    StringView name;
    SemanticTypeId payload_type_id; /* SEMANTIC_INVALID_ID for payloadless case */
    uint64_t tag_value;
} SemanticVariantCaseLayout;

typedef struct SemanticEnumMemberValue {
    StringView name;
    uint64_t raw_bits; /* Two's-complement bits for signed underlying types */
} SemanticEnumMemberValue;

AE_SLICE_DECLARE(SemanticTypeIdSlice, ae_semantic_type_id_slice, SemanticTypeId);
AE_SLICE_DECLARE(SemanticFieldLayoutSlice, ae_semantic_field_layout_slice, SemanticFieldLayout);
AE_SLICE_DECLARE(SemanticVariantCaseLayoutSlice, ae_semantic_variant_case_slice, SemanticVariantCaseLayout);
AE_SLICE_DECLARE(SemanticEnumMemberValueSlice, ae_semantic_enum_member_slice, SemanticEnumMemberValue);

typedef struct SemanticType {
    SemanticTypeId id;
    SemanticTypeKind kind;
    StringView debug_name;
    uint64_t size;  /* 0 only for incomplete struct; >= 1 for all complete types */
    uint64_t align; /* 0 only for incomplete struct; power of 2 in [1, target.max_align] */
    bool is_complete;
    bool is_intrinsic;

    union {
        struct {
            SemanticFieldLayoutSlice fields;
        } record; /* STRUCT / UNION */
        struct {
            SemanticTypeId underlying_type_id;
            SemanticEnumMemberValueSlice members;
        } enum_info;
        struct {
            SemanticTypeId tag_type_id;
            uint64_t payload_offset;
            SemanticVariantCaseLayoutSlice cases;
        } variant_info;
        struct {
            SemanticTypeId element_type_id;
            uint64_t length;
        } array_info;
        struct {
            SemanticTypeId element_type_id;
            uint32_t lane_count;
        } simd_info; /* SIMD / SIMD_MASK */
        struct {
            SyntaxReferenceModifier modifier;
            SemanticTypeId pointee_type_id;
        } ref_info;
        struct {
            SemanticTypeIdSlice parameter_types;
            SemanticCallConv call_conv;
            SemanticReturnKind return_kind;
            SemanticTypeId return_type_id; /* Valid iff return_kind == SEMANTIC_RETURN_VALUE */
        } func_info;
    } data;
} SemanticType;

AE_SLICE_DECLARE(SemanticTypeSlice, ae_semantic_type_slice, SemanticType);

typedef struct SemanticCoreTypes {
    SemanticTypeId type_bool;
    SemanticTypeId type_i8;
    SemanticTypeId type_i16;
    SemanticTypeId type_i32;
    SemanticTypeId type_i64;
    SemanticTypeId type_isize;
    SemanticTypeId type_u8;
    SemanticTypeId type_u16;
    SemanticTypeId type_u32;
    SemanticTypeId type_u64;
    SemanticTypeId type_usize;
    SemanticTypeId type_f32;
    SemanticTypeId type_f64;
    SemanticTypeId type_string;  /* core::String */
    SemanticTypeId type_u8_view; /* core::View$[u8] */
} SemanticCoreTypes;

typedef struct SemanticRodata {
    SemanticRodataId id;
    StringView bytes; /* Non-empty raw bytes (length > 0), deduplicated across program */
} SemanticRodata;

AE_SLICE_DECLARE(SemanticRodataSlice, ae_semantic_rodata_slice, SemanticRodata);

typedef enum SemanticConstKind {
    SEMANTIC_CONST_ZERO = 0,       /* Full all-zero bytes (incl. padding & inactive payload) */
    SEMANTIC_CONST_BOOL,
    SEMANTIC_CONST_INT,            /* Integer or Enum raw two's-complement bits */
    SEMANTIC_CONST_FLOAT,          /* Exact IEEE 754 bit pattern (low 32b for f32, 64b for f64) */
    SEMANTIC_CONST_NULL_REF,       /* Zero-address data or function reference */
    SEMANTIC_CONST_NUMERIC_ADDR,   /* Non-zero constant address from @bitcast (e.g. MMIO) */
    SEMANTIC_CONST_RODATA_PTR,     /* Relocatable pointer into rodata[id] + byte_offset */
    SEMANTIC_CONST_GLOBAL_ADDR,    /* Relocatable pointer to globals[id] + byte_offset */
    SEMANTIC_CONST_FUNC_ADDR,      /* Relocatable function entry pointer functions[id] */
    SEMANTIC_CONST_COMPOSITE,      /* Struct / Array / Variant (tag + optional payload) / Union (1 active field) */
} SemanticConstKind;

typedef struct SemanticConstValue SemanticConstValue;
AE_SLICE_DECLARE(SemanticConstValueSlice, ae_semantic_const_slice, SemanticConstValue);

struct SemanticConstValue {
    SemanticConstKind kind;
    SemanticTypeId type_id;
    union {
        bool bool_val;
        uint64_t int_bits;
        uint64_t float_bits;
        uint64_t addr_bits;
        struct {
            SemanticRodataId rodata_id;
            uint64_t byte_offset;
        } rodata_ptr;
        struct {
            SemanticGlobalId global_id;
            uint64_t byte_offset;
        } global_addr;
        SemanticFunctionId func_id;
        struct {
            uint32_t variant_case_index; /* Used when type is VARIANT */
            uint32_t union_field_index;  /* Used when type is UNION (elements.count == 1) */
            SemanticConstValueSlice elements;
        } composite;
    } data;
};

typedef enum SemanticGlobalStorageKind {
    SEMANTIC_GLOBAL_STATIC_CONST = 0, /* @const let ... = var init: read-only static storage (.rodata) */
    SEMANTIC_GLOBAL_STATIC_MUT = 1,   /* @static let ... = var init: mutable static storage (.data/.bss) */
    SEMANTIC_GLOBAL_THREAD_LOCAL = 2, /* @thread_local let ... = var init: thread-local storage (.tdata/.tbss) */
    SEMANTIC_GLOBAL_EXTERNAL = 3,     /* @import let: external object symbol (no local storage) */
} SemanticGlobalStorageKind;

typedef struct SemanticGlobal {
    SemanticGlobalId id;
    uint32_t project_id;
    bool is_entry_project;
    StringView debug_name;
    StringView link_name;
    SemanticTypeId type_id;         /* Binding type (&[mod] T) */
    SemanticTypeId storage_type_id; /* Underlying object type T (may be incomplete struct for EXTERNAL) */
    SemanticGlobalStorageKind storage_kind;
    SemanticLinkage linkage;
    bool has_initializer;           /* false iff storage_kind == SEMANTIC_GLOBAL_EXTERNAL */
    SemanticConstValue initializer;
    const Source *source;
    Span span;
} SemanticGlobal;

AE_SLICE_DECLARE(SemanticGlobalSlice, ae_semantic_global_slice, SemanticGlobal);

typedef enum SemanticBuiltinOp {
    SEMANTIC_BUILTIN_ITOI = 0,
    SEMANTIC_BUILTIN_FTOF,
    SEMANTIC_BUILTIN_ITOF,
    SEMANTIC_BUILTIN_FTOI,
    SEMANTIC_BUILTIN_ITOE,
    SEMANTIC_BUILTIN_ETOI,
    SEMANTIC_BUILTIN_BITCAST,
    SEMANTIC_BUILTIN_OFFSET,
    SEMANTIC_BUILTIN_IS_NULL,
    SEMANTIC_BUILTIN_REF_NARROW,
} SemanticBuiltinOp;

typedef enum SemanticExprKind {
    SEMANTIC_EXPR_CONST = 0,
    SEMANTIC_EXPR_LOCAL_REF,
    SEMANTIC_EXPR_GLOBAL_REF,
    SEMANTIC_EXPR_FUNC_REF,
    SEMANTIC_EXPR_UNARY,
    SEMANTIC_EXPR_BINARY,
    SEMANTIC_EXPR_FIELD_ACCESS,
    SEMANTIC_EXPR_INDEX,
    SEMANTIC_EXPR_CALL,
    SEMANTIC_EXPR_VARIANT_IS,
    SEMANTIC_EXPR_COMPOSITE,
    SEMANTIC_EXPR_BUILTIN,
    SEMANTIC_EXPR_UNINIT,
    SEMANTIC_EXPR_ARRAY_FILL,
} SemanticExprKind;

typedef struct SemanticExpr SemanticExpr;
AE_SLICE_DECLARE(SemanticExprPtrSlice, ae_semantic_expr_ptr_slice, const SemanticExpr *);

typedef struct SemanticCompositeItem {
    uint32_t target_index; /* Struct/union field index, array index, or 0 for variant payload */
    const SemanticExpr *value;
} SemanticCompositeItem;

AE_SLICE_DECLARE(SemanticCompositeItemSlice, ae_semantic_comp_item_slice, SemanticCompositeItem);

struct SemanticExpr {
    SemanticExprKind kind;
    SemanticTypeId type_id; /* SEMANTIC_INVALID_ID only for CALL with NONE/NEVER return */
    Span span;

    union {
        SemanticConstValue const_val;
        SemanticLocalId local_id;
        SemanticGlobalId global_id;
        SemanticFunctionId func_id;
        struct {
            SyntaxOperator op;
            Span op_span;
            const SemanticExpr *operand;
        } unary;
        struct {
            SyntaxOperator op;
            Span op_span;
            const SemanticExpr *left;
            const SemanticExpr *right;
        } binary;
        struct {
            const SemanticExpr *base;
            uint32_t field_index;
            bool is_ref_projection; /* true when base is &[mod] T, false when aggregate value */
            Span op_span;
        } field_access;
        struct {
            const SemanticExpr *base;
            const SemanticExpr *index;
            bool is_ref_projection; /* true when base is &[mod] [N]T, false when array value */
            Span op_span;
        } index_expr;
        struct {
            const SemanticExpr *callee;
            SemanticExprPtrSlice arguments;
            Span op_span;
        } call;
        struct {
            const SemanticExpr *base;
            uint32_t case_index;
            Span op_span;
        } variant_op;
        struct {
            uint32_t variant_case_index;      /* Used when type is VARIANT */
            SemanticCompositeItemSlice items; /* Strictly in source evaluation order */
        } composite;
        struct {
            SemanticBuiltinOp op;
            const SemanticExpr *operand;
            const SemanticExpr *second_operand; /* Used only by SEMANTIC_BUILTIN_OFFSET */
        } builtin;
        struct {
            const SemanticExpr *element; /* Used by SEMANTIC_EXPR_ARRAY_FILL */
        } array_fill;
    } data;
};

typedef enum SemanticStmtKind {
    SEMANTIC_STMT_BLOCK = 0,
    SEMANTIC_STMT_LOCAL_INIT,
    SEMANTIC_STMT_SET,
    SEMANTIC_STMT_IF,
    SEMANTIC_STMT_MATCH,
    SEMANTIC_STMT_WHILE,
    SEMANTIC_STMT_DEFER,
    SEMANTIC_STMT_BREAK,
    SEMANTIC_STMT_CONTINUE,
    SEMANTIC_STMT_RETURN,
    SEMANTIC_STMT_EXPR,
} SemanticStmtKind;

typedef struct SemanticStmt SemanticStmt;
AE_SLICE_DECLARE(SemanticStmtPtrSlice, ae_semantic_stmt_ptr_slice, const SemanticStmt *);

typedef struct SemanticMatchArm {
    uint32_t *case_indices;
    uint32_t case_count;
    bool has_binding;
    SemanticLocalId binding_local;
    const SemanticStmt *body_block;
} SemanticMatchArm;

AE_SLICE_DECLARE(SemanticMatchArmSlice, ae_semantic_match_arm_slice, SemanticMatchArm);

struct SemanticStmt {
    SemanticStmtKind kind;
    Span span;
    union {
        struct {
            SemanticStmtPtrSlice statements;
        } block;
        struct {
            SemanticLocalId local_id;
            const SemanticExpr *initializer; /* May be SEMANTIC_EXPR_UNINIT for uninitialized storage */
        } local_init;
        struct {
            const SemanticExpr *lhs; /* Writable data reference (&T or &writeonly T) */
            const SemanticExpr *rhs;
            Span op_span;
        } set_stmt;
        struct {
            const SemanticExpr *condition;
            const SemanticStmt *then_block;
            const SemanticStmt *else_branch; /* NULL, BLOCK, or IF */
        } if_stmt;
        struct {
            const SemanticExpr *scrutinee;
            bool is_ref_projection; /* true when scrutinee is &V or &readonly V */
            SemanticMatchArmSlice arms;
            const SemanticStmt *else_block; /* NULL or SEMANTIC_STMT_BLOCK */
        } match_stmt;
        struct {
            const SemanticExpr *condition;
            const SemanticStmt *body_block;
        } while_stmt;
        struct {
            const SemanticStmt *statement;
        } defer_stmt;
        struct {
            const SemanticExpr *value; /* NULL iff return_kind == SEMANTIC_RETURN_NONE */
        } return_stmt;
        struct {
            const SemanticExpr *expression; /* Always SEMANTIC_EXPR_CALL */
        } expr_stmt;
    } data;
};

typedef struct SemanticLocal {
    SemanticLocalId id;
    StringView name;
    SemanticTypeId type_id;         /* Binding type (&[mod] T when is_stack_storage) */
    bool is_parameter;
    bool is_stack_storage;          /* true iff created by local `let x = var init;` */
    SemanticTypeId storage_type_id; /* Stack object type T when is_stack_storage, else type_id */
    Span span;
} SemanticLocal;

AE_SLICE_DECLARE(SemanticLocalSlice, ae_semantic_local_slice, SemanticLocal);

typedef struct SemanticFunction {
    SemanticFunctionId id;
    uint32_t project_id;
    bool is_entry_project;
    StringView debug_name;     /* Human-readable name incl. concrete generic args */
    StringView qualified_name; /* Exact @function() string (project-internal, no generic args) */
    StringView link_name;
    SemanticTypeId signature_type_id; /* SEMANTIC_TYPE_FUNCTION */
    SemanticCallConv call_conv;
    SemanticReturnKind return_kind;
    SemanticLinkage linkage;
    SemanticIntrinsicInfo intrinsic;
    bool is_entry;
    bool is_runtime_hook; /* True for C-ABI runtime hooks (__ae_trap*, __ae_test_*) */
    bool is_cold;
    bool is_noinline;
    uint32_t parameter_count;
    SemanticLocalSlice locals; /* Parameters occupy [0, parameter_count) */
    const SemanticStmt *body;  /* NULL for IMPORT_* and INTRINSIC */
    const Source *source;
    Span span;
    Span body_end_span;        /* Closing '}' span when body != NULL (for `: never` end trap) */
} SemanticFunction;

AE_SLICE_DECLARE(SemanticFunctionSlice, ae_semantic_function_slice, SemanticFunction);

typedef struct SemanticTestCase {
    SemanticFunctionId function_id;
    StringView qualified_name;  /* Project-internal name, e.g. "test_add" or "math::test_dot" */
    bool expect_trap;           /* true when @expect_trap or @expect_trap("...") is present */
    bool has_expect_trap_msg;   /* true when @expect_trap("substr") specifies a substring */
    StringView expect_trap_msg; /* Decoded UTF-8 expected trap substring */
    const Source *source;
    Span span;
} SemanticTestCase;

AE_SLICE_DECLARE(SemanticTestCaseSlice, ae_semantic_test_case_slice, SemanticTestCase);

typedef struct SemanticProgram {
    SemanticTargetLayout target;
    SemanticBuildMode mode;
    SemanticBuildKind kind;
    bool debug_info_enabled;
    SemanticCoreTypes core_types;
    uint32_t project_count;                   /* Number of projects in SemanticInput.projects */
    uint32_t runtime_project_id;              /* UINT32_MAX when no runtime project is present */
    bool has_entry;
    SemanticFunctionId entry_function_id;     /* SEMANTIC_INVALID_ID when !has_entry */
    SemanticFunctionId rt_trap_id;            /* Optional runtime::__ae_trap hook */
    SemanticFunctionId rt_trap_at_id;         /* Optional runtime::__ae_trap_at hook */
    SemanticFunctionId rt_test_fail_id;       /* Optional runtime::__ae_test_fail hook */
    SemanticFunctionId rt_test_abort_id;      /* Optional runtime::__ae_test_abort hook */
    SemanticFunctionId rt_test_log_id;        /* Optional runtime::__ae_test_log hook */
    SemanticFunctionId rt_test_main_id;       /* Optional runtime::__ae_rt_test_main hook */
    SemanticTypeSlice types;
    SemanticRodataSlice rodata;
    SemanticGlobalSlice globals;
    SemanticFunctionSlice functions;
    SemanticTestCaseSlice tests; /* Populated in SEMANTIC_BUILD_KIND_TEST for entry project */
} SemanticProgram;

typedef enum SemanticDiagnosticCode {
    /* 1..99: Annotations, calling conventions, @entry, core & @intrinsic */
    SEMANTIC_ERROR_UNKNOWN_ANNOTATION = 1,
    SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET = 2,
    SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS = 3,
    SEMANTIC_ERROR_DUPLICATE_ANNOTATION = 4,
    SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS = 5,
    SEMANTIC_ERROR_INVALID_CALL_CONV = 6,
    SEMANTIC_ERROR_MULTIPLE_ENTRIES = 7,
    SEMANTIC_ERROR_INVALID_ENTRY_SIGNATURE = 8,
    SEMANTIC_ERROR_INTRINSIC_OUTSIDE_CORE = 9,
    SEMANTIC_ERROR_CORE_INVALID_DEPENDENCY = 10,
    SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH = 11,
    SEMANTIC_ERROR_UNSUPPORTED_TARGET_ATOMIC = 12,
    SEMANTIC_ERROR_INVALID_TEST_SIGNATURE = 13,

    /* 100..199: Namespaces, name resolution, shadowing, visibility & cross-project API */
    SEMANTIC_ERROR_DUPLICATE_DECLARATION = 100,
    SEMANTIC_ERROR_SHADOWING_FORBIDDEN = 101,
    SEMANTIC_ERROR_UNRESOLVED_NAME = 102,
    SEMANTIC_ERROR_INACCESSIBLE_SYMBOL = 103,
    SEMANTIC_ERROR_PUBLIC_EXPOSES_INTERNAL = 104,
    SEMANTIC_ERROR_INVALID_VISIBILITY = 105,
    SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION = 106,
    SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION = 107,
    SEMANTIC_ERROR_INVALID_ASSOCIATED_OWNER = 108,
    SEMANTIC_ERROR_MISSING_DIRECT_DEPENDENCY = 109,

    /* 200..299: Types, incomplete struct, layout & @align */
    SEMANTIC_ERROR_EMPTY_AGGREGATE = 200,
    SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN = 201,
    SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE = 202,
    SEMANTIC_ERROR_INCOMPLETE_TYPE_IN_GENERIC_ARG = 203,
    SEMANTIC_ERROR_RECURSIVE_TYPE_LAYOUT = 204,
    SEMANTIC_ERROR_INVALID_VARIANT_TAG_TYPE = 205,
    SEMANTIC_ERROR_VARIANT_TAG_OVERFLOW = 206,
    SEMANTIC_ERROR_INVALID_ENUM_UNDERLYING_TYPE = 207,
    SEMANTIC_ERROR_MISSING_ENUM_VALUE = 208,
    SEMANTIC_ERROR_DUPLICATE_MEMBER_NAME = 209,
    SEMANTIC_ERROR_INVALID_ARRAY_LENGTH = 210,
    SEMANTIC_ERROR_INVALID_ALIGN_VALUE = 211,
    SEMANTIC_ERROR_LAYOUT_SIZE_OVERFLOW = 212,
    SEMANTIC_ERROR_PARENTHESIZED_TYPE_ARGUMENT = 213,

    /* 300..399: Compile-time evaluation, static initializers, storage primitives & builtins */
    SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION = 300,
    SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE = 301,
    SEMANTIC_ERROR_CONST_EVAL_FAILURE = 302,
    SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER = 303,
    SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE = 304,
    SEMANTIC_ERROR_UNKNOWN_BUILTIN = 305,
    SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS = 306,
    SEMANTIC_ERROR_UNKNOWN_EMBED_KEY = 307,
    SEMANTIC_ERROR_BITCAST_SIZE_MISMATCH = 308,
    SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION = 309,

    /* 400..499: Expressions & type checking */
    SEMANTIC_ERROR_TYPE_MISMATCH = 400,
    SEMANTIC_ERROR_INVALID_OPERATOR_TYPES = 401,
    SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE = 402,
    SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE = 403,
    SEMANTIC_ERROR_NOT_CALLABLE = 404,
    SEMANTIC_ERROR_ARGUMENT_COUNT_MISMATCH = 405,
    SEMANTIC_ERROR_NOT_INDEXABLE = 406,
    SEMANTIC_ERROR_INVALID_SET_TARGET = 407,
    SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED = 408,
    SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL = 409,
    SEMANTIC_ERROR_INVALID_IS_OR_AS = 410,
    SEMANTIC_ERROR_VOID_OR_NEVER_VALUE_USE = 411,

    /* 500..599: Statements, control flow & reachability */
    SEMANTIC_ERROR_MISSING_RETURN = 500,
    SEMANTIC_ERROR_INVALID_RETURN_VALUE = 501,
    SEMANTIC_ERROR_BREAK_OR_CONTINUE_OUTSIDE_LOOP = 502,
    SEMANTIC_ERROR_INVALID_DEFER_STATEMENT = 503,
    SEMANTIC_ERROR_INVALID_EXPR_STATEMENT = 504,
    SEMANTIC_ERROR_INVALID_MATCH = 505,
    SEMANTIC_ERROR_NON_EXHAUSTIVE_MATCH = 506,
    SEMANTIC_ERROR_DUPLICATE_MATCH_CASE = 507,
    SEMANTIC_ERROR_REDUNDANT_MATCH_ELSE = 508,
    SEMANTIC_INFO_UNREACHABLE_CODE = 550, /* DIAGNOSTIC_SEVERITY_INFO */

    /* 600..699: Generics, require constraints & instantiation */
    SEMANTIC_ERROR_INVALID_GENERIC_PARAM = 600,
    SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH = 601,
    SEMANTIC_ERROR_UNINSTANTIATED_GENERIC = 602,
    SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE = 603,
    SEMANTIC_ERROR_STATIC_REQUIRE_FAILED = 604,
    SEMANTIC_ERROR_CAPABILITY_REQUIRE_FAILED = 605,
    SEMANTIC_ERROR_REQUIRE_CYCLE = 606,
    SEMANTIC_ERROR_GENERIC_RECURSIVE_INSTANTIATION = 607,
    SEMANTIC_ERROR_GENERIC_INSTANTIATION_LIMIT = 608,
    SEMANTIC_ERROR_ASSOC_GENERIC_MISMATCH = 609,

    /* 700..799: FFI & external symbols */
    SEMANTIC_ERROR_INVALID_EXTERNAL_SYMBOL_NAME = 700,
    SEMANTIC_ERROR_UNKNOWN_LIBRARY_KEY = 701,
    SEMANTIC_ERROR_INVALID_FFI_DECL = 702,
    SEMANTIC_ERROR_INVALID_C_ABI_TYPE = 703,
    SEMANTIC_ERROR_DUPLICATE_EXPORT_SYMBOL = 704,
    SEMANTIC_ERROR_CONFLICTING_EXTERNAL_SYMBOL = 705,
} SemanticDiagnosticCode;

typedef struct SemanticAnalyzeResult {
    const SemanticProgram *program;
    DiagnosticSlice diagnostics;
} SemanticAnalyzeResult;

uint64_t ae_semantic_baseline_feature_mask(SemanticTarget target);
bool ae_semantic_target_feature_bit(StringView name, uint64_t *out_bit);

SemanticAnalyzeResult ae_semantic_analyze(
    const SemanticInput *input,
    const SemanticOptions *options,
    Arena *result_arena
);

#endif
