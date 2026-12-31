# aelang 工具链规范

本文档规定 aelang 统一命令行工具链 **`ae`** 的外部可观察行为，包括子命令体系、选项语法、目标平台与安装布局、构建流水线与产物管理、三平台链接与动态库加载契约、内嵌最小目标运行期支撑、诊断输出格式、环境变量及进程退出码。

本文档与以下规范共同构成完整语言与工程规范体系：

- [设计总览](./overview.md)：语言定位、设计哲学与评审原则。
- [项目规范](./project.md)：`project.ae.toml` 配置格式、依赖图、`[embed]`、`[library]`、`[copy_to_output]` 与默认产物命名的唯一权威来源。
- [语言规范](./spec.md)：语言词法、句法、静态与运行期语义、`@entry`、`trap` 终止模型与 FFI 的唯一权威来源。
- [库设计规范](./library.md)：库的设计原则、通用契约与正交命名规范（各库具体 API 文档由源码经 `ae doc` 生成）。
- [测试框架](./test.md)：单元测试组织与运行器契约（`ae test`）。

本文档仅规定 `ae` 的外部契约，不规定编译器内部模块划分、C API 或 LLVM 实现细节（见 [编译器开发文档](../dev/overview.md) 系列工程文档）。

---

## 1. 定位与设计原则

aelang 不将“裸编译器”与“项目构建工具”拆分为两套命令，而是通过单一可执行入口 **`ae`** 统一完成检查、构建、运行与清理：

```text
ae <subcommand> [options] [-- <passthrough-args>...]
```

- **严格项目驱动**：所有检查、构建、运行与清理命令均以 `project.ae.toml` 为唯一项目锚点，不向上级目录隐式搜索配置，也不提供脱离配置文件的隐式单文件编译模式。
- **确定性与零隐式全局状态**：工具链行为仅由项目配置、源码树、显式命令行选项及第 4 节规定的 2 个环境变量共同决定；不读取隐藏的全局配置文件（如 `~/.aerc`），不隐式联网下载依赖，不缓存影响构建语义的全局状态。
- **单一正交表达**：每种意图对应唯一选项形态，不引入同义短写或冲突开关；未知选项、缺失参数值、重复冲突选项与非法位置参数均立即报 `DRIVER` 错误并中止（退出码 `1`）。
- **标准流职责分离**：
  - `stderr`：全部工具链与编译诊断（`error`、`warning`、`info`）以及外部链接器错误摘要一律输出至 `stderr`；
  - `stdout`：仅用于查询类子命令（`ae version`、`ae help`）的干净输出，以及 `ae run` 下子进程标准输出的原样透传。

---

## 2. 子命令体系

### 2.1 核心子命令

| 子命令 | 用途 | 触发代码生成与链接 | 写入磁盘 |
| --- | --- | --- | --- |
| `ae init` | 在指定目录（默认 `.`）生成最小规范项目脚手架（`project.ae.toml`、`src/`、`test/`） | 否 | 是 |
| `ae fmt` | 按[官方代码格式规范](../guide/format.md)确定性格式化 `.ae` 源码文件（支持 `--check` / `--stdin`） | 否 | 是（`--check`/`--stdin` 除外） |
| `ae doc` | 按[文档注释规范](../guide/doc.md)基于入口项目 `@public` 声明、顶层 `///` 注释与目录 `doc.md` 生成 Markdown 文档 | 否 | 是（`--check` 除外） |
| `ae check` | 执行目标校验、项目图加载、源码解析、完整语义检查、产物定型及部署/产物冲突校验 | 否 | 否 |
| `ae build` | 执行完整检查、代码生成、依赖静态归档、最终链接/归档与 `[copy_to_output]` 文件部署 | 是 | 是 |
| `ae run` | 先执行 `ae build`（要求产出可在当前宿主机运行的可执行文件），再运行产物并透传参数与退出码 | 是 | 是 |
| `ae test` | 执行测试构建（启用 `[test]` 与 `when = { test = true }`），发现并经子进程隔离运行入口项目 `@test` 用例 | 是（`--list` 除外） | 是（`--list` 除外） |
| `ae clean` | 安全删除入口项目 `build.dir` 目录（目录不存在时视为成功空操作） | 否 | 是（仅删除） |
| `ae version` | 向 `stdout` 输出工具链版本、宿主机默认目标三元组、解析后的 `AE_HOME`、`core`、`sysroot` 与 `repo` 路径 | 否 | 否 |
| `ae help [subcommand]` | 向 `stdout` 输出总览或指定子命令帮助（等价于 `-h` / `--help`） | 否 | 否 |

不带任何子命令直接执行 `ae` 时，向 `stderr` 输出简要用法提示并以退出码 `1` 退出。

### 2.2 关键子命令行为契约

- **`ae init`**：
  - 语法：`ae init [path] [--lib] [--name <name>]`，省略 `[path]` 时默认为当前目录 `.`；目录不存在时自动递归创建。
  - 生成 `project.ae.toml`（默认附带 `when = { test = true }` 的 `ae/testing` 测试依赖与 `[source]` 配置，省略 `[test]` 直接使用默认 `test/**/*.test.ae`）、`src/main.ae` + `test/main.test.ae`（默认应用模板）或 `src/lib.ae` + `test/lib.test.ae`（`--lib` 库模板）；不生成 `.gitignore`，不隐式调用 `git`。
  - 显式 `--name` 须严格满足 [项目规范](./project.md) 的 `build.output` 合法字符与非保留设备名约束；省略 `--name` 时由目标目录末段名派生，无法派生合法名时回退为 `app` 或 `lib`。
  - 写盘前执行全量冲突预检：若目标路径为普通文件，或任一待生成文件已存在，立即报 `DRIVER` 错误中止并保证磁盘零改动。
- **`ae fmt`**：
  - 语法：`ae fmt [paths...] [--check] [--stdin]`。详细格式细则见 [代码格式规范与 `ae fmt`](../guide/format.md)。
  - 指定 `[paths...]`（一个或多个 `.ae` 文件或目录）时，直接递归格式化其中的 `.ae` 文件（不要求存在 `project.ae.toml`）；省略路径时，读取当前目录 `project.ae.toml`，格式化本项目全部 `[source]` 与 `[test]` 中的 `.ae` 文件（跳过 `build/` 与外部依赖）。
  - `--check` 仅校验不写盘：若有文件未符合标准格式，向 `stdout` 逐行输出需格式化的文件路径并以退出码 `1` 退出；全部合规返回 `0`。
  - `--stdin` 从标准输入读取源码并将格式化结果输出至 `stdout`（不可与路径参数或 `--check` 同时使用）。
  - 遇词法/语法错误时按 `--diag-format` 向 `stderr` 输出 `PARSE` 诊断，绝不覆盖原文件，并以退出码 `1` 退出。
- **`ae doc`**：
  - 语法：`ae doc [-p <path>] [--mode <debug|release>] [--target <os>-<arch>-<abi>] [--internal] [--check]`。详细规范见 [编写文档注释与使用 `ae doc`](../guide/doc.md)。
  - 仅针对入口项目选中 `[source]` 运行至语义分析（不触发代码生成与链接），将结果以单层扁平 Markdown 输出至 `[doc].output`（默认项目根目录下 `doc/`）：根命名空间与项目入口为 `doc.md`，各子命名空间为 `<点分路径>.doc.md`。
  - 默认仅导出 `@public` 声明；`--internal` 同时导出 `@internal` 声明与私有字段；`--check` 不写盘，存在错位或悬空 `///` 警告时返回退出码 `1`。
- **`ae check`**：
  - 执行除代码生成、归档、链接与磁盘写入之外的**全部静态校验**，包括结合入口判定与 `--static` 计算产物文件名并执行入口产物（含 Windows MSVC 导入库 `<output>.lib`）与 `[copy_to_output]` 的冲突检查。
  - 保证不创建输出目录、不修改磁盘上的任何已有产物。
- **`ae run`**：
  - 仅在入口项目包含合法 `@entry`（产出可执行文件）且目标平台与当前宿主机兼容可执行时运行。
  - 若目标平台与宿主机不兼容（如在 Windows 宿主机指定 `--target linux-aarch64-gnu`），在进入编译前立即报 `DRIVER` 错误中止；若入口项目无 `@entry`（产出库），在入口判定后报 `DRIVER` 错误中止，不尝试执行库产物。
  - 命令行中第一个独立 `--` 之后的全部参数原样作为子进程 `argv[1..]` 透传；保持调用者的当前工作目录（CWD）启动子进程，不静默切换目录；透传 `stdin`、`stdout`、`stderr`。
- **`ae clean`**：
  - 加载并校验入口项目配置以确认 `build.dir`（遵循项目规范的目录隔离与边界检查，确保绝不越界删除项目根目录外或与源码/测试重叠的目录），随后递归删除该目录。

---

## 3. 命令行选项与配置优先级

### 3.1 选项清单

选项必须位于子命令之后、`--` 之前（顶层 `-h`/`--help` 与 `--version` 除外）。长选项同时支持 `--opt value` 与 `--opt=value` 两种写法。

| 选项 | 适用子命令 | 默认值 | 语义说明 |
| --- | --- | --- | --- |
| `--lib` | `init` | 关闭 | 生成库项目模板（`src/lib.ae` 与 `test/lib.test.ae`，无 `@entry`） |
| `--name <name>` | `init` | 由目录名派生 | 显式设置生成配置中的 `[project].name` 与 `[build].output` |
| `--check` | `fmt` / `doc` | 关闭 | 仅校验不写盘（`fmt` 遇未格式化文件返回 `1`；`doc` 遇错位/悬空 `///` 警告返回 `1`） |
| `--stdin` | `fmt` | 关闭 | 从标准输入读取源码并输出格式化结果至 `stdout` |
| `--internal` | `doc` | 关闭 | 同时导出 `@internal` 声明与私有字段 |
| `-p, --project <path>` | `doc` / `check` / `build` / `run` / `test` / `clean` | `.`（当前目录） | 指定 `project.ae.toml` 文件路径，或包含该文件的入口项目根目录 |
| `--mode <debug\|release>` | `doc` / `check` / `build` / `run` / `test` | `debug` | 构建模式，与 `when.mode` 和 `@build_mode` 严格一致 |
| `--target <os>-<arch>-<abi>` | `doc` / `check` / `build` / `run` / `test` | 宿主机目标 | 显式指定目标平台三元组（取值受第 4.1 节约束） |
| `--cpu <profile>` | `check` / `build` / `run` / `test` | `baseline` | 指定目标 CPU 微架构配置：`baseline`（平台基线）、`native`（仅当目标架构与宿主机一致时启用本机全部指令集）或目标后端支持的合法 LLVM CPU 名称（如 `x86-64-v3`、`neoverse-n1`、`apple-m1`），同时决定 `@target_feature(...)` 的编译期求值结果 |
| `--static` | `check` / `build` | 关闭 | 仅对无 `@entry` 入口项目生效：指定产出静态库而非默认动态链接库；用于有 `@entry` 项目时报 `DRIVER` 错误 |
| `--emit <kind>[,<kind>...]` | `build` | 无 | 额外保留调试产物，取值集合 `{ir, bc, obj, asm}`（逗号分隔，禁止空项与未知项），落盘至 `obj/` |
| `--filter <substr>` | `test` | 无 | 仅选择完全限定名包含 `<substr>` 的测试用例 |
| `--list` | `test` | 关闭 | 仅列出匹配的测试用例而不链接运行 |
| `--isolate` | `test` | 关闭 | 强制所有普通测试也逐条以独立子进程执行 |
| `--nocapture` | `test` | 关闭 | 对通过的测试也展示捕获的标准输出与标准错误 |
| `-j, --jobs <N>` | `test` | `1` | 测试最大并发子进程数（正整数） |
| `--timeout <ms>` | `test` | `0`（不限） | 单个测试子进程超时毫秒数 |
| `--core-dir <path>` | `doc` / `check` / `build` / `run` / `test` / `version` | 自动定位 | 显式指定核心库 `core` 项目根目录 |
| `--sysroot-dir <path>` | `doc` / `check` / `build` / `run` / `test` / `version` | 自动定位 | 显式指定目标平台系统库根（`sysroot/`，含各开源目标 CRT 与基础库） |
| `--repo-dir <path>` | `doc` / `check` / `build` / `run` / `test` / `version` | 自动定位 | 显式指定项目仓库根目录（用于解析 `[dependency]` 中的 `repo`） |
| `--diag-format <text\|jsonl>` | 全部 | `text` | 诊断输出格式；`text` 面向终端阅读，`jsonl` 面向自动化工具与 AI 精确解析 |
| `--color <auto\|always\|never>` | 全部 | `auto` | 仅对 `text` 诊断格式生效；`auto` 时仅在 `stderr` 为交互式终端且未设置非空 `NO_COLOR` 时启用 ANSI 颜色 |
| `-h, --help` | 全部 | — | 输出对应帮助至 `stdout` 并以退出码 `0` 退出 |
| `--version` | 顶层 | — | 等价于 `ae version` |

同一选项除可组合的 `--emit` 外禁止重复指定（重复指定一律报 `DRIVER` 错误，避免静默覆盖隐藏误用）。

### 3.2 覆写优先级

当同一外部参数在多个来源同时出现时，严格按从高到低生效：

1. 显式命令行选项（如 `--core-dir`、`--sysroot-dir`、`--repo-dir`、`--color`）；
2. 第 4.3 节规定的环境变量（`AE_HOME`、`NO_COLOR`）；
3. `project.ae.toml` 配置与工具链内置默认值。

---

## 4. 目标平台、安装布局与环境变量

### 4.1 受支持目标三元组

本版本支持以下 14 组托管操作系统目标三元组（与语义规范和后端严格一致，区分大小写）：

| `os` | `arch` | `abi` | 完整三元组 |
| --- | --- | --- | --- |
| `linux` | `x86` / `x86_64` / `aarch64` | `gnu` / `musl` | `linux-{x86,x86_64,aarch64}-{gnu,musl}`（6 组） |
| `windows` | `x86` / `x86_64` / `aarch64` | `msvc` / `gnu` | `windows-{x86,x86_64,aarch64}-{msvc,gnu}`（6 组） |
| `macos` | `x86_64` / `aarch64` | `darwin` | `macos-{x86_64,aarch64}-darwin`（2 组） |

- **宿主机默认目标**：省略 `--target` 时，工具链自动选用与当前宿主机匹配的默认三元组：
  - Windows：`windows-<arch>-gnu`（如 `windows-x86_64-gnu`，基于随附开源 MinGW-w64 UCRT sysroot，无需安装 Visual Studio / Windows SDK 即可开箱编译运行，且产物仅依赖系统自带 `ucrtbase.dll` 与 Win32 系统 DLL）；需对接 MSVC 静态库/生态时可显式指定 `--target windows-<arch>-msvc`；
  - Linux：`linux-<arch>-gnu`（musl 宿主为 `linux-<arch>-musl`）；
  - macOS：`macos-<arch>-darwin`（Apple Silicon 为 `macos-aarch64-darwin`）。
- **目标 CPU 微架构（`--cpu`）**：省略或传入 `--cpu baseline` 时使用各目标的最低通用基线（Windows/Linux `x86` 为 `i686` + `SSE2`，Windows/Linux `x86_64` 为 `x86-64` [SSE2]，macOS `x86_64` 为 `core2`，Windows/Linux `aarch64` 为 `generic` [ARMv8.0 NEON]，macOS `aarch64` 为 `apple-m1`）；传入 `--cpu native` 时探测当前宿主机 CPU 与特性（仅允许在目标架构与宿主机架构一致时使用）；也可传入对应架构的合法 LLVM CPU 名称（如 `x86-64-v2`、`x86-64-v3`、`x86-64-v4`、`znver4`、`neoverse-n1` 等）以解锁更宽 SIMD 指令（如 AVX2 / AVX-512 / FMA3 / SSSE3 / LSE 原子指令）。非法或与目标架构不匹配的 `--cpu` 值在驱动前置阶段报 `DRIVER` 错误中止。
- **零外部工具链依赖与开箱交叉编译**：
  - 静态发行版 `ae(.exe)` 内置裁剪 LLVM 后端、进程内归档器（`LLVM ArchiveWriter`）与进程内多格式链接器（`LLD`：COFF / ELF / MinGW / Mach-O），**宿主机无需安装任何外部 LLVM、Clang、GCC、`ar` 或系统链接器**；
  - 配合 `$AE_HOME/sysroot/` 随附的 11 组开源目标 sysroot，可在任意宿主机（Windows / Linux / macOS）上对全部 11 组开源目标开箱完成端到端交叉编译与链接（即使宿主机 `PATH` 为空）：
    - `linux-{x86,x86_64,aarch64}-musl`：静态链接 musl 1.2.5 + `compiler-rt`，产物零动态库依赖；
    - `linux-{x86,x86_64,aarch64}-gnu`：动态链接至固定版本基线 **glibc 2.28** 的版本化桩 DSO（`libc.so.6` 等），产物可在全部现代 Linux 发行版直接运行；
    - `windows-{x86,x86_64,aarch64}-gnu`：基于 MinGW-w64 UCRT CRT 与 Win32 系统导入库，产物仅依赖 Windows 系统内置 `ucrtbase.dll` 与对应 Win32 系统 DLL（零 `libgcc` / `libwinpthread` / `vcruntime` 额外依赖）；
    - `macos-{aarch64,x86_64}-darwin`：基于 `libSystem.tbd` + `compiler-rt`，默认仅链接系统 `/usr/lib/libSystem.B.dylib`；若项目显式声明 `kind = "framework"` 或其他系统库（如 `objc`），则自动按 `AE_MACOS_SDK` → `SDKROOT` → macOS 宿主机 SDK（CommandLineTools / Xcode / `xcrun`）叠加第二个 `-syslibroot` 以解析框架与系统 `.tbd` 桩；
  - `windows-{x86,x86_64,aarch64}-msvc` 使用内置 `lld-link`，并自动探测本机 MSVC / Windows SDK（或通过 `AE_MSVC_SYSROOT` / `LIB` 指定）完成最终链接；若缺失所需 sysroot 或 MSVC SDK，报清晰的 `LINK` 阶段错误，绝不静默回退为宿主机目标。

### 4.2 `AE_HOME` 目录布局与路径定位

`ae` 采用以 `AE_HOME` 为唯一根锚点的自包含、可重定位四目录布局（无需写入系统注册表或用户主目录）：

```text
$AE_HOME/
├── bin/
│   └── ae(.exe)             # 自包含单文件命令行入口（建议加入 PATH）
├── core/
│   ├── project.ae.toml      # 内置核心库配置
│   └── src/                 # 内置核心库源码（*.ae）
├── sysroot/                 # 11 组开源目标系统库与 CRT（跨平台共享，零符号链接）
│   ├── linux-x86_64-musl/
│   ├── linux-x86_64-gnu/
│   ├── windows-x86_64-gnu/
│   ├── macos-aarch64-darwin/
│   └── ...
└── repo/                    # 默认项目仓库根目录（存放官方标准库等 repo 依赖）
```

路径按以下确定性规则定位：

1. **工具链根目录 `<ae_home>`**：
   - 若环境变量 `AE_HOME` 非空，取其规范化绝对路径作为 `<ae_home>`；
   - 未设置 `AE_HOME` 时，自动回退为可执行文件所在目录的上级 `<exe_dir>/..`（若 `<exe_dir>/core/project.ae.toml` 直接存在，则兼容取 `<exe_dir>`）。
2. **各组件最终路径**：
   - **`core` 目录**：优先取 `--core-dir <path>`，否则取 `<ae_home>/core`。该目录必须存在且包含 `project.ae.toml`，否则报 `DRIVER` 错误并明确输出已检查路径；
   - **`sysroot` 目录**：优先取 `--sysroot-dir <path>`，否则取 `<ae_home>/sysroot`。仅在构建需要随附开源 sysroot 的目标的可执行文件或动态库时要求 `<sysroot>/<target>/` 实际存在（`ae check` 与 `--static` 静态库无需 sysroot）；缺失时报 `LINK-0104` 并提示检查路径；
   - **项目仓库根目录（`repo`）**：优先取 `--repo-dir <path>`，否则取 `<ae_home>/repo`（转为宿主机规范化绝对路径）。遵循项目规范：仅当本次构建存在生效的 `repo` 依赖条目时才要求该目录实际存在；无生效 `repo` 依赖时默认路径可以尚不存在。

### 4.3 环境变量

工具链核心语义仅受以下环境变量影响，不读取任何其他隐式全局配置：

| 环境变量 | 作用 |
| --- | --- |
| `AE_HOME` | 指定工具链根目录，用于统一解析 `core/`、`sysroot/` 与默认 `repo/`（未设置时按可执行文件位置自动回退） |
| `NO_COLOR` | 遵循社区约定：非空且命令行未指定 `--color=always` 时禁用 `text` 格式的 ANSI 颜色 |
| `AE_MSVC_SYSROOT` | 可选（仅 `windows-*-msvc` 链接时使用）：显式指定 MSVC/WinSDK 库根目录，优先级高于标准 `LIB` 与本机 VS/WinSDK 自动探测 |
| `AE_MACOS_SDK` | 可选（仅 `macos-*-darwin` 链接 `framework` 或非 `System` 系统库时使用）：显式指定 macOS SDK 根目录（如 `MacOSX.sdk`），优先级高于 `SDKROOT` 与 macOS 本机 SDK 自动探测 |

---

## 5. 构建流水线与产物管理

### 5.1 确定性执行阶段

`ae build` 严格按以下顺序执行，任一阶段产生 `error` 级诊断即立即中止，不执行后续阶段，也不写入损坏的最终产物：

1. **驱动前置校验**：解析命令行、校验受支持目标三元组、定位 `core` 与 `repo` 根目录。
2. **项目图加载与规则求值**：调用项目配置层校验入口与 `core` 配置，递归解析有效依赖 DAG 与稳定拓扑序，检查全部入图项目的 `supported_targets`，求值 `[source]`、`[embed]`、`[library]` 与 `[copy_to_output]`，并检查输入输出隔离与部署映射间冲突。
3. **源码与嵌入资源加载、语法分析**：将 `core` 与依赖图中全部选中 `.ae` 源文件载入内存并解析为 AST，同时按需读取全部生效 `[embed]` 原始字节。
4. **语义分析与单态化**：执行全程序语义检查、常量求值、泛型单态化、`@import` 库键与 FFI 边界校验及 `@entry` 判定。
5. **产物定型与冲突终检**：
   - 结合 `@entry` 存在性与 `--static` 确定入口产物种类（可执行文件 / 动态库 / 静态库）及平台文件名（严格遵循 [项目规范](./project.md) 文件名表）；
   - 检查入口产物名（含 `windows-*-msvc` 动态库保留的导入库名 `<output>.lib` 以及 `windows-*-msvc` `debug` 模式下可执行文件 / 动态库 / 测试可执行文件保留的配套调试符号 `<output>.pdb` / `<output>_test.pdb`）与最终 `[copy_to_output]` 目标的冲突；`ae check` 至此结束并返回成功。
6. **代码生成、归档与链接**：
   - `debug` 模式在全部受支持目标上默认发射原生调试信息（`linux-*-*` / `macos-*-darwin` / `windows-*-gnu` 发射 DWARF v4；`windows-*-msvc` 发射 CodeView），`release` 模式不发射调试信息；
   - `debug` 模式下的可执行文件与动态库采用分项目发射：为各被依赖项目（含 `core`）在 `dep/` 生成按项目身份隔离的静态库，再发射入口目标文件；
   - `release` 模式与 `--static` 静态库采用**全程序单模块发射**（直接合并全部可达项目符号于单一 LLVM 模块以支持跨项目内联与全程序 O2 优化，跳过 `dep/` 拆分归档）；
   - 启用 `--emit` 时先行落盘调试产物至 `obj/`；
   - 按第 6 节规则归档或调用链接器生成入口最终产物（先写入临时文件或校验退出码后再落位至 `out/`，避免留下半成品）。
7. **运行时文件部署**：将最终汇总的 `[copy_to_output]` 映射写入 `out/`。

### 5.2 输出目录与防冲突命名

输出目录严格遵循项目规范的四分目录布局（相对入口项目的 `<build.dir>/<target>/<mode>/`）：

| 目录 | 写入内容 |
| --- | --- |
| `out/` | 普通构建入口最终产物与 `[copy_to_output]` 部署文件 |
| `test/` | 测试构建测试可执行文件与 `[copy_to_output]` 部署文件（`ae test`） |
| `dep/` | `debug` 分项目构建中被依赖项目（含 `core`）的静态归档库（`release` 与 `--static` 走单模块时不生成） |
| `obj/` | 中间目标文件（`.o`/`.obj`）及 `--emit` 调试产物 |

- **`dep/` 确定性命名**：每个被依赖项目的静态库基名由 `<build.output>-<hash16>` 构成，其中 `<hash16>` 为该项目规范化实际根目录 UTF-8 字节串的 64 位稳定哈希（16 位小写十六进制）；在极端哈希碰撞或大小写不敏感文件系统重名时，按项目拓扑顺序依次追加 `-2`、`-3` 确定性消解。
- **`--emit` 调试产物路径**：仅输出入口项目的调试产物至 `obj/`，文件名固定为 `obj/<output>.ll`（`ir`）、`obj/<output>.bc`（`bc`）、`obj/<output>.o` / `.obj`（`obj`）、`obj/<output>.s`（`asm`），绝不写入 `out/`，因此永不污染运行目录或与 `[copy_to_output]` 冲突。
- **Windows MSVC 动态库导入库规则**：在 `windows-*-msvc` 动态库构建中，若入口项目存在至少一个 `@export` 符号，同时在 `out/` 产出 `<output>.dll` 与导入库 `<output>.lib`；若不存在任何 `@export` 符号，仅产出 `<output>.dll`，不生成空 `<output>.lib`（`<output>.lib` 仍按项目规范保留为冲突检查名）。
- **Debug 调试信息与 Windows MSVC PDB 规则**：`--mode debug` 在所有受支持目标上默认发射原生调试信息（`linux-*-*` / `macos-*-darwin` / `windows-*-gnu` 为 DWARF v4，`windows-*-msvc` 为 CodeView），覆盖函数、源文件路径与行号、词法作用域、参数/局部变量、全局变量及复合类型；`--mode release` 不发射调试元数据。在 `windows-*-msvc` 的 `debug` 构建中，链接可执行文件、动态库与测试可执行文件时自动传递 `/DEBUG`、`/PDB` 与 `/PDBALTPATH:<artifact>.pdb`（保证二进制内仅记录确定性基名而不泄露临时暂存路径），并在 `out/`（或 `test/`）与主产物并列生成 `<output>.pdb`（测试产物为 `<output>_test.pdb`）；`--static` 静态库仅在目标文件内保留 CodeView 调试段，不生成独立 `.pdb`。上述 `.pdb` 文件名同时作为入口保留产物名参与 `[copy_to_output]` 冲突检查。
- **`[copy_to_output]` 部署保证**：写入前确认每个目标文件的规范化路径与已有父目录实际指向均位于 `out/`（或 `test/`）内部，按需创建子目录并覆盖同名旧文件；不删除运行目录中已有的其他无关文件，绝不自动复制 `[library]` 声明的库文件。

---

## 6. 链接器调度与三平台平台契约

### 6.1 内嵌归档器、内置 LLD 与开发期回退

`project.ae.toml` 不配置宿主机工具路径。静态发行版 `ae(.exe)` 直接在进程内完成全部归档与链接，**完全不依赖 `clang`、`gcc`、`ar`、`lib.exe` 或系统链接器**：

| 目标平台 | 静态发行版内置实现（默认，零外部进程） | 动态 LLVM 开发构建回退工具 |
| --- | --- | --- |
| `windows-*-gnu` | 进程内 `ArchiveWriter`（GNU）+ 进程内 `LLD`（GNU/MinGW 驱动） | `ld.lld` / `lld -flavor gnu` + `llvm-ar` / `ar` |
| `windows-*-msvc` | 进程内 `ArchiveWriter`（COFF）+ 进程内 `LLD`（COFF `link` 驱动） | `lld-link` / `lld -flavor link` + `llvm-lib` / `lib.exe` |
| `linux-*-musl` / `linux-*-gnu` | 进程内 `ArchiveWriter`（GNU）+ 进程内 `LLD`（ELF `gnu` 驱动） | `ld.lld` / `lld -flavor gnu` + `llvm-ar` / `ar` |
| `macos-*-darwin` | 进程内 `ArchiveWriter`（DARWIN）+ 进程内 `LLD`（Mach-O `darwin` 驱动） | `ld64.lld` / `lld -flavor darwin` + `llvm-ar` / `ar` |

若所需 sysroot 缺失、开发构建回退工具未找到或链接器返回错误，报告 `LINK` 阶段错误并将关键错误摘要转发至 `stderr`。

### 6.2 严格链接顺序与 `[library]` 映射

链接最终可执行文件或动态库时，输入项严格按以下确定性顺序排列：

1. 按项目规范确定的**拓扑顺序**（依赖方在前、被依赖方在后）逐一遍历全部入图项目（含入口项目、被依赖项目及 `core`）：
   - 先放入本项目的目标文件或 `dep/` 静态归档库；
   - 再严格按本项目 `[library].select` 生效声明顺序放入该项目的全部外部原生库条目。
2. 末尾衔接目标平台必需的基础系统库（如 CRT / `libc` / `kernel32` 等最小集合）。

每条生效 `[library]` 项的链接参数映射：

| 条目形态 | `windows-*-msvc` | `windows-*-gnu` / `linux-*-*` | `macos-*-darwin` |
| --- | --- | --- | --- |
| `path`（本地静态/动态/导入库） | 直接传规范化绝对路径 | 直接传规范化绝对路径 | 直接传规范化绝对路径 |
| `system`（`static` / `dynamic`） | `<name>.lib` | `-l<name>` | `-l<name>` |
| `system`（`framework`） | （配置层已拒绝） | （配置层已拒绝） | `-framework <name>` |

### 6.3 三平台动态库与子系统链接契约

工具链统一保证通过 `[copy_to_output]` 部署到运行目录（`out/` 或 `test/`）的本地动态库在三个平台上均**无需配置外部环境变量（如 `LD_LIBRARY_PATH` / `DYLD_LIBRARY_PATH`）即可直接加载**，并严格落实符号导出隔离：

| 目标平台 | 动态库构建参数（直接 LLD 参数） | 运行目录相对加载契约 | Windows 子系统（仅普通可执行产物） |
| --- | --- | --- | --- |
| `linux-*-*` | `-shared -soname lib<output>.so`；非入口 `@export` 已标记 `hidden` | 链接可执行文件与动态库时写入 `-rpath $ORIGIN` | 不适用 |
| `macos-*-darwin` | `-dylib -install_name @rpath/lib<output>.dylib`；非入口 `@export` 已标记 `hidden` | 链接可执行文件与动态库时写入 `-rpath @loader_path` 与 `-rpath @loader_path/../Frameworks`（同时兼容平铺运行目录与 `.app/Contents/Frameworks/`） | 不适用 |
| `windows-*-msvc` | `/DLL`（有导出符号时附加 `/IMPLIB:<out>/<output>.lib`；`debug` 模式可执行文件/动态库/测试产物均附加 `/DEBUG /PDB:<stage>/<artifact>.pdb /PDBALTPATH:<artifact>.pdb`）；仅入口 `@export` 启用 `dllexport` | Windows 装载器原生优先搜索可执行文件同目录（`out/`） | `console` → `/SUBSYSTEM:CONSOLE`；`gui` → `/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup`（测试产物固定 `console`） |
| `windows-*-gnu` | `-shared`（MinGW `lld` 链接器直接按 `-m i386pep`/`i386pe`/`arm64pe` 驱动）；仅入口 `@export` 启用 `dllexport` | 同上 | `console` → `--subsystem console`；`gui` → `--subsystem windows`（测试产物固定 `console`） |

> 即使在 `windows_subsystem = "gui"` 模式下，入口函数仍统一采用语言规范的 `@entry` 签名，无需声明 `WinMain`。

---

## 7. 内嵌最小目标运行期支撑与启动环境

编译器后端（`ae_ir`）直接按目标平台在 LLVM IR 中内嵌生成极简底层运行期符号（无需外部预编译运行时静态库），严守**零隐式堆分配**与**零运行期全局构造函数**（绝不写入 `.init_array`、`.fini_array` 或 `.CRT$XCU`）：

1. **链接边界与导出隔离**：
   - 可执行文件与动态链接库在入口目标文件中发射 `__ae_trap` 以及进程参数静态槽位 `__ae_argc`（`int32_t`，初值 `0`）与 `__ae_argv`（`char **`，初值 `NULL`）定义（ELF/Mach-O 标记 `hidden`，Windows 不加 `dllexport`），供入口与全部 `dep/` 静态归档库解析，绝不污染动态库对外导出表；
   - 静态库产物（`--static`）作为全程序单模块发射，其内部 `__ae_trap`、`__ae_argc` 与 `__ae_argv` 标记为 `internal` 私有链接，保证自包含且与外部宿主零符号冲突。
2. **统一 `trap` 终止实现（`debug` 与 `release` 一致）**：
   - 在全部托管操作系统目标（Linux / Windows / macOS）的 `debug` 与 `release` 构建中，均提供：
     ```c
     void __ae_trap(const uint8_t *msg_ptr, size_t msg_len);
     ```
   - 行为严格对齐语义规范：直接经底层系统调用（Linux/macOS `write(STDERR_FILENO, ...)` 遇 `EINTR` 重试 + `_exit(134)`；Windows `GetStdHandle(STD_ERROR_HANDLE)` + `WriteFile` + `TerminateProcess(GetCurrentProcess(), 134)`）将 `msg_ptr[0..msg_len)` 原始字节（可含零字节、不依赖 `stdio` 锁与堆分配）写入 `stderr` 并补换行，随后立即中止进程（输出失败不得阻止中止），不展开栈、不执行 `defer`。
3. **入口衔接、参数保存与浮点环境**：
   - 入口项目的普通可执行文件由后端生成标准 C 入口包装 `int main(int argc, char **argv)`，先将 `argc` 与 `argv` 写入 `__ae_argc` / `__ae_argv`（测试调度器 `main` 同理），随后在符合规范的默认 IEEE 754 浮点环境（最近值中点取偶、保留次正规数）下调用无参 `@entry` 函数：
     - 省略返回说明的 `@entry` 正常返回后，向宿主返回退出状态 `0`；
     - `: never` 入口若意外返回，立即经 `__ae_trap` 中止。

---

## 8. 诊断输出格式与进程退出码

### 8.1 诊断阶段与级别

所有阶段统一产生结构化诊断并经 `ae` 渲染到 `stderr`：

- **阶段（`STAGE`）**：`DRIVER`、`PROJECT`、`PARSE`、`SEMANTIC`、`IR`、`LINK`。
- **级别（`severity`）**：`error`、`warning`、`info`。
- 仅包含 `warning` / `info` 且无任何 `error` 时，命令视为成功（退出码 `0`）。
- 源码行列号均从 `1` 开始，列号按行内 UTF-8 字节计数且不计入文件开头 BOM，与语言内建 `@line()` / `@column()` / `@location()` 完全一致。
- 路径展示优先使用可移植的逻辑相对路径（依赖项目可附加 `<project_key>:` 前缀区分来源），与项目规范路径交付契约一致。

### 8.2 `text` 格式（默认）

带源码位置时，输出诊断头、源码行摘录与 `^~~~` 范围标尺：

```text
src/math/vec.ae:14:12: error[SEMANTIC-0400]: type mismatch
  14 |     return a + b;
     |            ^~~~~
```

无源码位置时（如命令行错误、目标不支持、链接器失败），省略位置前缀与源码摘录：

```text
error[DRIVER-0001]: unsupported target triple 'freebsd-x86_64-gnu'
```

### 8.3 `jsonl` 格式（`--diag-format=jsonl`）

每条诊断占 `stderr` 独立一行合法 JSON 对象（UTF-8，不输出 ANSI 转义码），字段集合固定稳定，便于 CI、编辑器与 AI 代理零正则解析：

```json
{"stage":"SEMANTIC","code":400,"severity":"error","path":"src/math/vec.ae","line":14,"column":12,"span":[210,215],"message":"type mismatch"}
```

无源码位置时，`path` 为 `null`，`line`、`column` 为 `0`，`span` 为 `[0,0]`。

### 8.4 进程退出码

| 场景 | 退出码 |
| --- | --- |
| `init` / `fmt` / `doc` / `check` / `build` / `clean` / `version` / `help` 成功（允许含 `warning` / `info`，`--check` 除外） | `0` |
| 命令行参数非法、项目配置错误、语法 / 语义 / IR / 链接 / 部署失败 | `1` |
| `ae run` 构建失败、目标不兼容宿主机或入口项目无 `@entry` | `1`（不启动子进程） |
| `ae run` 成功启动目标可执行文件 | **原样透传目标进程退出码**（若目标因信号或 `trap` 异常终止，返回非零异常退出码） |
