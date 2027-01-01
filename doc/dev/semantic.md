# COMPILER semantic

> 适用规范：[aelang 语言规范](../spec/spec.md)、[aelang 项目规范](../spec/project.md)
> 文档性质：语义分析模块实现指南与验收契约

`ae_semantic`（CMake target：`ae_semantic`）以纯内存方式消费调度层（`cli` 或单元测试）提供的多项目 Parser AST、构建选项与生效资源/库映射，执行名称解析、可见性校验、类型与目标布局计算、编译期求值、控制流与可达性分析、泛型定义阶段检查与按需单态化、FFI 边界校验及 `core` 内建契约验证，输出完全单态化的只读 **`SemanticProgram`（Typed HIR）**。

## 1. 职责与调用契约

构建为 C17 静态库，公开依赖 `ae_common` 与 `ae_syntax`，**严禁依赖 `ae_project`**，不链接任何第三方库。公共类型与生命周期遵循 [COMPILER common](./common.md)，输入 AST 不变量遵循 [COMPILER syntax](./syntax.md)，模块依赖方向遵循 [COMPILER overview](./overview.md)。

- **模块边界**：
  - 不读取文件系统，不解析 `project.ae.toml`（全部项目拓扑、源码 AST、`[embed]` 原始字节与 `[library]` 活跃键表均由调用方显式注入）；
  - 不原地修改任何输入 `Source`、`SyntaxProgram` 或切片，不重置或销毁借入的 `result_arena`；
  - 不执行 C ABI 聚合体寄存器/栈分类（归属 `ae_ir`），不生成 LLVM IR，不向 `stdout`/`stderr` 打印文本，不维护可变全局业务状态。
- **单次调用模型**：每次 `ae_semantic_analyze` 独立分析一组完整项目（恰好包含 1 个 `is_core == true` 项目与 1 个 `is_entry == true` 项目；单独测试 `core` 时允许同一项目同时满足 `is_core && is_entry`）。
- **前置条件与错误处理**：

| 输入或条件 | 可观察结果 |
| --- | --- |
| `input`、`options` 或 `result_arena` 为 `NULL` | Debug 与 Release 均调用 `abort()` |
| `options` 中枚举非法、`(os, arch, abi)` 不在内置支持目标表中 | 调用 `abort()` |
| `input->projects` 切片无效或为空、缺少唯一 `is_core` 或唯一 `is_entry` 项目、`project_id != 数组下标`、`project_key` 为空或重复、任意 `StringView`/切片无效、`target_project_id` 越界、非入口项目或非测试构建中出现 `is_test_unit == true`、`source`/`ast` 为 `NULL`、同项目内 `embeds`/`libraries`/`dependencies` 存在空键或重复键 | 调用 `abort()` |
| 合法输入中存在任意语言级语义错误或不可达提示 | 正常返回 `SemanticAnalyzeResult`，遵循第 4 节诊断策略 |
| 内存不足（OOM）或尺寸计算溢出 | 按 `common` 契约调用 `abort()` |

---

## 2. 内置目标平台契约表

`SemanticOptions` 仅接收三元组 `{ os, arch, abi }`（与 `ProjectTarget` 1:1 对应），避免调用方手工拼接易矛盾的布局参数。`ae_semantic` 内部按固定目标契约表确定性派生完整布局与原子能力，并在 `SemanticProgram.target` 中向 `ae_ir` 交付：

| 目标三元组 (`os-arch-abi`) | 字节序 | 指针 (size/align) | `i16` | `i32`/`f32` | `i64`/`f64` | `max_type_size` (`isize::MAX`) | `max_align`（目标文件格式上限） | `max_atomic_size`（无锁） |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| `linux-x86-gnu` / `musl` | 小端 | 4 / 4 | 2 | 4 | **4** | `2^31 - 1` | `2^29`（ELF） | 8（1/2/4/8B） |
| `linux-x86_64-gnu` / `musl` | 小端 | 8 / 8 | 2 | 4 | 8 | `2^63 - 1` | `2^29`（ELF） | 8（1/2/4/8B） |
| `linux-aarch64-gnu` / `musl` | 小端 | 8 / 8 | 2 | 4 | 8 | `2^63 - 1` | `2^29`（ELF） | 8（1/2/4/8B） |
| `windows-x86-msvc` / `gnu` | 小端 | 4 / 4 | 2 | 4 | **8** | `2^31 - 1` | `4096`（Windows PE 默认节对齐 `2^12`） | 8（1/2/4/8B） |
| `windows-x86_64-msvc` / `gnu` | 小端 | 8 / 8 | 2 | 4 | 8 | `2^63 - 1` | `4096`（Windows PE 默认节对齐 `2^12`） | 8（1/2/4/8B） |
| `windows-aarch64-msvc` / `gnu` | 小端 | 8 / 8 | 2 | 4 | 8 | `2^63 - 1` | `4096`（Windows PE 默认节对齐 `2^12`） | 8（1/2/4/8B） |
| `macos-x86_64-darwin` | 小端 | 8 / 8 | 2 | 4 | 8 | `2^63 - 1` | `32768`（Mach-O `2^15`） | 8（1/2/4/8B） |
| `macos-aarch64-darwin` | 小端 | 8 / 8 | 2 | 4 | 8 | `2^63 - 1` | `32768`（Mach-O `2^15`） | 8（1/2/4/8B） |

任意类型的最终对齐值（含 `@align(N)`）超过目标 `max_align` 时，报告 `SEMANTIC_ERROR_INVALID_ALIGN_VALUE`，绝不静默降级对齐值。

---

## 3. 公开头文件与完整声明

唯一公开头文件为 `<ae/semantic/semantic.h>`，可独立、重复包含。所有类型、只读常量池、全局量、函数与局部变量之间统一通过 **32 位紧凑表索引 ID** 互指，`SEMANTIC_INVALID_ID`（`UINT32_MAX`）表示缺失或无值。

### 3.1 基础 ID、目标选项与输入模型

```c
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

typedef struct SemanticOptions {
    SemanticTarget target;
    SemanticBuildMode mode;
    SemanticBuildKind kind;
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
```

### 3.2 调用约定、返回形态、链接属性与内建标识

```c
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
    SEMANTIC_INTRINSIC_COUNT_ONES,
    SEMANTIC_INTRINSIC_LEADING_ZEROS,
    SEMANTIC_INTRINSIC_TRAILING_ZEROS,
    SEMANTIC_INTRINSIC_BYTE_SWAP,
    SEMANTIC_INTRINSIC_BIT_REVERSE,
    SEMANTIC_INTRINSIC_MUL_HIGH,
    SEMANTIC_INTRINSIC_FABS,
    SEMANTIC_INTRINSIC_COPYSIGN,
    SEMANTIC_INTRINSIC_SQRT,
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
} SemanticIntrinsicKind;

typedef struct SemanticIntrinsicInfo {
    SemanticIntrinsicKind kind;
    SemanticMemoryOrder success_order; /* Used by ATOMIC_* and *_FENCE */
    SemanticMemoryOrder failure_order; /* Used by ATOMIC_CAS / ATOMIC_CAS_WEAK */
    SemanticTypeId target_type_id;     /* Operand type T for bit-ops / unaligned / volatile / atomic */
} SemanticIntrinsicInfo;
```

### 3.3 类型与布局模型

```c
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
```

### 3.4 只读字节池、编译期常量与全局对象模型

```c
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
```

### 3.5 Typed HIR（表达式、语句、局部量与函数）

```c
typedef enum SemanticBuiltinOp {
    SEMANTIC_BUILTIN_ITOI = 0,
    SEMANTIC_BUILTIN_FTOF,
    SEMANTIC_BUILTIN_ITOF,
    SEMANTIC_BUILTIN_FTOI,
    SEMANTIC_BUILTIN_ITOE,
    SEMANTIC_BUILTIN_ETOI,
    SEMANTIC_BUILTIN_BITCAST,
    SEMANTIC_BUILTIN_OFFSET,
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
            bool is_ref_projection; /* true when base is &[mod] Array$[T, N], false when array value */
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
            uint32_t variant_case_index; /* Used when type is VARIANT */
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
    StringView qualified_name;        /* Deterministic test name (same convention as @function()) */
    bool expect_trap;
    bool has_expect_trap_message;
    StringView expect_trap_message;   /* Unescaped non-empty UTF-8 substring when has_expect_trap_message */
    const Source *source;
    Span span;
} SemanticTestCase;

AE_SLICE_DECLARE(SemanticTestCaseSlice, ae_semantic_test_case_slice, SemanticTestCase);

typedef struct SemanticProgram {
    SemanticTargetLayout target;
    SemanticBuildMode mode;
    SemanticBuildKind kind;
    SemanticCoreTypes core_types;
    uint32_t project_count; /* Number of projects in SemanticInput.projects */
    bool has_entry;
    SemanticFunctionId entry_function_id; /* SEMANTIC_INVALID_ID when !has_entry */
    SemanticTypeSlice types;
    SemanticRodataSlice rodata;
    SemanticGlobalSlice globals;
    SemanticFunctionSlice functions;
    SemanticTestCaseSlice tests; /* Entry-project @test cases when kind == SEMANTIC_BUILD_KIND_TEST; empty otherwise */
} SemanticProgram;
```

### 3.6 诊断码与分析入口

```c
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

SemanticAnalyzeResult ae_semantic_analyze(
    const SemanticInput *input,
    const SemanticOptions *options,
    Arena *result_arena
);

#endif
```

---

## 4. `SemanticAnalyzeResult` 与阶段屏障多诊断策略

| 分析结果 | `program` | `diagnostics` |
| --- | --- | --- |
| 成功（0 条 `ERROR`） | 完整只读的 `SemanticProgram` | `{NULL, 0}`，或包含 1 条及以上 `DIAGNOSTIC_SEVERITY_INFO`（如 `SEMANTIC_INFO_UNREACHABLE_CODE`） |
| 失败（≥1 条 `ERROR`） | `NULL` | 包含当前及前置阶段收集到的全部诊断（至少 1 条 `DIAGNOSTIC_SEVERITY_ERROR`，可含伴随 `INFO`） |

- **阶段屏障 + 阶段内恢复**：同一分析阶段内对互不依赖的项目、声明与函数体继续检查并累积诊断；已报错误的声明或类型标记为内部 `poisoned` 占位以阻断同阶段级联误报。若某前置阶段存在 `ERROR` 导致后续阶段前置不变量无法满足，则在该阶段结束时停止推进并返回失败。
- **诊断字段与确定性排序**：全部诊断均满足 `stage == DIAGNOSTIC_STAGE_SEMANTIC`，源码关联诊断精确指向 `unit->source` 与对应 `Span`；`Diagnostic.message` 可附简明 UTF-8 补充详情（如失败的 `require` 实参、缺失的 `core` 内建名等，均分配在 `result_arena` 上）。最终诊断数组按「阶段序 → 项目输入序 → 单元输入序 → `Span.begin`/`Span.end` 升序 → 错误码升序」稳定排序。
- **内存所有权**：`SemanticProgram` 及全部表、字符串、HIR 节点、只读字节池与非空 `diagnostics` 数组均分配在调用方传入的 `result_arena` 上；内部符号表、未实例化模板、求值缓存等临时结构使用局部 `Arena` 并在返回前释放。

---

## 5. 内部架构与 6 阶段确定性流水线

### 5.1 内部模块划分（`compiler/semantic/src/`）

按职责正交拆分为以下私有实现单元，禁止暴露至公开头文件：

- `target.c`：内置目标契约表（第 2 节）、目标特性掩码与原子宽度支持校验；
- `sema_util.c`：零出度基础设施叶模块（公共切片与内部向量定义、诊断发射、`sema_arena_printf`、字符串/字符转义解码、确定性 `link_name` / `qualified_name` / `@location` 格式化）；
- `scope.c`：项目命名空间树、`core` 公开层级挂载、注解校验、同级唯一性与遮蔽查表（严格零遮蔽，且函数体内局部绑定与路径容器按是否紧跟 `::` 分离）；
- `type_pool.c`：规范化类型驻留表（`TypeId` / `SemaSymType`）、基础类型谓词、引用/数组/函数/泛型解包与结构化同型/权限收窄判定；
- `type_layout.c`：AST 类型解析、按值包含环检测、目标布局计算、`@public` 接口泄露校验、字段/分支查找与 Stage 2 驱动；
- `const_repr.c`：整数与精确十进制浮点字面量解析、只读字节池（`rodata`）去重、O(1) 全零代数常量构造及 `SemaEvalVal -> SemanticConstValue` 降低；
- `builtins.c`：18 项纯编译期查询与构造内建算子（`@zeroed`/`@null`/`@sizeof`/`@alignof`/`@offsetof`/`@is_type`/`@is_scalar`/`@is_ref`/`@target_*`/`@build_mode`/`@line`/`@column`/`@function`/`@location`/`@embed`）的单一权威实现，由 `const_eval.c` 与 `check_expr.c` 共享调用；
- `const_eval.c`：需求驱动常量与可重定位静态初值求值器（按表达式种类拆分为独立静态辅助函数）、三色依赖环检测、局部 `let` 惰性常量链求值与 Stage 3 驱动；
- `core_contract.c`：`core` 受信任声明与核心 `@intrinsic`（含 `Simd`、`Memory`、`Atomic`、`Intrinsics` 等）签名契约校验；
- `ffi.c`：全局 FFI 逻辑符号表、C ABI 递归检查、目标原子宽度校验与 Stage 6 `@entry`/测试收集/链接名分配；
- `generics.c`：泛型定义阶段符号化检查（含依赖常量表达式结构匹配与递归能力约束环检测）、按需单态化实例缓存与实例化深度/数量上限保护；
- `check_expr.c` / `check_stmt.c`：自底向上表达式类型检查（按表达式种类拆分为独立静态辅助函数）、局部 `let` 可选类型单向定型、复合字面量保序降低、存储原语、`set`、`defer`、返回完备性与结构化不可达 `INFO` 分析；
- `semantic.c`：零入度顶层流水线调度入口（输入契约校验、Stage 1–6 阶段屏障编排、诊断确定性排序去重与 `SemanticProgram` 冻结）。

### 5.2 6 阶段执行流水线

1. **Stage 1 — 命名空间、符号收集、`core` 挂载与注解初检**
   - 校验 `core` 无外部依赖；按各单元 `rel_path`（生产源码与测试源码共用同一项目命名空间）构建目录命名空间树；
   - 收集所有顶层声明与同文件类型关联声明，检查 `struct`/`union`/`variant` 成员与关联声明重名、`union`/`variant`/`enum` 禁止无定义体 `;`、`struct`/`union`/`variant` 禁止空 `{}`、`enum` 禁止泛型参数；
   - 按 `core` 公开声明层级挂载至其他项目根命名空间（仅挂载含公开后代的子命名空间）；构建各项目扁平根级名称表（本项目根声明 ∪ 根子目录 ∪ 直接依赖键 ∪ `core` 挂载根名），校验同级重名与子命名空间遮蔽；
   - 校验全部声明注解的名称、实参形态、合法位置、重复与互斥约束，以及 `@intrinsic` 仅限 `core`；
   - 对 `@test` 与 `@expect_trap` / `@expect_trap("...")` 执行声明级注解与签名校验（仅限命名空间级非泛型无参无返回值默认调用约定有体函数，禁止与 `@public` 及 `@entry`/`@import`/`@export`/`@intrinsic` 混用，`@expect_trap` 仅允许附于 `@test` 且带参时须为非空单字符串字面量）；若当前构建为非测试构建或所属项目非入口项目，完成上述声明校验后直接忽略该 `@test` 声明，不登记入命名空间且不检查其函数体。
2. **Stage 2 — `core` 契约校验与非泛型类型骨架 / 布局**
   - 识别并验证 `core` 全部必需受信任声明（13 个基础 `@intrinsic struct`、`Array$[T, N: usize]`、`Simd$[T, N: usize]`、`SimdMask$[T, N: usize]`、`true`/`false`、`trap`、`String`/`View$[T]`/`StatusWith$[E]` 默认布局与字段/分支及各内建函数）；
   - 解析所有非泛型类型定义、字段/分支/枚举底层类型、`@align(N)` 与顶层声明签名；
   - 计算非泛型完整类型布局（检查按值包含环、`variant` 标签越界、`isize::MAX` 溢出与 `target.max_align` 上限），校验 `@public` 接口不泄露 `@internal` 名义类型与字段/关联声明可见性不宽于所属类型。
3. **Stage 3 — 顶层常量求值、静态初值与 FFI 符号表**
   - 按需记忆化求值枚举成员、数组长度、顶层/关联普通 `let`、以及 `@static`/`@const`/`@thread_local` 初值（含三色依赖环检测，允许静态对象与函数相互取址）；
   - 校验单参 `@import("sym")` 与双参 `@import(lib_key, "sym")`（`lib_key` 仅在本项目生效 `libraries` 表查找，不参与普通作用域）；建立跨项目全局 C 逻辑符号表，统一在三平台校验：`@export` 唯一、`__ae_` 保留前缀、同符号声明种类一致（`func` vs `let`）、链接形态一致（`static` vs `dynamic`/`framework`）、禁止动态导入本构建 `@export`、禁止 `dynamic`/`framework` 符号参与编译期求值或任何静态初值；
   - 校验所有显式 `cdecl` / `system` 声明与函数引用类型的 C ABI 合法性（禁直接 `Array$[T, N]`、递归禁 `variant`、递归禁默认调用约定 `&func`）。
4. **Stage 4 — 泛型定义阶段检查（全量模板静态验证）**
   - 对全部泛型类型、泛型函数、泛型关联绑定与泛型关联函数执行不依赖具体实参的定义阶段检查（即使从未实例化也必须通过）；
   - 符号化泛型类型/常量形参：不依赖泛型形参的静态约束与类型组成立即求值比对；含依赖常量表达式（如 `Array$[u8, N + 1u]` 与 `Array$[u8, 1u + N]`）在结构框架相符时放行至实例化阶段；
   - 校验能力约束 `require T::name(...)`（含对已知所属类型关联声明的递归能力约束与环检测）、定义处可见性、以及被必需编译期求值引用的局部 `let` 依赖链（遇运行期形参/局部依赖即报错）。
5. **Stage 5 — 函数体检查、控制流与按需泛型单态化**
   - 检查所有非泛型函数体（按自底向上单遍定型、严格禁止遮蔽外层可见普通名、局部 `let` 惰性常量求值、`set`/`defer` 校验、结构化返回完备性与每块首条不可达语句 `SEMANTIC_INFO_UNREACHABLE_CODE`）；
   - 按需实例化所有被实际引用的泛型类型、泛型关联绑定与泛型函数：规范键 `(DeclId, OwnerArgs, FuncArgs)` 去重，检验泛型类型递归实例化实参一致性、实例化资源上限、全部 `require (条件)`、调用点直接所属项目的 `require T::name(...)` 可见性与环检测、C ABI 与目标无锁原子宽度支持；所有单态化泛型函数与泛型关联全局对象的归属 `project_id` 统一设为入口项目 ID（消除静态归档库之间的逆拓扑依赖与重复定义，并保证跨项目泛型关联 `@static` 对象的单一身份）；
   - 产出完全具体化的函数体 Typed HIR（保留复合字面量源码求值序与全部 `op_span`）。
6. **Stage 6 — 入口判定、测试清单收集、符号命名与 `SemanticProgram` 冻结**
   - 对所有项目与所有构建中的 `@entry` 函数统一校验合法签名（非泛型、无形参、默认调用约定、有函数体、返回为 `NONE` 或 `NEVER`）；仅当 `options->kind == SEMANTIC_BUILD_KIND_NORMAL` 时，在 `is_entry` 项目中额外校验 `@entry` 唯一性并填充 `has_entry` 与 `entry_function_id`，测试构建与非入口项目中的合法 `@entry` 按普通函数处理；
   - 当 `options->kind == SEMANTIC_BUILD_KIND_TEST` 时，按确定性单元与源码位置顺序收集 `is_entry` 项目全部 `@test` 函数为 `SemanticProgram.tests`（保留 `function_id`、`qualified_name`、`expect_trap` 与解码后的 `expect_trap_message`）；非测试构建下 `tests` 为空切片；
   - 为全部具象全局对象与函数生成确定性 `link_name` 与 `qualified_name`，去重构建 `rodata` 池，并将完整 `SemanticProgram` 冻结写入 `result_arena`。

---

## 6. 链接符号名（`link_name`）与限定名（`qualified_name`）约定

- **`link_name`（供 `ae_ir` 直接作为 LLVM 符号名）**：
  - `@export("sym")`、`@import("sym")`、`@import(lib_key, "sym")`：直接使用声明的 C 级逻辑符号名 `"sym"`（无额外前缀修饰，由目标 ABI 在代码生成/链接阶段应用标准符号修饰）；
  - 普通内部对象、函数、`@intrinsic` 函数与单态化实例：统一采用带长度前缀、与全局顺序编号无关的规范结构化修饰规则 `_AE_<len>_<project_key>[_N_<len>_<ns_seg>...][_T_<len>_<owner>]_D_<len>_<decl_name>[_G<n>(_C<usize>_|_Y<canonical_type>)...]`，其中类型实参按完整结构（基础类型、引用权限、数组/SIMD 长度、函数签名、名义类型所属项目/命名空间/泛型实参）递归编码，彻底独立于易漂移的 `TypeId`/`FunctionId` 顺序编号，保证跨模块增量缓存稳定且不与 C 符号或 `__ae_*` 冲突（`@intrinsic` 函数仍由 `ir` 按 `internal alwaysinline` 发射）。
- **`qualified_name`（供 `@function()` 与运行期 `trap` 位置消息使用）**：
  - 严格遵循语义规范：以 `::` 依次连接本项目内命名空间（省略根命名空间）、关联类型名（如有）与函数名，不含项目名、依赖键、泛型形参与泛型实参（例如 `math::Vector::scale`）。

---

## 7. Typed HIR 关键不变量（`ae_ir` 前置保证）

当 `result.program != NULL` 时，下游 `ae_ir` 可无条件依赖以下不变量，无需重复验证：

1. **彻底单态化**：`types`、`globals`、`functions` 中零泛型模板残留；所有纯值顶层/关联 `let` 与 `true`/`false` 均已消解，**`globals` 中每一项均为需要存储分配或外部链接声明的真实对象**。
2. **无 ZST 与完整布局**：除仅作为数据引用目标的合法不完整 `struct` 外，每个完整类型均满足 `1 <= size <= target.max_type_size`、`align` 为 `[1, target.max_align]` 内的 2 的幂且 `size % align == 0`；全部结构体字段偏移与 `variant` 载荷偏移均已精确计算。
3. **表达式全定型与常量折叠**：除返回 `NONE`/`NEVER` 的顶层调用语句（`type_id == SEMANTIC_INVALID_ID`）外，每个 `SemanticExpr` 均拥有有效完整 `type_id`；所有字面量、纯编译期算子（`@sizeof`、`@alignof`、`@offsetof`、`@is_type`、`@is_scalar`、`@is_ref`、`@target_*`、`@build_mode`、`@line`、`@column`、`@function`、`@location`、`@embed`、`@null`、`@zeroed`）均已折叠为 `SEMANTIC_EXPR_CONST`；所有非空只读字节存储均已去重汇入 `rodata`。
4. **`@zeroed` 全零字节信号严格隔离**：`SEMANTIC_CONST_ZERO` 仅表示全对象全字节（含填充与非活动载荷）确定为零；普通按字段构造的零值结构体/变体使用 `SEMANTIC_CONST_COMPOSITE`，不会误用 `SEMANTIC_CONST_ZERO`。
5. **复合字面量求值序与显式权限转换**：`SEMANTIC_EXPR_COMPOSITE.items` 严格保持源码从左到右的求值顺序并已附带目标 `target_index`；所有最外层数据引用权限收窄均以 `SEMANTIC_BUILTIN_REF_NARROW` 显式表达；`SEMANTIC_STMT_SET.lhs` 必为指向完整类型的可写数据引用（`&T` 或 `&writeonly T`）；`FIELD_ACCESS` 与 `INDEX` 通过 `is_ref_projection` 显式区分值提取与引用投影。
6. **控制流未做常量死分支剪枝**：所有 `if`/`while` 分支均保留在 HIR 中（语义阶段不以常量条件裁剪分支），但所有值返回函数均已通过结构化返回完备性校验，所有 `defer` 均已通过无嵌套/无逃逸校验。
7. **FFI 与 `@intrinsic` 结构化就绪**：所有 `cdecl`/`system` 签名已通过 C ABI 类型校验；所有 `@import`/`@export` 已完成跨项目种类/形态一致性校验且准确标记 `IMPORT_STATIC`/`IMPORT_DYNAMIC` 与 `is_entry_project`；`SEMANTIC_CONST_GLOBAL_ADDR` 与 `SEMANTIC_CONST_FUNC_ADDR` 绝不指向 `SEMANTIC_GLOBAL_THREAD_LOCAL` 或 `SEMANTIC_LINKAGE_IMPORT_DYNAMIC` 符号；所有 `@intrinsic` 函数均携带完整 `SemanticIntrinsicInfo`，`ae_ir` 无需字符串解析，且所用原子操作均已确认受当前目标支持。

---

## 8. 黑盒验收用例

所有用例均纯内存执行（经 `SourceManager` + `ae_syntax_parse` 构造 `SemanticInput`），并在 `debug`、`release`、`asan` 预设下全部通过：

| 用例编号 | 覆盖场景与输入 | 预期结果 |
| --- | --- | --- |
| `SEMANTIC-API-01` | 独立与重复包含 `<ae/semantic/semantic.h>`；验证不传递依赖 `ae_project` | C17 编译通过 |
| `SEMANTIC-API-02` | 空指针、非法枚举、不支持的三元组（如 `macos-x86-msvc`）、缺少 `is_core`/`is_entry`、`project_id` 错位、非测试构建传 `is_test_unit = true`、空/重复 `library`/`embed` 键 | Debug 与 Release 均触发 `abort()` |
| `SEMANTIC-NS-01` | 目录命名空间、`core` 仅挂载含公开后代子命名空间、生产与测试源码共享命名空间、`@public`/`@internal` 跨项目边界、非传递类型值允许访问公开字段但禁止直接命名类型 | 合法访问通过；越权访问报 `103`；直接命名未依赖类型报 `102` |
| `SEMANTIC-NS-02` | 同作用域重名、依赖键/根子目录/`core` 挂载名冲突、子命名空间/泛型形参/局部遮蔽非路径容器的外层可见名称、函数体内局部绑定与路径容器（子目录/依赖键）按 `::` 分离、`@public` 签名泄露 `@internal` 类型 | 分别报 `100`、`101`、`104`；局部与路径容器分离共存合法 |
| `SEMANTIC-TYPE-01` | `linux-x86-gnu`（`i64` 4B 对齐）、`windows-x86-msvc`（`i64` 8B 对齐）、`linux-x86_64-gnu` 下 `struct`/`union`/`variant`/`enum`/`Array$[T, N]` 布局；`@align(N)` 合法与超 Windows PE `4096` / Mach-O `32768` 上限 | 布局字段与目标表完全一致；超目标对齐报 `211`；超 `isize::MAX` 报 `212` |
| `SEMANTIC-TYPE-02` | 空 `struct {}`/`union {}`/`variant {}`、无定义体 `union U;`/`variant V: u8;`/`enum E: u32;`、不完整 `struct` 误用与作泛型实参、按值包含环、`variant` 标签溢出 | 分别报 `200`、`201`、`202`、`203`、`204`、`206`（`enum E: u32 {}` 与 `Option$[&Opaque]` 合法） |
| `SEMANTIC-CONST-01` | 顶层/关联常量、枚举前向引用与依赖环、静态对象相互取址、`@thread_local` 地址禁入静态初值、局部 `let` 常量链与短路右侧非法构成、非零 `@bitcast` MMIO 地址与零地址投影禁令 | 合法场景通过且纯值绑定不入 `globals`；环报 `301`；零地址投影报 `302`；非法静初值报 `303` |
| `SEMANTIC-CONST-02` | 精确十进制浮点舍入（次正规数、溢出无穷、非零下溢零）、编译期 `@bitcast` 限标量（`@is_scalar`）且拒绝任意源浮点 NaN（允许整数构造浮点 NaN）、编译期 `union` 仅支持同字段读取与 `@zeroed` 读零（禁跨字段双关）、`@filled` 聚合零元素 O(1) 折叠为 `ZERO` | 精确命中 `402`、`300` 与 `309`，`float_bits` 无损保留确定位模式 |
| `SEMANTIC-CONST-03` | `@target_os`/`@target_arch`/`@target_abi`/`@build_mode`、`@line`/`@column`/`@function`/`@location`（含泛型实例化取书写位置与非字面量报错）、`@embed("key")` 跨项目按定义所属项目查找与 `rodata` 去重 | 合法结果折叠入 `rodata` 与 `SEMANTIC_EXPR_CONST`；缺失键报 `307`；非法参数报 `306` |
| `SEMANTIC-EXPR-01` | 无后缀整数字面量与 `-128i8`/`-(128i8)`、复合字面量乱序字段保留源码求值序、`&T` 权限收窄显式生成 `REF_NARROW`、`set` 校验可写数据引用、`is`/`as`、`debug` 投影标记 `is_ref_projection` | 精确产出预期 Typed HIR，越界字面量报 `402`，写只读引用报 `407`/`408` |
| `SEMANTIC-STMT-01` | 局部 `let` 省略 `: Type`（字面量/表达式/`var`/`var @uninit`/`@filled`/泛型/常量链/显式权限收窄/无返回值报错）、返回完备性、`: never` 函数禁 `return`、循环外 `break`/`continue`、`defer` 禁嵌套与逃逸、`if (false)` 不剪枝且不报不可达、`return` 后首条不可达报 `SEMANTIC_INFO_UNREACHABLE_CODE`（不阻断 `program` 产出）、返回局部地址合法 | 精确匹配预期类型与 `500`–`504`、`550`（`INFO`） |
| `SEMANTIC-GEN-01` | 泛型定义阶段全检（含未实例化错误、局部 `let` 依赖运行期形参报错、`Array$[u8, N+1u]` 与 `Array$[u8, 1u+N]` 定义期放行与实例化精确校验、泛型类型递归实例化同参合法/异参报 `607`、无限递归函数实例化触上限报 `608`） | 精准捕获所有定义期与实例化期错误 |
| `SEMANTIC-GEN-02` | `require (条件)`、`require T::name(...)`（含关联函数自身无泛型形参但属泛型类型、直接调用点所属项目可见性不穿透外层调用方、定义期与实例化期约束环检测） | 合法实例化通过；违规分别报 `603`–`606` |
| `SEMANTIC-FFI-01` | 单参 `@import("sym")`（`IMPORT_STATIC`）、双参 `@import(lib_key, "sym")`（按 `[library]` 精确区分 `IMPORT_STATIC`/`IMPORT_DYNAMIC` 且 `lib_key` 不受普通作用域遮蔽）、`@export` 仅入口项目置 `is_entry_project = true` | 准确生成链接属性；未生效库键报 `701`；动态导入符号入静初值报 `303` |
| `SEMANTIC-FFI-02` | 跨项目重复 `@export`（`704`）、`__ae_` 导出禁止（`700`）、同符号 `func`/`let` 冲突与静/动态形态冲突及动态导入本构建 `@export`（`705`）、C ABI 直接数组/递归 `variant`/递归默认调用约定 `&func`（`703`）、全构建 `@entry` 签名必检与入口项目普通构建唯一性规则 | 三平台统一精准拦截 |
| `SEMANTIC-CORE-01` | 载入仓库全部 `core/src/**/*.ae`（`is_core = true, is_entry = true`）执行完整语义分析；另测非 `core` 使用 `@intrinsic`（`9`）、`core` 声明依赖（`10`）、缺失/签名错配内建（`11`）、超目标原子宽度（`12`） | 全量 `core` 零 `ERROR` 通过，全部内建函数携带精确 `SemanticIntrinsicInfo` |
| `SEMANTIC-TEST-01` | 正常构建与依赖项目中的 `@test` 忽略规则（含依赖测试专用模块且不产生未解析错误）；测试构建收集 `@test`/`@expect_trap`/`@expect_trap("msg")` 确定性元数据；各类非法注解与签名组合（`@public @test`、含参数/返回值/泛型/调用约定、无体、单独 `@expect_trap`、空串参数、重复注解、与 `@entry`/`@export` 互斥） | 合法测试精确产出 `program->tests`；非测试构建与依赖项安全跳过 `@test` 函数体；非法形式精准报 `2`/`3`/`4`/`5`/`13` |
