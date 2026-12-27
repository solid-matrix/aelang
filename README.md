# The Aequus Programming Language

**The Aequus Programming Language**（简称 **`aelang`**，源自拉丁语 *aequus*——平坦、一致、均衡）是一门面向系统软件、基础设施、编译器、工具链和高性能核心库的系统级编程语言。

aelang 的设计目标是让程序员直接控制数据表示、内存访问和资源使用，让审查者能从局部源码及其直接引用的接口判断关键操作的行为、成本与责任。语言设计兼顾 AI 生成代码、编译器静态检查以及人与 AI 共同审查的开发流程。

本仓库包含语言规范、自包含编译器工具链 `ae`、核心库 `core` 以及开源目标 `sysroot`（Git Submodule）。编译器主体使用 C17 实现，通过 LLVM C API 生成和优化中间表示并发射目标代码；静态发布构建内嵌裁剪版 LLVM 与 LLD 链接器，配合随附 `sysroot` 支持零外部编译器/链接器依赖的跨平台交叉编译（Windows / Linux / macOS）。核心库 `core` 使用 aelang 编写，随编译器一起发布。

## 文档入口

- [代码格式规范与 `ae fmt`](doc/guide/format.md) — 官方默认代码风格与格式化工具使用指南。
- [文档注释规范与 `ae doc`](doc/guide/doc.md) — 官方源码文档注释约定、命名空间 `doc.md` 与 Markdown 文档生成规范。
- [语言规范总览](doc/spec/overview.md) — 语言定位、设计原则、取舍依据及语法/语义/项目/工具链/测试/库设计规范索引。
- [编译器开发文档](compiler/doc/overview.md) — 编译器架构、各模块内部设计契约、构建组织与验收标准。

## 目录结构

```text
aelang/
├── compiler/                编译器工程
│   ├── common/              内存管理、源码管理、诊断与基础容器
│   ├── project/             项目配置、依赖解析与文件选择
│   ├── syntax/              词法分析、语法分析与抽象语法树（AST）
│   ├── fmt/                 确定性源码格式化库（ae_fmt）
│   ├── semantic/            名称解析、类型检查、编译期求值与泛型实例化
│   ├── ir/                  LLVM IR 生成、优化、目标码发射与内嵌归档/LLD 桥接
│   ├── cli/                 统一命令行工具 `ae`、构建管线编排、链接调度与诊断渲染
│   ├── doc/                 编译器内部工程设计文档
│   ├── scripts/             极简静态 LLVM+LLD 与开源 sysroot 可复现构建脚本
│   ├── vendor/              第三方依赖（Git Submodule：mimalloc / tomlc17 / unity）
│   ├── CMakeLists.txt       编译器构建入口
│   └── CMakePresets.json    分平台构建预设（debug / release / release-static / asan）
├── core/                    核心库
│   ├── src/                 基础类型、切片、字符串、内存、原子、容器与 I/O 契约等
│   └── project.ae.toml      核心库项目配置
├── sysroot/                 11 组开源目标系统库与 CRT（Git Submodule：aelang-sysroot）
├── doc/                     文档
│   ├── guide/               面向使用者的指南（代码格式、文档注释规范等）
│   └── spec/                语言、项目、工具链、测试与标准库权威规范
└── README.md                项目首页
```
