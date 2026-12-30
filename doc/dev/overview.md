# COMPILER overview

## 1. 文档定位与规范基线

本文档是 aelang 编译器工程的总架构指导与框架说明，规定编译流水线、子项目职责与边界、模块依赖方向、跨模块契约、仓库布局、构建与质量基线、第三方依赖集成策略及工程文档维护规则。各模块内部的数据结构、公开 API 与验收细则以对应子文档为准。

编译器工程文档只规定实现方式与工程契约，不重新定义 aelang 源语言。语言规则与版本以各语言规范文档为准；任何语言级变更均须先更新语言规范，再同步编译器实现：

- [**aelang 设计总览**](../spec/overview.md)：语言定位、设计哲学、评审方法论与规范总目录。
- [**aelang 语法规范**](../spec/syntax.md)：单文件词法与句法的权威来源；语法前端必须严格遵守其产生式与词法约束，不得为实现便利收紧语法，也不得将语义限制提前转化为语法错误。
- [**aelang 语义规范**](../spec/semantic.md)：类型系统、存储与布局、编译期求值、命名空间与可见性、泛型单态化、并发模型、程序运行与 FFI 的权威来源。
- [**aelang 项目规范**](../spec/project.md)：`project.ae.toml` 配置格式、依赖图、文件与资源选择、系统库与部署映射及构建输入规则的权威来源。
- [**aelang 工具链**](../spec/toolchain.md)：命令行接口、诊断呈现、产物构建与目标平台契约的权威来源。
- [**aelang 测试框架**](../spec/test.md)：单元测试组织、发现与运行器契约的权威来源。
- [**aelang 库设计规范**](../spec/library.md)：库的设计原则、通用契约与正交命名规范（编译器受信任 `core` 契约归属语义规范，各库公开 API 文档由源码经 `ae doc` 生成）。

---

## 2. 总体架构与编译流水线

编译器采用“独立无状态库模块 + 统一驱动编排”的分层架构，由 `cli` 编排各阶段完成从项目配置到原生目标产物的端到端构建（最小目标运行期支撑 `__ae_trap` 由 `ir` 直接通过 LLVM C API 按目标平台内嵌发射，无需外置预编译运行时库）：

```text
                       ┌───────────────────────────────────────────┐
                       │         cli（命令行入口与管线编排）         │
                       │ 参数解析 · 源码/资源加载 · 产物与冲突收口 · │
                       │ 归档/链接/部署调度 · 诊断渲染               │
                       └─┬─────────┬──────────┬──────────┬─────────┘
                         │         │          │          │
                         ▼         ▼          ▼          ▼
                      project   syntax    semantic       ir
                     (配置/图) (词法/AST) (类型/HIR) (LLVM发射)
                         └─────────┴────┬─────┴──────────┘
                                        ▼
                                     common
                           (内存/Arena/源码/容器/诊断)
```

端到端编译流程如下：

1. **项目加载与选择（`project`）**：确认目标平台受编译器支持后，校验入口项目与隐式核心库 `core` 配置，递归解析有效依赖 DAG 与稳定拓扑序，检查 `supported_targets`，求值源码、测试、嵌入资源、外部链接库、系统库/平台框架与部署规则，并完成输入输出隔离及部署映射冲突检查。
2. **词法与句法分析（`syntax`）**：由 `cli` 将 `core` 与有效依赖图中选中的 `.ae` 源码登记至 `SourceManager`，逐文件解析为只读 AST。
3. **语义分析与单态化（`semantic`）**：由 `cli` 组装各项目单元、`core` 与生效 `[embed]` 原始字节并注入构建选项，执行名称解析、可见性校验、类型与布局计算、编译期求值、泛型单态化、FFI 校验及 `@entry` 判定，输出完全单态化的只读语义表示。
4. **产物定型与代码生成（`cli` + `ir`）**：结合构建种类与入口判定确定产物种类及文件名，在代码生成前完成入口产物与部署目标冲突检查；调用 `ir` 通过 LLVM C API 生成、校验并按构建模式优化 LLVM IR（按需内嵌目标平台 `@__ae_trap` 运行期实现与 `@entry` 入口包装），在内存中发射所请求的 IR 文本、Bitcode、目标文件或汇编。
5. **归档、链接与部署（`cli`）**：为依赖项目生成按项目身份隔离的静态库；按跨项目拓扑序及各项目内部顺序（本项目产物 → `[library]`）执行归档或调用系统链接器（同时写入 Linux `SONAME` / `$ORIGIN`、macOS `@rpath` / `@loader_path` 等动态库加载契约）；最后将入口产物与 `[copy_to_output]` 文件写入本次运行目录。

---

## 3. 子项目职责与边界

所有编译器静态库模块统一采用一致的目录与头文件暴露规则：

- 公开头文件位于 `include/ae/<module>/`，通过 `PUBLIC` include directory 暴露。
- 内部源文件与私有头文件位于 `src/`，通过 `PRIVATE` include directory 仅供本模块自身使用。
- `tests/` 仅用于本模块单元测试，不得加入生产 target 的 include directories。

### 3.1 `common`

- **职责与边界**：编译器通用基础设施，提供内存分配封装、`Arena`、泛型 `Slice`/`Vector`、`StringView`、`Source`/`Span`/`SourceManager` 与结构化 `Diagnostic`。不得依赖任何上层模块，也不得包含 TOML、AST、Token、语义类型系统或 LLVM 专属结构。
- **设计文档**：[COMPILER common](./common.md)
- **Target**：`ae_common`（`STATIC` library）

### 3.2 `project`

- **职责与边界**：根据入口配置路径、仓库根目录、构建选项与文件系统布局，校验 `project.ae.toml`、解析有效依赖图、选择源码与嵌入资源、求值 `[library]` 外部原生库条目并检查输入输出隔离与部署映射冲突。向调用方交付只读项目图、源码与测试文件、嵌入资源路径、有序外部原生库条目（供语义层校验 `@import` 逻辑库键及链接器消费）与部署映射。不读取源码正文，不创建输出目录。
- **设计文档**：[COMPILER project](./project.md)
- **Target**：`ae_project`（`STATIC` library）

### 3.3 `syntax`

- **职责与边界**：Scanner 与手写递归下降 Parser 的一体化实现，拥有 AST 类型定义与单文件解析公开 API。Scanner 与 Parser 可在 `src/` 内拆分源文件，但不构成独立构建模块。仅判断单文件源码是否符合语法规范，不承担名称解析、类型检查、泛型约束或常量求值等语义职责。
- **设计文档**：[COMPILER syntax](./syntax.md)
- **Target**：`ae_syntax`（`STATIC` library）

### 3.4 `fmt`

- **职责与边界**：单文件确定性源码格式化库，依赖 `ae_common` 与 `ae_syntax`。消费只读 `Source`，经 `ae_syntax_parse_ex(source, true, ...)` 校验语法并直接复用词法注释流，按官方格式规则（见 [代码格式规范](../guide/format.md)）输出标准 UTF-8 LF 文本，并提供 `ae_fmt_decl_signature` 供 `doc` 复用规范化声明签名排版，保证严格幂等且零注释丢失、零语义改动。不得依赖 `project`、`semantic` 或 `ir`。
- **Target**：`ae_fmt`（`STATIC` library）

### 3.5 `doc`

- **职责与边界**：纯内存 Markdown API 文档生成库，依赖 `ae_common`、`ae_syntax` 与 `ae_fmt`。直接消费带注释流的只读 `SyntaxProgram` 与调用方传入的命名空间 `doc.md` 概述字节，完成顶层 `///` 贴附、错位/悬空注释告警聚合、命名空间与关联项确定性分组排序，以及借助 `ae_fmt_decl_signature` 渲染规范签名与 CommonMark 文档。严禁访问文件系统或依赖 `project`、`semantic`、`ir`。
- **Target**：`ae_doc`（`STATIC` library）

### 3.6 `semantic`

- **职责与边界**：消费调用方组装的 `core` 及项目编译单元、AST 与 `[embed]` 原始字节，执行名称解析、可见性校验、类型与目标布局计算、编译期常量求值、泛型约束检查与按需单态化、`@intrinsic` 与 FFI 边界校验以及 `@entry` 判定。不直接依赖 `project`，不原地修改 Parser AST，产出完全单态化的独立只读语义表示。
- **设计文档**：[COMPILER semantic](./semantic.md)
- **Target**：`ae_semantic`（`STATIC` library）

### 3.7 `ir`

- **职责与边界**：消费 `semantic` 产出的单态化语义表示与目标布局信息，通过 LLVM C API 降低为 LLVM IR、执行模块校验与按构建模式选择的优化管线，并在内存中发射 LLVM IR 文本、Bitcode、目标文件（`.o`/`.obj`）或汇编；在 `AE_STATIC_LLVM=ON` 静态构建下，同时封装进程内静态库归档（`LLVM ArchiveWriter`）、COFF `.def` 导入库生成与嵌入式多格式链接器（`LLD`：COFF / ELF / MinGW / Mach-O）供 `cli` 零外部工具依赖调用。LLVM/LLD 作为外部依赖私有封装。
- **设计文档**：[COMPILER ir](./ir.md)
- **Target**：`ae_ir`（`STATIC` library）

### 3.8 `cli`

- **职责与边界**：统一命令行入口与编译流水线总控，负责命令行参数解析、核心库 `core` 与仓库根定位、源码与 `[embed]` 文件读取、各库模块编排、入口产物定型与部署冲突最终检查、`dep/` 依赖静态库确定性命名消解、结构化诊断渲染、`[copy_to_output]` 文件部署，以及结合 `[library]` 与 `windows_subsystem` 调度系统归档器与链接器。
- **内部分层约束**：不拆分独立顶层 `driver` 模块；在 `cli` 内部严格分离薄命令行外壳（`main.c` 仅负责参数解析、退出码与终端输出渲染）与独立可测的管线编排层，以支持端到端单元测试与子命令复用。
- **设计文档**：[COMPILER cli](./cli.md)
- **Target**：`ae_cli`（`EXECUTABLE`）

---

## 4. 模块依赖方向与跨模块契约

编译器宿主机模块采用严格的单向无环依赖（DAG）：

```text
          common
        ↗   ↑   ↖
   project  │    syntax
            │      ↑
            ├────semantic
            │      ↑
            └──────ir

cli ──▶ common, project, syntax, semantic, ir
```

| 模块 | 允许依赖的内部模块 | 私有链接的第三方依赖 | 角色 |
| --- | --- | --- | --- |
| `common` | 无 | `ae_mimalloc` | 编译器基础库 |
| `project` | `common` | `ae_tomlc17` | 编译器库 |
| `syntax` | `common` | 无 | 编译器库 |
| `fmt` | `common`、`syntax` | 无 | 源码格式化库 |
| `doc` | `common`、`syntax`、`fmt` | 无 | Markdown 文档生成库 |
| `semantic` | `common`、`syntax` | 无 | 编译器库 |
| `ir` | `common`、`semantic` | LLVM + LLD（外部依赖，静态构建全量内嵌） | 编译器后端与内嵌链接支撑 |
| `cli` | `common`、`project`、`syntax`、`fmt`、`doc`、`semantic`、`ir` | 无 | 编译器驱动与命令行入口 |

跨模块约束：

- **依赖隔离**：严禁反向依赖与循环依赖；`project` 与 `syntax`、`semantic`、`ir` 彼此解耦，由 `cli` 转换并串联阶段输入。模块间仅通过 `include/ae/<module>/` 公开头文件和 CMake target 通信，禁止跨模块 `#include` `src/` 私有文件。第三方依赖一律 `PRIVATE` 封装，不得泄漏至任何公开头文件。
- **文件系统与 I/O 边界**：`project` 仅对文件系统执行只读访问；`syntax`、`semantic` 与 `ir` 纯内存运行，禁止访问文件系统；所有库模块均禁止向 `stdout`/`stderr` 输出文本，诊断一律写入 `Diagnostic` 容器，仅 `cli` 负责磁盘写入与终端输出。
- **内存所有权与存活期**：所有产出结构、序列与诊断数组均分配在调用方传入的 `Arena` 中，模块内部临时分配域须在返回前释放，且不得重置或销毁调用方的 `Arena`；调用方须保证 `SourceManager` 的存活期覆盖所有引用 `const Source *` 的 AST、语义表示与诊断。
- **错误处理分层**：可检测的前置条件违背（必需指针为 `NULL`、枚举越界、无效视图结构等）、内存不足（OOM）与尺寸计算溢出，在 Debug 与 Release 构建下统一调用 `abort()`；配置、源码、语义与后端可恢复错误统一返回结构化 `Diagnostic`。
- **无可变全局状态与显式配置**：各库模块不得依赖隐式可变全局业务状态（进程级一次性只读库初始化，如 LLVM 目标注册，除外）；目标三元组、构建模式、构建种类（普通/测试）、仓库根目录等上下文一律通过显式 `Options` 结构体由调度层注入。

---

## 5. 仓库与目录布局

采用语言规范、语言核心库与编译器工程分离的布局：

```text
aelang/
├── doc/                             # 语言规范与编译器工程文档
├── core/                            # aelang 语言核心库
│   ├── project.ae.toml           # 核心库项目配置
│   └── src/                         # 核心库源码（*.ae）
├── sysroot/                         # Git Submodule (aelang-sysroot)：11 组开源目标 sysroot
├── .clang-format                    # 编译器 C17 统一代码格式规范
└── compiler/
    ├── CMakeLists.txt               # 编译器工程总入口
    ├── CMakePresets.json            # <os>-<arch>-{debug,release,release-static,asan} 预设
    ├── scripts/
    │   ├── build-llvm.ps1           # Windows 极简静态 LLVM+LLD 独立构建脚本（方案 A）
    │   ├── build-llvm.sh            # Linux / WSL / macOS 极简静态 LLVM+LLD 独立构建脚本（方案 A）
    │   ├── build-sysroot.py         # 11 组开源目标 sysroot 可复现构建脚本（musl/glibc 2.28/MinGW UCRT/Darwin）
    │   └── package-release.py       # 自包含发行包（.zip/.tar.gz）与 SHA256SUMS.txt 打包脚本
    ├── common/
    │   ├── include/ae/common/
    │   ├── src/
    │   ├── tests/
    │   └── CMakeLists.txt
    ├── project/
    │   ├── include/ae/project/
    │   ├── src/
    │   ├── tests/
    │   └── CMakeLists.txt
    ├── syntax/
    │   ├── include/ae/syntax/
    │   ├── src/
    │   ├── tests/
    │   └── CMakeLists.txt
    ├── semantic/
    │   ├── include/ae/semantic/
    │   ├── src/
    │   ├── tests/
    │   └── CMakeLists.txt
    ├── ir/
    │   ├── include/ae/ir/
    │   ├── src/
    │   ├── tests/
    │   └── CMakeLists.txt
    ├── cli/
    │   ├── src/
    │   ├── tests/
    │   └── CMakeLists.txt
    └── vendor/
        ├── mimalloc/                # Git Submodule (v3.7.2)
        ├── tomlc17/                 # Git Submodule (TOML 1.1.0 C17 解析库)
        ├── unity/                   # Git Submodule (v2.7.0)
        └── CMakeLists.txt           # 第三方依赖统一 CMake 包装
```

---

## 6. 构建组织与质量门槛

### 6.1 构建与分发策略

- 实现语言主体为 **C17**（`C_STANDARD 17`、`C_STANDARD_REQUIRED ON`、`C_EXTENSIONS OFF`；仅 `AE_STATIC_LLVM=ON` 时编译单个极薄 C++17 桥接文件 `compiler/ir/src/ir_tools_llvm.cpp`（禁用 RTTI/异常）以接入 LLVM `ArchiveWriter` 与 `LLD` C++ 入口，其余全部编译器源码为纯 C17），构建系统为 **CMake >= 3.24**，配合 `compiler/CMakePresets.json` 按 `<os>-<arch>-<mode>` 维护 `debug`、`release`、`release-static` 与 `asan` 预设（默认 Clang + Ninja，通过 `condition` 按当前宿主机操作系统自动过滤）。
- 构建目录按宿主机操作系统与架构隔离为 `compiler/build/<os>-<arch>/<mode>`（例如 `windows-x86_64/debug`、`linux-x86_64/debug`、`macos-aarch64/debug`），与 aelang 自身目标命名一致，支持 Windows 与 WSL/Linux 或同 OS 多架构同时打开同一工作区独立编译测试而不互相污染。
- LLVM/LLD 链接模式由 `-DAE_STATIC_LLVM=ON/OFF` 显式控制：`debug` / `release` / `asan` 默认动态链接 `LLVM-C`/`LLVM`（开发秒级链接且兼容 ASan，`cli` 回退调用本机 `lld`/`llvm-ar`）；`*-release-static` 启用 `AE_STATIC_LLVM=ON` 静态链接裁剪版 LLVM + LLD（由 `compiler/scripts/build-llvm.{ps1,sh}` 安装至 `compiler/.deps/llvm-<ver>-static/<os>-<arch>`，由 CMake 自动发现，亦支持经 `-DLLVM_DIR` 或环境变量 `AE_LLVM_STATIC_DIR` 覆写），产出零外部 LLVM/Clang/链接器依赖的单文件 `ae(.exe)`。
- `compiler/CMakeLists.txt` 作为工程总入口，定义全局 C17 基线、CTest 开关、宿主机三元组与 `ae_build_options` 接口 target，并按依赖拓扑顺序引入子目录：`vendor` → `common` → `project` → `syntax` → `semantic` → `ir` → `cli`。
- 各子模块使用扁平 target 名称（`ae_<module>`，不定义命名空间 `ALIAS`），独立维护自身的 `PUBLIC`/`PRIVATE` include 目录、依赖链接与单元测试 target。模块间一律通过 `target_link_libraries` 表达依赖，禁止手工跨目录拼接源文件。
- 本工程面向仓库内统一构建与工具链整体分发，不向外部 CMake 工程提供 `install()` 包导出接口。
- 编译器 C17 源码统一遵循仓库根目录 `.clang-format` 格式规范；所有模块通过 CTest 注册黑盒单元测试（包含以 `core/` 全部选中源码作为回归语料的解析、语义与代码生成测试），须在 `debug`、`release` 与 `asan` 预设下全部通过。

### 6.2 警告与编译器选项策略

- GCC / Clang 下，项目自身 C17 代码启用：
  `-Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wformat=2 -Wundef -Wcast-qual -Wwrite-strings -Wconversion`
- MSVC 下，项目自身 C17 代码启用：
  `/W4 /utf-8 /Zc:preprocessor`（保证 UTF-8 源码与字面量行为一致，启用符合 C17 标准的预处理器）。
- 不使用 `-Weverything`，默认不全局开启 `-Werror` / `/WX`。
- 提供选项 `AE_WARNINGS_AS_ERRORS`（默认 `OFF`）；开启时 GCC / Clang 追加 `-Werror`，MSVC 追加 `/WX`。
- 警告选项通过 `ae_build_options` 严格按 target 附加，不得污染全局构建配置；`vendor/` 中的第三方代码不继承项目自身警告策略。

### 6.3 Sanitizer

- 提供选项 `AE_ENABLE_ASAN_UBSAN`（默认 `OFF`）。
- 按工具链能力启用：
  - GCC / Clang（含 Windows 下的 Clang / Clang-CL）：启用 `-fsanitize=address,undefined` 与 `-fno-omit-frame-pointer`，并保证编译与链接阶段一致生效。
  - MSVC：不支持 UBSan，仅启用 `/fsanitize=address`；Windows 下完整 ASan + UBSan 验证使用 Clang 预设。
- 项目自身全部宿主机模块及测试可执行文件均纳入 Sanitizer 构建。
- Sanitizer 构建下为 mimalloc 启用 `MI_TRACK_ASAN=ON`，并保持 `MI_OVERRIDE=OFF`。
- 不配置 TSan 或 Valgrind 专用预设。

---

## 7. 第三方依赖基线

所有纳入 `compiler/vendor/` 的第三方源码均通过 Git Submodule 固定到确切发布 tag / commit（gitlink），不跟踪浮动分支；版本升级必须单独审查并提交 gitlink 变更。

### 7.1 mimalloc

- **版本与路径**：官方 release **v3.7.2**，Submodule 路径 `compiler/vendor/mimalloc`。
- **构建配置**：仅构建静态库，关闭 shared、object、tests 与全局 malloc 覆盖。在 `compiler/vendor/CMakeLists.txt` 调用 `add_subdirectory(mimalloc)` 前设置：

```cmake
set(MI_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(MI_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(MI_BUILD_OBJECT OFF CACHE BOOL "" FORCE)
set(MI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MI_OVERRIDE OFF CACHE BOOL "" FORCE)

add_subdirectory(mimalloc)
```

- **Target 包装与使用边界**：
  - `vendor/CMakeLists.txt` 将上游 `mimalloc-static` 包装为 `INTERFACE` 目标 `ae_mimalloc`，屏蔽上游 target 命名细节。
  - 仅 `ae_common` 私有链接 `ae_mimalloc`，通过显式 `mi_*` API 实现内存分配封装，不全局覆盖标准 `malloc`/`free`。
  - Sanitizer 构建下启用 `MI_TRACK_ASAN=ON`，仍保持 `MI_OVERRIDE=OFF`。

### 7.2 tomlc17

- **版本与路径**：官方 release **R261116**（commit `bfc5b9cd953daa07d095dc7e893954b2115ee8e0`），Submodule 路径 `compiler/vendor/tomlc17`，用于解析 `project.ae.toml`。
- **Target 包装与使用边界**：
  - 由 `compiler/vendor/CMakeLists.txt` 定义静态库 target `ae_tomlc17`，仅编译 `tomlc17/src/tomlc17.c`（C17），不继承项目自身严格警告选项。
  - 仅 `ae_project` 私有链接 `ae_tomlc17`，其头文件与数据结构不得透出 `ae_project` 的公开 API。

### 7.3 Unity

- **版本与路径**：ThrowTheSwitch Unity 官方 release **v2.7.0**（commit `b6763fbd9cedfacaa89e2ad9fd00d615a234e355`），Submodule 路径 `compiler/vendor/unity`。
- **Target 包装与使用边界**：
  - 不执行 Unity 上游 `CMakeLists.txt`；保留完整 Submodule，由 `compiler/vendor/CMakeLists.txt` 定义最小静态库 target。
  - 仅在 `BUILD_TESTING=ON` 时创建 `ae_unity`，编译 `unity/src/unity.c`，公开 include 目录为 `unity/src`，按 C11 编译（`C_STANDARD 11`、`C_STANDARD_REQUIRED ON`、`C_EXTENSIONS OFF`）。
  - 仅各模块测试 target 链接 `ae_unity`；任何生产 target 均不得依赖它。

### 7.4 LLVM 与 LLD

- **版本基线与定位**：外部系统/预编译依赖，要求 **LLVM >= 18**（当前使用 **22.1.8**，Opaque Pointers 为唯一指针模型，New Pass Manager C API `llvm-c/Transforms/PassBuilder.h` 可用），通过 `ae_ir` 私有使用，不作为 Submodule 纳入 `compiler/vendor/`。
- **发现与链接策略**：
  - 由 `compiler/ir/CMakeLists.txt` 通过 `find_package(LLVM CONFIG REQUIRED)` 定位外部安装（支持 `LLVM_DIR` / `AE_LLVM_STATIC_DIR` / `CMAKE_PREFIX_PATH`）；
  - `AE_STATIC_LLVM=OFF`（开发预设）：Windows 优先私有链接 `LLVM-C` 导入库并部署 `LLVM-C.dll`，Linux/macOS 优先私有链接 `LLVM` 共享库，工具桥接编译纯 C 桩 `ir_tools_stub.c`；
  - `AE_STATIC_LLVM=ON`（静态发布预设）：自动优先探测 `AE_LLVM_STATIC_DIR` 与 `compiler/.deps/llvm-*-static/<os>-<arch>`，私有静态链接最小 LLVM 组件集（`Core`、`Support`、`Target`、`TargetParser`、`Passes`、`Analysis`、`BitWriter`、`Object`、`DlltoolDriver`、`X86`、`AArch64`），并在同前缀自动发现 `LLD` 静态链接 `lldCOFF`、`lldELF`、`lldMinGW`、`lldMachO`、`lldCommon`，配合 `ir_tools_llvm.cpp` 实现零外部进程归档与链接。
- **警告与头文件隔离**：LLVM/LLD 头文件以 `SYSTEM PRIVATE` 引入 `ae_ir`，避免触发项目自身严格警告；公开头文件 `<ae/ir/ir.h>` 严禁包含任何 `<llvm-c/*.h>` 或 LLVM/LLD C++ 头文件。

---

## 8. 工程文档目录与维护规则

| 文档 | 职责 |
| --- | --- |
| **COMPILER overview**（本文） | 规范基线、总体架构、模块职责与依赖、跨模块契约、构建与第三方依赖基线 |
| [COMPILER common](./common.md) | 内存管理、`Arena`、泛型容器、`StringView`、`SourceManager` 与 `Diagnostic` 契约 |
| [COMPILER project](./project.md) | 项目配置加载、依赖图、文件选择、`[library]`、隔离与部署映射实现契约 |
| [COMPILER syntax](./syntax.md) | Scanner、Parser、AST 数据模型、解析决策与语法诊断契约 |
| [COMPILER semantic](./semantic.md) | 名称解析、类型与布局、编译期求值、泛型单态化与 Typed HIR 契约 |
| [COMPILER ir](./ir.md) | LLVM 类型与语义降低、优化管线、目标码发射与后端诊断契约 |
| [COMPILER cli](./cli.md) | 命令行解析、管线编排、产物与链接调度及诊断渲染契约 |

维护规则：

- 禁止在多个文档中重复维护同一份实现细节；跨模块边界与全局基线记录在本文，模块内部接口与实现契约以所属子文档为准。
- 工程文档保持静态架构与契约视角，不混入临时开发进度、阶段计划或未决事项清单。
