# COMPILER ir

> 适用规范：[aelang 语言规范](../spec/spec.md)、[COMPILER semantic](./semantic.md)
> 文档性质：LLVM 代码生成模块实现指南与验收契约

`ae_ir`（CMake target：`ae_ir`）以纯内存方式消费 `ae_semantic` 产出的只读、完全单态化 `SemanticProgram`（Typed HIR），通过 **LLVM C API**（LLVM 18+，Opaque Pointers + New Pass Manager）执行目标 C ABI 分类与 IR 降低、模块校验及按构建模式选择的优化管线，并在 `result_arena` 中交付所请求的 LLVM IR 文本（`.ll`）、Bitcode（`.bc`）、目标文件（`.o` / `.obj`）或目标汇编（`.s`）。

## 1. 职责与调用契约

构建为 C17 静态库，公开依赖 `ae_common` 与 `ae_semantic`，私有链接外部依赖 LLVM，**严禁依赖 `ae_syntax` 或 `ae_project`**。公开头文件 `<ae/ir/ir.h>` **严禁** `#include` 任何 `<llvm-c/*.h>`。公共类型与生命周期遵循 [COMPILER common](./common.md)，模块依赖方向遵循 [COMPILER overview](./overview.md)。

- **模块边界**：
  - 无条件信任合法 `SemanticProgram` 的全部 Typed HIR 不变量，不重复执行名称解析、类型检查、常量求值或泛型单态化；
  - 核心代码生成接口 `ae_ir_emit` 不读写磁盘文件、不创建目录、不调用外部归档器或链接器；当 `options->emit_trap_runtime == true` 时通过 LLVM C API 直接内嵌发射目标原生的 `@__ae_trap` 定义（否则仅声明外部 `@__ae_trap` 供链接期解析）；
  - 可选工具桥接接口（`ae_ir_write_archive`、`ae_ir_create_coff_import_lib`、`ae_ir_lld_link`）在 `AE_STATIC_LLVM=ON` 静态构建下直接于进程内执行归档、COFF 导入库生成与 LLD 链接，屏蔽 LLVM/LLD C++ API 细节；`AE_STATIC_LLVM=OFF` 时由 `ae_ir_has_embedded_archive()` / `ae_ir_has_embedded_lld()` 返回 `false` 供 `cli` 优雅回退；
  - 不向 `stdout` / `stderr` 打印文本；除进程级一次性只读 LLVM 目标注册守卫外，不维护可变全局业务状态；
  - 每次 `ae_ir_emit` 调用独立创建并销毁专属的 `LLVMContextRef`、`LLVMModuleRef`、`LLVMTargetMachineRef` 与临时资源，返回前全部释放，产出缓冲均拷贝至调用方传入的 `result_arena`。
- **前置条件与错误处理**：

| 输入或条件 | 可观察结果 |
| --- | --- |
| `program`、`options` 或 `result_arena` 为 `NULL` | Debug 与 Release 均调用 `abort()` |
| `options->emit_flags == 0` 或含未定义位，枚举字段非法，或 `program` 违反核心前置不变量（如 `target.pointer_size` 非 `4`/`8`、`has_entry && entry_function_id >= functions.count`、`emit_project_id != SEMANTIC_INVALID_ID && emit_project_id >= program->project_count`） | 调用 `abort()` |
| 当前 LLVM 构建缺少目标后端、布局校验不匹配、Verifier 失败、优化管线失败或发射失败 | 返回 `result.ok == false`，各输出切片为空，`result.diagnostics` 记录至少一条 `DIAGNOSTIC_STAGE_IR` 错误（`Diagnostic.message` 附 LLVM/后端详情），不泄露任何 LLVM 资源 |
| 内存不足（OOM）或尺寸计算溢出 | 按 `common` 契约调用 `abort()` |

---

## 2. 公开头文件与完整声明

唯一公开头文件为 `<ae/ir/ir.h>`，可独立、重复包含。

```c
#ifndef AE_IR_IR_H
#define AE_IR_IR_H

#include <stdbool.h>
#include <stdint.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/slice.h>
#include <ae/common/string_view.h>
#include <ae/semantic/semantic.h>

AE_SLICE_DECLARE(IrByteSlice, ae_ir_byte_slice, uint8_t);

typedef enum IrEmitFlag {
    IR_EMIT_LLVM_IR  = 1u << 0, /* UTF-8 LLVM IR text (.ll) */
    IR_EMIT_BITCODE  = 1u << 1, /* LLVM Bitcode (.bc) */
    IR_EMIT_OBJECT   = 1u << 2, /* Native object file (.o / .obj) */
    IR_EMIT_ASSEMBLY = 1u << 3, /* Native assembly text (.s) */
} IrEmitFlag;

typedef uint32_t IrEmitFlags;

typedef enum IrArtifactKind {
    IR_ARTIFACT_EXECUTABLE  = 0, /* Entry normal/test executable; @export stays link-unit internal */
    IR_ARTIFACT_STATIC_LIB  = 1, /* Dependency static archive; @export stays link-unit internal */
    IR_ARTIFACT_DYNAMIC_LIB = 2, /* Entry dynamic library; entry project's @export enters export table */
} IrArtifactKind;

typedef enum IrOptLevel {
    IR_OPT_DEFAULT = 0, /* Follows program->mode: DEBUG -> O0, RELEASE -> O2 */
    IR_OPT_O0      = 1,
    IR_OPT_O1      = 2,
    IR_OPT_O2      = 3,
    IR_OPT_O3      = 4,
} IrOptLevel;

typedef enum IrRelocMode {
    IR_RELOC_DEFAULT = 0, /* Platform default (PIC on Linux/macOS/Windows x64/ARM64) */
    IR_RELOC_STATIC  = 1,
    IR_RELOC_PIC     = 2,
} IrRelocMode;

typedef enum IrCodeModel {
    IR_CODE_MODEL_DEFAULT = 0,
    IR_CODE_MODEL_SMALL   = 1,
    IR_CODE_MODEL_MEDIUM  = 2,
    IR_CODE_MODEL_LARGE   = 3,
} IrCodeModel;

typedef struct IrEmitOptions {
    StringView module_name;    /* LLVM module name; defaults to "ae_module" when empty */
    StringView cpu;            /* Target CPU profile: empty/"baseline", "native", or LLVM CPU name */
    IrEmitFlags emit_flags;    /* Bitwise OR of IrEmitFlag, must be non-zero */
    IrArtifactKind artifact;   /* Controls @export dynamic export visibility */
    uint32_t emit_project_id;  /* SEMANTIC_INVALID_ID = whole-program single module; else emit one project */
    IrOptLevel opt_level;
    IrRelocMode reloc_mode;
    IrCodeModel code_model;
    bool verify_module;        /* Whether to run LLVMVerifyModule (recommended true in debug) */
    bool emit_entry_wrapper;   /* When program->has_entry, emit C ABI main() wrapper */
    bool emit_trap_runtime;    /* Emit target-native @__ae_trap definition inside this module */
    bool emit_test_runner;     /* Emit test runtime hooks (__ae_test_*) and test dispatcher main() */
    bool prune_unreachable;    /* Whole-program reachability pruning from @entry/@test/@export roots */
} IrEmitOptions;

typedef enum IrDiagnosticCode {
    IR_ERROR_UNSUPPORTED_TARGET     = 1, /* Target triple unavailable in linked LLVM */
    IR_ERROR_TARGET_MACHINE_FAILED  = 2, /* LLVMCreateTargetMachine failed */
    IR_ERROR_UNKNOWN_INTRINSIC      = 3, /* Unhandled SemanticIntrinsicKind */
    IR_ERROR_LAYOUT_MISMATCH        = 4, /* LLVM DataLayout size/offset differs from SemanticType */
    IR_ERROR_VERIFICATION_FAILED    = 5, /* LLVMVerifyModule reported invalid IR */
    IR_ERROR_PASS_PIPELINE_FAILED   = 6, /* LLVMRunPasses failed */
    IR_ERROR_OBJECT_EMIT_FAILED     = 7, /* Object/assembly emission failed */
    IR_ERROR_UNSUPPORTED_CONSTRUCT  = 8, /* Unexpected or unsupported HIR node */
} IrDiagnosticCode;

typedef struct IrOutput {
    StringView target_triple; /* Effective LLVM target triple */
    StringView data_layout;   /* Effective LLVM DataLayout string */
    StringView llvm_ir;       /* Populated when IR_EMIT_LLVM_IR set */
    IrByteSlice bitcode;      /* Populated when IR_EMIT_BITCODE set */
    IrByteSlice object;       /* Populated when IR_EMIT_OBJECT set */
    StringView assembly;      /* Populated when IR_EMIT_ASSEMBLY set */
} IrOutput;

typedef struct IrEmitResult {
    bool ok;
    IrOutput output;
    DiagnosticSlice diagnostics; /* On failure, Diagnostic.message holds LLVM/backend detail */
} IrEmitResult;

IrEmitResult ae_ir_emit(
    const SemanticProgram *program,
    const IrEmitOptions *options,
    Arena *result_arena
);

/* Reusable split-module emission session sharing LLVMTargetMachine, LLVMContext,
 * whole-program reachability, lowered LLVM types, and C ABI signatures across projects. */
typedef struct IrEmitSession IrEmitSession;

typedef struct IrSessionOptions {
    StringView cpu;
    IrOptLevel opt_level;
    IrRelocMode reloc_mode;
    IrCodeModel code_model;
    bool prune_unreachable;
    bool emit_entry_wrapper_any;
    bool emit_test_runner_any;
} IrSessionOptions;

IrEmitSession *ae_ir_session_create(
    const SemanticProgram *program,
    const IrSessionOptions *options,
    Arena *err_arena,
    DiagnosticSlice *out_diagnostics
);
const bool *ae_ir_session_fn_reachable(const IrEmitSession *session);
const bool *ae_ir_session_global_reachable(const IrEmitSession *session);
IrEmitResult ae_ir_session_emit(
    IrEmitSession *session,
    const IrEmitOptions *options,
    Arena *result_arena
);
void ae_ir_session_destroy(IrEmitSession *session);

bool ae_ir_validate_cpu(
    SemanticTarget target,
    StringView cpu,
    char *err_buf,
    size_t err_cap
);
bool ae_ir_query_target_feature_mask(
    SemanticTarget target,
    StringView cpu,
    uint64_t *out_mask,
    char *err_buf,
    size_t err_cap
);

/* ========================================================================= */
/* In-process archive, COFF import library, and LLD linker bridge            */
/* ========================================================================= */
typedef enum IrArchiveKind {
    IR_ARCHIVE_GNU    = 0, /* Linux / Windows-GNU (.a) */
    IR_ARCHIVE_COFF   = 1, /* Windows-MSVC (.lib) */
    IR_ARCHIVE_DARWIN = 2, /* macOS (.a) */
} IrArchiveKind;

typedef enum IrLldFlavor {
    IR_LLD_ELF    = 0, /* ld.lld (Linux ELF) */
    IR_LLD_COFF   = 1, /* lld-link (Windows COFF/MSVC) */
    IR_LLD_MINGW  = 2, /* ld.lld -m <i386pep|i386pe|arm64pe> (Windows GNU/MinGW) */
    IR_LLD_MACHO  = 3, /* ld64.lld (macOS Mach-O) */
} IrLldFlavor;

typedef enum IrCoffMachine {
    IR_COFF_MACHINE_AMD64 = 0,
    IR_COFF_MACHINE_I386  = 1,
    IR_COFF_MACHINE_ARM64 = 2,
} IrCoffMachine;

bool ae_ir_has_embedded_archive(void);
bool ae_ir_has_embedded_lld(void);

bool ae_ir_write_archive(
    IrArchiveKind kind,
    const char *out_path,
    const char *const *obj_paths,
    size_t obj_count,
    char *err_buf,
    size_t err_cap
);

bool ae_ir_create_coff_import_lib(
    IrCoffMachine machine,
    bool is_mingw,
    const char *def_path,
    const char *out_lib_path,
    char *err_buf,
    size_t err_cap
);

bool ae_ir_lld_link(
    IrLldFlavor flavor,
    const char *const *argv,
    size_t argc,
    Arena *arena,
    char **out_output,
    size_t *out_output_len
);

#endif
```

---

## 3. LLVM 集成、目标三元组与单/多模块发射

### 3.1 LLVM 基线与构建集成

- **版本基线**：LLVM **18+**（Opaque Pointers 为唯一指针模型，`llvm-c/Transforms/PassBuilder.h` 可用）。
- **私有链接与警告隔离**：由 `compiler/ir/CMakeLists.txt` 通过 `find_package(LLVM CONFIG REQUIRED)` 定位外部 LLVM；受 `-DAE_STATIC_LLVM=ON/OFF` 控制：`OFF` 时 Windows 优先私有链接 `LLVM-C`、Linux/macOS 优先私有链接共享库 `LLVM` 并编译纯 C 桩 `ir_tools_stub.c`；`ON`（或目标前缀仅含静态库）时优先查找 `LLVM_DIR` / `AE_LLVM_STATIC_DIR` / `compiler/.deps/llvm-*-static/<os>-<arch>`，私有静态链接最小 LLVM 组件集（`Core`、`Support`、`Target`、`TargetParser`、`Passes`、`Analysis`、`BitWriter`、`Object`、`DlltoolDriver`、`X86`、`AArch64`），并在同前缀通过 `find_package(LLD CONFIG QUIET)` 静态链接 `lldCOFF`、`lldELF`、`lldMinGW`、`lldMachO`、`lldCommon` 及极薄无 RTTI/异常桥接 `ir_tools_llvm.cpp`（暴露 `AE_HAS_EMBEDDED_ARCHIVE` / `AE_HAS_EMBEDDED_LLD`），同时启用链接期死代码裁剪（`/OPT:REF,ICF` / `--gc-sections` / `-dead_strip`）；LLVM/LLD 头文件以 `SYSTEM PRIVATE` 引入。
- **一次性目标初始化**：内部通过一次性守卫（Windows `InitOnceExecuteOnce` / POSIX `pthread_once`）按编译期可用目标执行 `LLVMInitialize*Target*`。

### 3.2 `SemanticTarget` → LLVM Triple 与基线 CPU 映射

全部 14 个受支持目标三元组与 [COMPILER semantic](./semantic.md) 第 2 节严格一一对应：

| `os` | `arch` | `abi` | LLVM Target Triple | 基线 CPU / 特性要点 |
| --- | --- | --- | --- | --- |
| `LINUX` | `X86` | `GNU` / `MUSL` | `i686-unknown-linux-gnu` / `i686-unknown-linux-musl` | `i686` + `+cx8,+sse2`（1/2/4/8B 无锁原子 + 严格 IEEE 754 `f32`/`f64` 避免 x87 80-bit 中间精度） |
| `LINUX` | `X86_64` | `GNU` / `MUSL` | `x86_64-unknown-linux-gnu` / `x86_64-unknown-linux-musl` | `x86-64` |
| `LINUX` | `AARCH64` | `GNU` / `MUSL` | `aarch64-unknown-linux-gnu` / `aarch64-unknown-linux-musl` | `generic` |
| `WINDOWS` | `X86` | `MSVC` / `GNU` | `i686-pc-windows-msvc` / `i686-w64-windows-gnu` | `i686` + `+cx8,+sse2` |
| `WINDOWS` | `X86_64` | `MSVC` / `GNU` | `x86_64-pc-windows-msvc` / `x86_64-w64-windows-gnu` | `x86-64` |
| `WINDOWS` | `AARCH64` | `MSVC` / `GNU` | `aarch64-pc-windows-msvc` / `aarch64-w64-windows-gnu` | `generic` |
| `MACOS` | `X86_64` | `DARWIN` | `x86_64-apple-darwin` | `core2` |
| `MACOS` | `AARCH64` | `DARWIN` | `arm64-apple-darwin` | `apple-m1` / `generic` |

创建 `LLVMTargetMachineRef` 后立即调用 `LLVMSetTarget` 与 `LLVMSetModuleDataLayout`，并在全部浮点运算与代码生成选项中**关闭浮点收缩（禁止隐式 FMA）与所有 fast-math 标志**，严格遵守语义规范的 IEEE 754 逐操作舍入要求。

### 3.3 整程序模式与分项目发射模式（`emit_project_id`）

- **`emit_project_id == SEMANTIC_INVALID_ID`（整程序单模块模式）**：将整个 `SemanticProgram` 发射到单个 `LLVMModuleRef`（适用于单元测试与单模块构建），内部非导出符号使用 `LLVMInternalLinkage`。
- **`emit_project_id != SEMANTIC_INVALID_ID`（分项目归档模式，供 `cli` 为 `dep/` 生成按项目隔离的静态库）**：
  - 仅对归属 `emit_project_id` 的全局对象与非内建函数生成定义（按 [COMPILER semantic](./semantic.md) 约定，全部单态化泛型实例统一归属入口项目，避免依赖静态归档库之间产生逆拓扑依赖并保证泛型关联 `@static` 对象的单一身份）；跨项目引用的其他项目内部符号与 `@export` 符号仅生成外部声明（`LLVMExternalLinkage` + `LLVMHiddenVisibility`）；
  - 本项目定义且可能被跨项目引用的内部 aelang 符号发射为 `LLVMExternalLinkage` + `LLVMHiddenVisibility`（Windows 下无 `dllexport`）；各模块仅按需为本模块实际引用的 `rodata` 条目发射 `LLVMPrivateLinkage` + `unnamed_addr` + `constant` 常量数组（无跨模块 `rodata` 符号依赖）；
  - `emit_entry_wrapper` 仅当 `emit_project_id` 对应入口项目（或整程序模式）且 `program->has_entry` 时生效。

---

## 4. 类型与数据布局降低

`ae_ir` 维护按 `SemanticTypeId` 索引的 `LLVMTypeRef` 缓存表。所有完整类型的 LLVM 内存布局必须与 `SemanticType.size`、`SemanticType.align` 及字段偏移完全一致。

| `SemanticTypeKind` | LLVM IR 存储类型 | 说明 |
| --- | --- | --- |
| `BOOL` | `i8`（存储/参数/聚合字段），条件分支临时转 `i1` | 严格 1 字节，`0x00`/`0x01`；与 C `_Bool` 布局一致 |
| `I8` / `U8` .. `I64` / `U64` | `i8` .. `i64` | 符号性由指令区分 |
| `ISIZE` / `USIZE` | `i32`（`pointer_size == 4`）或 `i64`（`pointer_size == 8`） | 严格跟随 `program->target.pointer_size` |
| `F32` / `F64` | `float` / `double` | IEEE 754 binary32 / binary64 |
| `ENUM` | `enum_info.underlying_type_id` 对应整数类型 | 与底层整数同布局 |
| `ARRAY` | `[length x T]` | `LLVMArrayType2` |
| `REFERENCE` | `ptr`（addrspace 0） | Opaque Pointer，权限已在语义层验证 |
| `FUNCTION` | 作为值/字段/参数时为 `ptr`；直接/间接调用签名由第 5 节 ABI 分类层生成独立 `LLVMFunctionType` | 绝不把 `LLVMFunctionType` 当值类型 |
| `STRUCT`（不完整） | `%struct.<id> = type opaque` | 仅通过 `ptr` 出现 |
| `STRUCT`（完整） | 命名自然对齐结构体（`Packed = false`），字段对齐失配时回退紧缩结构体（`Packed = true`） | 优先尝试自然对齐布局（若 `@align(N)` 增大整体尺寸则在末尾追加 `[pad x i8]`）；当字段含 `union`/`variant`/`@align(N)` 结构体导致 LLVM 类型的自然对齐小于 `SemanticType.align` 时，一次性回退为带显式内部与尾部 `[pad x i8]` 填充的 `Packed = true` 命名结构体；所有完整 `struct` 构造完成后逐项校验 `LLVMABISizeOfType == type.size` 且每个字段 `LLVMOffsetOfElement == field.offset`，不符时报 `IR_ERROR_LAYOUT_MISMATCH` |
| `UNION` | `{ [size x i8] }`（`Packed = true`） | 全部 `alloca`/`global`/`load`/`store` 显式设置 `LLVMSetAlignment(..., type.align)`；按字段类型直接从基址 `ptr` 读写 |
| `VARIANT` | packed 结构体 `{ tag_ty, [pad x i8]?, [payload_and_tail x i8]? }` | 偏移 0 为 `tag_ty`，载荷区位于 `payload_offset`，总大小精确等于 `type.size`；全部访存显式施加 `type.align` |

---

## 5. C ABI 聚合分类层（`src/ir_abi.c`）

LLVM IR 不自动实现 C ABI 的结构体/联合体传参分类。`ae_ir` 在独立纯函数子模块 `ir_abi.c` 中实现 `ae_ir_abi_classify(target, types, func_type) -> IrAbiFnSig`，统一服务于：

- 所有 `SEMANTIC_CALL_CONV_CDECL` 与 `SEMANTIC_CALL_CONV_SYSTEM` 函数定义、外部声明及间接函数引用调用；
- 默认内部调用约定（`SEMANTIC_CALL_CONV_DEFAULT`）不进入 C ABI 分类，统一使用 LLVM `ccc`（或按需直接间接传大聚合体，调用方与被调方约定一致即可）。

### 5.1 统一分类输出模型（内部）

每个参数和返回值被分类为 4 种传递形态之一：

| `IrAbiArgKind` | 含义 | LLVM IR 形态与调用点/入口桥接 |
| --- | --- | --- |
| `ABI_ARG_DIRECT` | 直接值传递/返回（标量、指针或打包后的整型/浮点/向量类型 `coerced_ty`） | 若 `coerced_ty != orig_ty`，调用点经对齐临时 `alloca` `store orig_ty` → `load coerced_ty`（或位拼装）；入口反向 `store coerced_ty` → `alloca orig_ty` |
| `ABI_ARG_BYVAL` | 栈上按值传递（SysV AMD64 大结构体或寄存器不足、x86-32 全部聚合参数） | 参数签名发射 `ptr byval(%T) align A`；调用点拷贝至临时 `alloca` 传入指针 |
| `ABI_ARG_INDIRECT` | 调用方拷贝 + 隐藏指针参数（Win64 非 1/2/4/8B 聚合、AArch64 `>16B` 非 HFA 聚合） | 参数签名发射普通 `ptr`（**不加 `byval`**）；调用方在自身栈帧 `alloca` 拷贝后传入指针 |
| `ABI_ARG_SRET` | 隐藏第 0 返回槽指针（大结构体或平台规定走内存返回） | 返回类型改为 `void`，首位插入 `ptr sret(%T) align A`；调用点分配结果 `alloca` 作为第 0 实参传入 |

### 5.2 四套目标 C ABI 分类规则

得益于 aelang 无 ZST、无 `@packed`、无 `long double`/x87、无 `_Complex`/SIMD/位域/可变参数、且 `variant` 已被语义层禁止按值跨 C ABI，4 套 ABI 的分类完全收敛。标量扩展属性规则：`bool` 统一发射 `i8 zeroext`；在 SysV AMD64、macOS Darwin64 与 32 位 x86 目标上，`i8`/`i16`（及对应底层 `enum`）发射 `signext`、`u8`/`u16`（及对应底层 `enum`）发射 `zeroext`（Windows x64 与 Linux/Windows AArch64 对窄整数省略该属性）。

1. **Windows x64（`windows-x86_64-msvc` / `gnu`）**
   - 调用约定：`LLVMCCallConv`；
   - 聚合体参数与返回值：`size ∈ {1, 2, 4, 8}` → `ABI_ARG_DIRECT`（`i8`/`i16`/`i32`/`i64`）；其他任意大小（3/5/6/7 或 `>8`）→ 参数为 `ABI_ARG_INDIRECT`，返回值为 `ABI_ARG_SRET`；
   - 标量/指针：`ABI_ARG_DIRECT`。
2. **32 位 x86（`linux-x86-*`、`windows-x86-*`）**
   - 调用约定：`windows-x86-*` 下 `SEMANTIC_CALL_CONV_SYSTEM` 映射为 `LLVMX86StdcallCallConv`（LLVM 自动处理 `_name@N` 修饰与被调清栈），其余均映射为 `LLVMCCallConv`；
   - 聚合体参数：默认全部 `ABI_ARG_BYVAL`（`align 4`）；特例：`windows-x86-msvc` 下直接或嵌套携带显式过对齐（最终对齐 `> 4` 且大于自然字段对齐）的聚合体参数走 `ABI_ARG_INDIRECT`（非 `byval` 隐藏 `ptr`）；
   - 聚合体返回值：Linux 全部 `ABI_ARG_SRET`；Windows 在 `size ∈ {1, 2, 4, 8}` 时 `ABI_ARG_DIRECT`（`i8`/`i16`/`i32`/`i64`），其余 `ABI_ARG_SRET`。
3. **AArch64（`linux-aarch64-*`、`macos-aarch64-darwin`、`windows-aarch64-*`）**
   - 调用约定：`LLVMCCallConv`；
   - 第一步判定同质浮点聚合（HFA）：递归展开 `struct`/`union`/数组字段，若所有底层标量同为 `f32` 或同为 `f64`、元素数 `k ∈ [1, 4]` 且无填充（`union` 要求各分支同为该浮点 HFA 且大小等于最大分支）→ `ABI_ARG_DIRECT`（`[k x float]` 或 `[k x double]`），其中 `linux-aarch64-*` 的 HFA 形参附加 `alignstack(8)`（macOS Darwin 与 Windows ARM64 不加）；
   - 第二步非 HFA 聚合体：
     - `size <= 16` → `ABI_ARG_DIRECT`：`align >= 16` 且 `size == 16` 映射为 `i128`（保证偶数寄存器与 16B 栈对齐）；其余 `size <= 8` 在三套 AArch64 OS 上**形参统一映射为 `i64`**（保证 8B 寄存器与 8B 栈槽，防止 Darwin64 按窄标量紧缩），**返回值按实际字节宽映射为整数 `i8`..`i64`**（如 3B 映射 `i24`）；`9..16` 字节映射为 `[2 x i64]`；
     - `size > 16` → 参数 `ABI_ARG_INDIRECT`，返回值 `ABI_ARG_SRET`（LLVM 自动经 `x8` 传递）。
4. **System V AMD64（`linux-x86_64-*`、`macos-x86_64-darwin`）**
   - 调用约定：`LLVMCCallConv`；
   - `size > 16` → 参数 `ABI_ARG_BYVAL`，返回值 `ABI_ARG_SRET`；
   - `size <= 16` → 按 1–2 个 8 字节段（eightbyte）递归分类所有字段（含 `union` 全部字段），采用 4 态合并格 `NO_CLASS < SSE < INTEGER < MEMORY`（整数/枚举/指针/布尔 → `INTEGER`，`f32`/`f64` → `SSE`）：
     - `INTEGER` 段按该段实际覆盖字节数映射为 `i8`..`i64`；
     - `SSE` 段按实际内容映射为 `float`（4B）、`double`（单 `f64`）或 `<2 x float>`（两 `f32`）；
     - 含 2 个 eightbyte（`9..16B`）时统一组合为 2 元素结构体 `{ eb0_ty, eb1_ty }` 作为 `ABI_ARG_DIRECT` 的 `coerced_ty`；
     - 跟踪剩余可用 `free_int_regs`（初始 6，若存在 `sret` 减 1）与 `free_sse_regs`（初始 8）；若某个聚合参数所需 GPR 或 XMM 数量超出剩余寄存器数，则该参数整体回退为 `ABI_ARG_BYVAL` 且不消耗寄存器计数。

---

## 6. 符号链接属性、动态库可见性、只读池与全局对象

### 6.1 `SemanticLinkage` 与目标平台可见性矩阵

严格实现 [aelang 语言规范](../spec/spec.md) 的三平台动态链接与 `@export` 隔离边界：

| `SemanticLinkage` | 场景 | LLVM Linkage | LLVM Visibility（Linux/macOS） | Windows DLL StorageClass |
| --- | --- | --- | --- | --- |
| `INTERNAL` | 整程序模式 | `LLVMInternalLinkage` | `LLVMDefaultVisibility`（内部不可见） | `LLVMDefaultStorageClass` |
| `INTERNAL` | 分项目模式（本模块定义/跨项目声明） | `LLVMExternalLinkage` | `LLVMHiddenVisibility` | `LLVMDefaultStorageClass` |
| `EXPORT` | `artifact == DYNAMIC_LIB && is_entry_project` | `LLVMExternalLinkage` | **`LLVMDefaultVisibility`**（进入动态导出表） | **`LLVMDLLExportStorageClass`**（写入导出表与导入库） |
| `EXPORT` | 可执行文件 / 静态库 / 非入口项目 | `LLVMExternalLinkage` | **`LLVMHiddenVisibility`**（仅本链接单元内可解析） | `LLVMDefaultStorageClass`（不导出） |
| `IMPORT_STATIC` | 外部静态库或本链接单元 `@export` | `LLVMExternalLinkage`（仅声明） | `LLVMDefaultVisibility` | `LLVMDefaultStorageClass` |
| `IMPORT_DYNAMIC` | 外部动态库 / macOS 框架 | `LLVMExternalLinkage`（仅声明） | `LLVMDefaultVisibility` | **`LLVMDLLImportStorageClass`**（函数与数据对象均启用） |
| `INTRINSIC` | `core` 内建函数 | `LLVMInternalLinkage` + `alwaysinline` | 内部不可见 | `LLVMDefaultStorageClass` |

### 6.2 `SemanticProgram.rodata` 与全局对象

- **只读字节池 `rodata`**：在降低全局量与函数前，将 `program->rodata` 逐项发射为 `LLVMPrivateLinkage` + `LLVMSetGlobalConstant(g, true)` + `LLVMSetUnnamedAddress(g, LLVMGlobalUnnamedAddr)` 的 `[N x i8]` 常量全局数组（对齐 1 字节），建立 `rodata_id -> LLVMValueRef` 查表。
- **全局对象 `globals`**（已由语义层剔除纯值常量，100% 对应真实对象或外部声明）：
  - `SEMANTIC_GLOBAL_STATIC_CONST`（`@const`）：`LLVMAddGlobal`，`LLVMSetGlobalConstant(g, true)`，显式设 `storage_type.align`，写入静态常量初始化器；
  - `SEMANTIC_GLOBAL_STATIC_MUT`（`@static`）：`LLVMAddGlobal`，`LLVMSetGlobalConstant(g, false)`，显式设 `storage_type.align`，写入静态常量初始化器；
  - `SEMANTIC_GLOBAL_THREAD_LOCAL`（`@thread_local`）：`LLVMAddGlobal`，`LLVMSetThreadLocal(g, true)`，显式设 `storage_type.align`，写入静态模板初始化器；
  - `SEMANTIC_GLOBAL_EXTERNAL`（`@import let`）：仅声明 `LLVMAddGlobal`，**严禁设置 `LLVMSetGlobalConstant(g, true)`**（避免误优化外部可变 C 对象），无初始化器，按 `IMPORT_STATIC`/`IMPORT_DYNAMIC` 应用表 6.1 的链接属性。
- **零隐式全局构造函数**：严禁向 `.init_array` 或 `.CRT$XCU` 写入任何条目；所有全局初始化器均为纯静态常量或链接期可重定位常量。

### 6.3 `SemanticConstValue` 降低规则

| `SemanticConstKind` | LLVM 常量降低 |
| --- | --- |
| `ZERO` | `LLVMConstNull(llvm_ty)`（精确保证全对象含填充与非活动载荷全字节为零） |
| `BOOL` | `LLVMConstInt(i8, bool_val ? 1 : 0, false)` |
| `INT` | `LLVMConstInt(int_ty, int_bits, false)` |
| `FLOAT` | 先构造 `LLVMConstInt(i32/i64, float_bits, false)` 再 `LLVMConstBitCast` 至 `float`/`double`（100% 无损保留 NaN 载荷位与符号位） |
| `NULL_REF` | `LLVMConstPointerNull(ptr)` |
| `NUMERIC_ADDR` | `LLVMConstIntToPtr(LLVMConstInt(usize_ty, addr_bits, false), ptr)` |
| `RODATA_PTR` | `byte_offset == 0` 直接取 `rodata_globals[id]`；否则常量 `GEP i8, ptr @rodata, usize byte_offset` |
| `GLOBAL_ADDR` | `byte_offset == 0` 直接取 `globals[id]`；否则常量 `GEP i8, ptr @g, usize byte_offset` |
| `FUNC_ADDR` | 直接取 `functions[id]`（`@intrinsic` 取其 `internal` 函数地址） |
| `COMPOSITE` | `struct` → `LLVMConstNamedStruct`（尾填充为 `zeroinitializer`）；`array` → `LLVMConstArray2`；`variant` → `{ tag, [pad], payload, [tail_pad] }`；`union` → 匿名 packed 结构体 `{ active_field_const, [tail_pad x i8] }`（支持含可重定位地址的 `union` 静态初值） |

---

## 7. 表达式、语句、控制流与运行期 `trap` 降低

### 7.1 局部存储、复合字面量与 `@zeroed` / `@uninit` / `@filled` 保证

- 普通不可变 `let` 与形参直接保存 SSA `LLVMValueRef`（不分配多余 `alloca`）；仅 `local.is_stack_storage == true`（`let x = var init;`）在函数 `entry` 块头部按 `storage_type.align` 发射 `alloca` 并将地址存入 `local_vals[id]`。
- **直接 `@zeroed(T)` 全字节清零保证**：当 `SEMANTIC_STMT_LOCAL_INIT`（`is_stack_storage == true`）、`SEMANTIC_STMT_SET`、`@bitcast` 源操作数、`union` 复合字面量字段值、或 C ABI `sret`/`byval`/`indirect`/`coerced` 传参与返回直接接收 `SEMANTIC_EXPR_CONST` 且 `const_val.kind == SEMANTIC_CONST_ZERO` 时，统一通过 `LLVMBuildMemSet(builder, dst_ptr, i8 0, usize type.size, type.align)`（或打包后的全零标量常量）保证填充字节与非活动载荷字节全部清零。
- **`@uninit(T)`（`SEMANTIC_EXPR_UNINIT`）零冗余写入保证**：直接初始化局部 `var` 槽位或 `lower_expr_into` 就地构造复合字面量成员（如结构体大数组字段）时跳过写入指令；作为一般 SSA 值降低为 `LLVMGetPoison(ty)`；作为大聚合临时值仅发射 `alloca` + `lifetime.start`。
- **`@filled(Array$[T, N], elem)`（`SEMANTIC_EXPR_ARRAY_FILL`）单次求值与就地填充**：`elem` 严格仅求值一次；目标写入槽位时，对 `@uninit` 跳过、对 `@zeroed` 发 `memset 0`、对 1 字节 `i8` 元素发单次 `llvm.memset`、其余 `N <= 8` 展开写入、`N > 8` 发射计数循环就地写入，避免大数组临时拷贝。
- **复合字面量严格源码求值序**：遍历 `SEMANTIC_EXPR_COMPOSITE.items` 按下标 `0..count-1` 依次求值保存至临时数组，全部求值完成后再按 `item.target_index` 写入目标聚合值/临时 `alloca`（禁止按字段声明顺序重排求值）。
- **`SEMANTIC_STMT_SET`**：先求值 `lhs`（得目标 `ptr`），再求值 `rhs`，在 `DEBUG` 模式下检查 `lhs != null`（失败以 `set_stmt.op_span` 触发 `trap`），最后按目标类型对齐执行 `store`（或上述 `memset 0`）。

### 7.2 运算符与 9 个 `SemanticBuiltinOp` 精确降低

严格对齐 [aelang 语言规范](../spec/spec.md)：

| 运算 / 内建 | 精确 LLVM IR 降低 |
| --- | --- |
| 整数 `+`、`-`、`*`、一元 `-` | `add` / `sub` / `mul` / `sub 0, x`（**严禁** `nsw`/`nuw`） |
| 无符号 `/`、`%` | 检查 `rhs == 0` → `trap("division by zero", op_span)`；否则 `udiv`/`urem` |
| 有符号 `/`、`%` | 检查 `rhs == 0` → `trap("division by zero", op_span)`；再检查 `lhs == INT_MIN && rhs == -1` → **`trap("integer division overflow", op_span)`**（`debug` 与 `release` 均必检）；否则 `sdiv`/`srem` |
| 整数 `<<`、`>>` | 设左操作数位宽 $W \in \{8, 16, 32, 64\}$：无分支计算 `masked = trunc(and(rhs, W - 1))` 至左操作数宽度，再执行 `shl` / `lshr` / `ashr`（不带 `nsw`/`nuw`/`exact`） |
| 整数与枚举 `&`、`\|`、`^`、`~` | `and` / `or` / `xor` / `xor(x, -1)` |
| 浮点 `+`、`-`、`*`、`/`、一元 `-` | `fadd` / `fsub` / `fmul` / `fdiv` / `fneg`（严格 IEEE 754，零 fast-math 标志，禁止 FMA 收缩） |
| 比较运算 | 整数/枚举：`icmp`；引用：`icmp eq/ne ptr`；浮点：`fcmp oeq/une/olt/ole/ogt/oge`（仅 `!=` 在 NaN 时为 `true`）；结果 `zext i1 to i8` |
| 逻辑 `&&`、`\|\|`、`!` | 短路控制流基本块 + `phi i8`；`!` 为 `icmp eq i8 %x, 0` 后 `zext i1 to i8` |
| 解引用 `*r` | `DEBUG` 检查 `r != null`（`op_span`）；按目标对齐执行 `load` |
| 字段访问 `e.field` | `is_ref_projection == true`：`DEBUG` 先检基址 `base != null`（`op_span`），再对 `struct` 发非 `inbounds` `GEP`（`union` 直接透传 `ptr`）；`false`：`struct` 用 `extractvalue`，`union` 经临时对齐栈槽 `load` |
| 数组下标 `e[i]` | 先求值 `e`，再求值 `i`；`is_ref_projection == true` 时在 `DEBUG` 模式**先检查 `base != null`**（`op_span`），随后在 `DEBUG` 与 `RELEASE` 下均检查无符号 `i >= len` → `trap("index out of bounds", op_span)`；最后发射非 `inbounds` `GEP`（投影返回 `ptr`，值提取经临时栈槽 `load`） |
| 函数调用 `f(args...)` | 先求值 `callee`，再按从左到右顺序依次求值全部实参；`DEBUG` 模式下在调用前检查 `callee != null`（以 `call.op_span` 触发 `trap("null function call", op_span)`）；随后按第 5 节 ABI 签名发射调用（若被调方返回形态为 `NEVER` 且非直接调用 `core::trap`，调用后紧接意外返回 `trap` + `unreachable`） |
| `variant is` | 加载 tag 与 `tag_value` 做 `icmp eq` 并 `zext i1 to i8` |
| `match` | 值主体提取/加载 tag 后发射 `switch`；引用主体（`&V`/`&readonly V`）在 `DEBUG` 先检基址非空，仅加载偏移 `0` 的 tag 并 `switch`，命中绑定臂时直接用 `inbounds GEP` 投影 `payload_offset` |
| `ITOI` / `FTOF` / `ITOF` / `FTOI` | `trunc`/`sext`/`zext`；`fpext`/`fptrunc`；`sitofp`/`uitofp`；`llvm.fptosi.sat` / `llvm.fptoui.sat`（饱和转换） |
| `ITOE` / `ETOI` / `REF_NARROW` | 零成本透传 |
| `BITCAST` | 同宽标量/指针直接 `bitcast`/`ptrtoint`/`inttoptr`；涉及聚合经对齐临时 `alloca`（对齐取源/目标较大值）`store` + `load` |
| `OFFSET`（`@offset(p, n)`） | 非 `inbounds` `GEP T, ptr %p, usize/isize %n`（不检空、不检界） |

### 7.3 `defer`、`: never` 保护与运行期 `trap` 消息格式

- **静态 `defer` 栈展开**：因无 `goto` 且分支/循环强制块语句，每个退出点（正常块尾、`return`、`break`、`continue`）的活跃 `defer` 列表 100% 静态确定。`return expr` 先求值并保存返回值，再由内向外逐层逆序展开全部活跃 `defer` 后发射 `ret`；`break`/`continue` 逆序展开至最内层循环体块（含循环体自身）后跳转。
- **`: never` 双重保护（`debug` 与 `release` 均生效）**：
  - 函数体自身若为 `SEMANTIC_RETURN_NEVER` 且末尾基本块无终结指令，**不执行最外层 `defer`**，直接调用 `trap("never function fell through", fn.body_end_span)` + `unreachable`；
  - 每次调用返回形态为 `SEMANTIC_RETURN_NEVER` 的函数或函数引用（无论外部 `@import` 还是间接调用；仅直接调用 `core::trap` 例外），调用指令**不依赖盲目 `unreachable`**，紧随调用后发射 `trap("never function returned", call.op_span)` + `unreachable`。
- **统一 `trap` 机制（`debug` 与 `release` 行为一致）**：
  - 全部托管操作系统目标（Linux / Windows / macOS）在 **`debug` 与 `release` 模式下均调用** `@__ae_trap(ptr %msg_ptr, usize %msg_len) noreturn cold` 并紧接 `unreachable`；
  - 当 `options->emit_trap_runtime == true` 时，由 `ae_ir` 直接在模块中按目标平台发射 `@__ae_trap` 定义（零堆分配、零全局构造、零外部预编译 `ae_rt`）：
    - **链接与可见性**：全程序单模块（`emit_project_id == SEMANTIC_INVALID_ID`，如 `STATIC_LIB`）标记为 `internal`；分项目入口模块（`EXE`/`DYLIB`）标记为 `external`（ELF/Mach-O 置 `hidden`，Windows 不加 `dllexport`），即使入口项目自身无 trap 调用也会发射以供 `dep/` 解析；
    - **Windows 目标**：复用或声明 `dllimport` 的 `GetStdHandle`、`WriteFile`、`GetCurrentProcess`、`TerminateProcess`（`x86` 目标自动使用 `x86_stdcallcc`），写入 `STD_ERROR_HANDLE(-12)` 与 `'\n'` 后调用 `TerminateProcess(..., 134)`；
    - **POSIX 目标（Linux / macOS）**：复用或声明 `write`、`_exit` 及 errno 访问器（Linux `__errno_location` / macOS `__error`），循环写入 `fd=2`（`EINTR == 4` 重试）与 `'\n'` 后调用 `_exit(134)`。
  - 运行期自动检查失败与 `: never` 违约时，按 `<fn.qualified_name>[<line>,<col>]: <reason>` 在编译期格式化只读字符串常量（由 `fn.source` + `Span` 精确计算行号与 UTF-8 字节列号，复用 `common` 行列算法，并在模块内去重缓存）传给 `@__ae_trap`；
  - `DEBUG` 模式与 `RELEASE` 模式的运行期检查差异严格限定为：**`DEBUG` 额外检查 `*r`、`set r = v`、`p.field`/`p[i]` 引用投影、`match (p)` 引用匹配及间接函数调用的零地址**，`RELEASE` 跳过上述零地址检查；除零、有符号 `MIN / -1`、数组越界、`: never` 保护与显式 `trap()` 在两种模式下均必检。

### 7.4 `@entry` 包装函数与测试运行期（`emit_test_runner`）

当 `program->has_entry && options->emit_entry_wrapper` 时，生成 `LLVMExternalLinkage` + `LLVMCCallConv` 的 `define i32 @main(i32 %argc, ptr %argv)`：
- 若入口函数 `return_kind == SEMANTIC_RETURN_NONE`：调用入口函数后返回 `i32 0`；
- 若入口函数 `return_kind == SEMANTIC_RETURN_NEVER`：调用入口函数后接意外返回 `trap` + `unreachable`。

用户入口函数本身保持内部/声明原链接属性，允许程序内部正常调用而不触发启动/退出语义。

当 `options->emit_test_runner == true` 时（与 `emit_entry_wrapper` 互斥），复用意同目标原生的 `@__ae_rt_write_raw` / `@__ae_rt_terminate` 底层辅助，在测试入口模块内嵌发射：
- 三个隐藏链接钩子（ELF/Mach-O `hidden`，Windows 不导出）：`@__ae_test_fail(ptr, usize)`（写 `stderr` + 原子递增内部 `@__ae_test_fail_count`）、`@__ae_test_abort(ptr, usize) noreturn`（写 `stderr` + 退出码 `135` 立即中止）、`@__ae_test_log(ptr, usize)`（写 `stdout`）；
- 测试函数指针常量表 `@__ae_test_fns`、`@__ae_test_traps` 与极简 C ABI `int main(int argc, char **argv)` 调度入口（支持 `-1 <idx>` 零标记单测模式、`-b <idx...>` 批跑带非缓冲标记模式及无参回退模式）。

---

## 8. 结构化 `@intrinsic` 发射（零字符串反解析）

`ae_ir` 直接依据 `fn.intrinsic`（`SemanticIntrinsicInfo`）的 `kind`、`success_order`、`failure_order` 与 `target_type_id` 发射对应 `internal alwaysinline` 函数体，无需解析函数名或维护运行时内存序 `switch`：

| `SemanticIntrinsicKind` | 函数体 LLVM IR 降低 |
| --- | --- |
| `TRAP` | 提取 `msg.data` 与 `msg.len`，调用 `@__ae_trap(ptr, usize)` 后接 `unreachable` |
| `COUNT_ONES` / `LEADING_ZEROS` / `TRAILING_ZEROS` | `llvm.ctpop` / `llvm.ctlz(x, i1 false)` / `llvm.cttz(x, i1 false)`，转 `i32` 返回 |
| `BYTE_SWAP` / `BIT_REVERSE` | `llvm.bswap` / `llvm.bitreverse` 返回 |
| `MUL_HIGH` | 按 `target_type_id` 符号性 `zext`/`sext` 至双倍位宽相乘、右移 `bits` 位后 `trunc` 返回（x86-64 下沉为 `mulq`/`imulq`、AArch64 下沉为 `umulh`/`smulh`，零外部运行期调用） |
| `FABS` / `COPYSIGN` | `llvm.fabs` / `llvm.copysign` 返回（纯浮点寄存器位操作，零外部 `libm` 调用） |
| `SQRT` / `MUL_ADD` / `FMA` / `FLOOR` / `CEIL` / `TRUNC` / `ROUND_EVEN` | 直接发射 `llvm.sqrt` / `llvm.fmuladd` / `llvm.fma` / `llvm.floor` / `llvm.ceil` / `llvm.trunc` / `llvm.nearbyint`（标量与 `Simd` 统一路径），由 LLVM 后端按目标微架构自动选择硬件指令或在缺失硬件指令时降级至目标 ABI 的 C99 `libm` 符号 |
| `UNALIGNED_LOAD` / `UNALIGNED_STORE` | `load <T>, ptr %p, align 1` / `store <T> %v, ptr %p, align 1`（不检空） |
| `VOLATILE_LOAD` / `VOLATILE_STORE` | `load volatile <T>, ptr %p, align T.align` / `store volatile <T> %v, ptr %p, align T.align`（不检空） |
| `COPY_BYTES` / `MOVE_BYTES` / `FILL_BYTES` | `len == 0` 时直接返回（兼容 ASan），否则发 `llvm.memcpy` / `llvm.memmove` / `llvm.memset`（`align 1`, `isvolatile = false`） |
| `ATOMIC_LOAD` / `ATOMIC_STORE` | `load atomic <T>, ptr %p <ord>, align T.size` / `store atomic <T> %v, ptr %p <ord>, align T.size`（支持标量与引用） |
| `ATOMIC_SWAP` / `ATOMIC_FETCH_{ADD,SUB,AND,OR,XOR}` | `atomicrmw <op> ptr %p, <T> %v <ord>, align T.size` 返回旧值（`bool` 按 `i8` `0`/`1` 位逻辑自然成立；`swap` 支持引用） |
| `ATOMIC_CAS` / `ATOMIC_CAS_WEAK` | `cmpxchg [weak] ptr %p, <T> %exp, <T> %des <succ> <fail>, align T.size` → 提取 `{ old, ok }`，按 `ok` 构造 `StatusWith$[T]`（`Success` tag `0` / `Error` tag `1` + `old` 载荷）返回（支持引用） |
| `ATOMIC_FENCE` | `fence <ord>` |
| `COMPILER_FENCE` | `fence syncscope("singlethread") <ord>` |
| `ATOMIC_SPIN_LOOP` | x86/x86_64 发射 `llvm.x86.sse2.pause()`；aarch64 发射 `llvm.aarch64.isb(15)` |

`SemanticMemoryOrder` 1:1 映射为 `LLVMAtomicOrderingMonotonic`、`Acquire`、`Release`、`AcquireRelease`、`SequentiallyConsistent`。遇到未实现的 `kind` 报 `IR_ERROR_UNKNOWN_INTRINSIC`。

---

## 9. 发射流水线、内部源码组织与黑盒验收

### 9.1 流水线步骤

1. 前置校验与一次性 LLVM 目标注册，按表 3.2 构造 `LLVMTargetMachineRef` 与 `LLVMTargetDataRef`；
2. 若 `options->prune_unreachable == true`，基于全程序 `SemanticProgram` 从根集（普通构建取 `@entry` + 全项目 `@export` 函数/全局对象；测试构建取 `program->tests` + 全项目 `@export`）执行 BFS 可达性分析；若当前拆分依赖模块无任何可达本地定义且无运行期包装，直接走空模块快速路径跳过后续声明与 Pass；
3. 构建类型表并逐项校验完整 `struct` 尺寸与字段偏移；
4. 按需发射 `rodata`（非裁剪整程序模式提前全量发射，其余按需惰性发射），仅注册可达 `globals` 与 `functions` 符号声明（含 C ABI 分类与链接/可见性属性）；
5. 填充可达全局静态初始化器，降低本模块可达函数体、`@intrinsic` 函数体与可选 `@entry` / 测试运行期 `main` 包装；
6. 若 `options->verify_module == true`，执行 `LLVMVerifyModule`（失败报 `IR_ERROR_VERIFICATION_FAILED`）；
7. 按 `options->opt_level`（`DEFAULT` 按 `DEBUG -> O0`、`RELEASE -> O2`）经 New Pass Manager 执行 `default<O0..O3>`（保持禁止 FMA 收缩与 fast-math）；
8. 按 `options->emit_flags` 发射 `.ll` / `.bc` / `.o` / `.s` 并拷贝至 `result_arena`，释放全部 LLVM 句柄后返回。

### 9.2 内部源码组织

内部实现按严格无环分层组织（`ir_util.c` 零出度，`ir_main.c` 零入度，零内部循环）：

```text
compiler/ir/
├── CMakeLists.txt
├── include/ae/ir/
│   └── ir.h               # 唯一公开头文件（零 llvm-c 依赖）
├── src/
│   ├── ir_internal.h      # 上下文、LLVM 句柄表与 ABI 签名描述
│   ├── ir_util.c          # 零出度基础叶模块（切片/向量、诊断、谓词、统一链接可见性与 memcpy/nounwind 辅助）
│   ├── ir_reach.c         # 纯 HIR 全程序可达性 BFS 裁剪与空依赖模块快路径判定
│   ├── ir_types.c         # 类型表降低与布局一致性校验
│   ├── ir_abi.c           # 4 套目标 C ABI 聚合分类与打包/解包桥接
│   ├── ir_const.c         # rodata 池、全局对象与 SemanticConstValue 降低
│   ├── ir_debug.c         # DWARF / CodeView 调试信息发射（LLVM DIBuilder）
│   ├── ir_runtime.c       # @__ae_trap 声明/格式化、@entry 包装、目标原生 trap 运行期与测试运行期
│   ├── ir_simd.c          # Simd$[T, N] 与 SimdMask$[T, N] 向量内建降低（按类别拆分）
│   ├── ir_intrinsic.c     # core / 数学 / 内存 / 原子 @intrinsic 降低（SIMD 委派至 ir_simd.c）
│   ├── ir_codegen.c       # 函数声明与普通函数体、作用域/defer/lifetime、表达式（按种类拆分）与语句降低
│   ├── ir_main.c          # 零入度顶层调度入口（目标/CPU 解析、IrEmitSession、PassBuilder 与产物发射）
│   ├── ir_tools_llvm.cpp  # 静态构建：进程内 CPU/特性查询、ArchiveWriter / COFF implib / LLD C++ 桥接
│   └── ir_tools_stub.c    # 动态构建：纯 C CPU/特性查询与工具桥接桩（交由 cli 回退外部 lld/ar）
└── tests/
    ├── test_ir.c          # Unity 黑盒单元测试（含跨目标 IR 与目标码校验）
    ├── gen_ir_abi_obj.c   # 构建期生成宿主机原生目标文件的 ABI 互调伴生生成器
    └── c_abi_interop.c    # 宿主机 C 编译器真实互调的 ABI 回归伴生测试
```

### 9.3 黑盒验收用例

所有用例在 `debug`、`release`、`asan` 预设下全部通过（`IR-ABI-02` 链接宿主机 C 编译的目标文件实测运行）：

| 用例编号 | 覆盖场景与输入 | 预期结果 |
| --- | --- | --- |
| `IR-API-01` | 独立与重复包含 `<ae/ir/ir.h>`（不引入 LLVM 头文件）；空指针、`emit_flags == 0`、非法枚举触发 `abort()` | C17 编译通过；死亡测试全部中止 |
| `IR-TYPE-01` | 覆盖 `linux-x86-gnu`、`windows-x86-msvc`、`linux-x86_64-gnu`、`windows-x86_64-msvc`、`macos-aarch64-darwin` 下嵌套 `struct`、`@align`、`union`、`variant`、`enum`、`Array$[T, N]`、不完整 `&Opaque` | 全部 `LLVMVerifyModule` 通过且零 `IR_ERROR_LAYOUT_MISMATCH` |
| `IR-ABI-01` | 跨 4 套目标三元组（SysV AMD64 / Win64 / AAPCS64+Darwin64 / x86-32 Linux+Windows）检查生成的 LLVM IR 函数签名：1–24B 结构体、`{ f32, f32 }`、`union`、HFA `[1..4 x f32/f64]`、窄整数 `signext`/`zeroext`、MSVC x86 过对齐间接指针、寄存器耗尽回退 `byval`、`system`（Windows x86 `x86_stdcallcc`） | 精准命中 `<2 x float>`、`i64`/`i24`、`[k x float]` + Linux `alignstack(8)`、`signext`/`zeroext`、`byval`、`sret` 与非 `byval` 间接 `ptr` 形态 |
| `IR-ABI-02` | 与宿主机 Clang 编译的 `c_abi_interop.c` 链接并执行双向互调（aelang 调 C 与 C 回调 aelang），覆盖 1–24B 边界结构体、`union`、`@align`、HFA 与多参数溢栈 | 全部按值传参与返回值逐字段精确一致 |
| `IR-OP-01` | 整数回绕无 `nsw`/`nuw`；除零与有符号 `MIN / -1` 在 `debug` 与 `release` 均调 `@__ae_trap`；移位生成 `rhs & (W - 1)` 无分支掩码；浮点无 fast-math/FMA；`@ftoi` 生成饱和内建；`@offset` 与 `@bitcast` 正确降低 | IR 形态与语义规范 100% 一致 |
| `IR-SAFETY-01` | `DEBUG` 下 `*r`、`set`、`p.field`/`p[i]` 投影与间接调用生成零地址检查（`p[i]` 先检空再检界）；`RELEASE` 跳过零地址检查但保留越界、`variant as`、除零、`: never` 保护与 `@__ae_trap` 位置消息；`@zeroed(Padded)` 生成全尺寸 `memset 0` | 精确匹配 `debug`/`release` 分层契约与 `@location` 格式 |
| `IR-CTRL-01` | 复合字面量乱序字段保序求值；多层块中 `return`/`break`/`continue` 逆序 `defer` 展开；`: never` 末尾 `trap` 不跑最外层 `defer`；`@entry` 包装返回 `0` | 控制流与清理顺序精确无误 |
| `IR-FFI-01` | `IMPORT_STATIC` vs `IMPORT_DYNAMIC`（Windows `dllimport`）；`EXPORT` 在 `EXECUTABLE`/`STATIC_LIB`/`DYNAMIC_LIB`（入口 vs 依赖项目）下的 `dllexport` / `hidden` / `default` 可见性隔离；`SEMANTIC_GLOBAL_EXTERNAL` 不设 `constant`；`@thread_local` 与零 `.init_array`/`.CRT$XCU` | 精准匹配三平台动态链接与符号隔离契约 |
| `IR-INTRINSIC-01` | `core::trap`、无符号位操作、`Memory::{unaligned_*,volatile_*,copy_bytes,move_bytes,fill_bytes}`、全部 `Atomic` 泛型原子操作（含 `bool`、引用与 `cas`/`cas_weak` 组装 `StatusWith$[T]`）、内存/编译器屏障与 `spin_loop`（含 AArch64），含取函数引用 | 零 `switch` 直接发射对应 LLVM 原子/内建指令，全量 `core/src/**/*.ae` 在 `O0`/`O2` 下发射合法 `.ll`/`.bc`/`.o` 且零泄漏 |
| `IR-RUNTIME-01` | `emit_trap_runtime = true` 覆盖 Windows x64/x86 MSVC（含 `x86_stdcallcc` 与用户 `@import("WriteFile")` 共存）、Linux x64 GNU（`__errno_location`）与 macOS AArch64（`__error`），涵盖单模块 `internal` 与分项目 `hidden`/非导出 | 全平台 `LLVMVerifyModule` 与 `O0`/`O2` 目标码发射通过，零外部 `ae_rt` 依赖且零符号冲突 |
| `IR-TEST-01` | `emit_test_runner = true` 覆盖 Windows x64/x86、Linux x64、macOS AArch64（含含用例项目与零用例项目） | 全平台 `LLVMVerifyModule` 与 `O0`/`O2` 目标码发射通过，正确发射 `__ae_test_fail`/`__ae_test_abort`/`__ae_test_log` 与调度 `main` |
| `IR-PRUNE-01` | `prune_unreachable = true` 验证死函数/死全局/死 `rodata` 裁剪、直接调用 + `@const` 函数指针表 + `@export` 保留、测试构建裁剪未调用 `@entry` 及空依赖模块快速路径 | 死符号完全不进入 IR；全部可达链路与 `@export` 完整保留；无可达本地定义的拆分模块发射合法空对象文件 |
