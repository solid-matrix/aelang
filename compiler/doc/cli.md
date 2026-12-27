# COMPILER cli

> 适用规范：[aelang 工具链规范 0.1.3](../../doc/spec/toolchain.md)、[aelang 项目规范 0.1.3](../../doc/spec/project.md)、[aelang 语义规范 0.1.3](../../doc/spec/semantic.md)、[COMPILER overview](./overview.md)
> 文档性质：命令行驱动（`cli`）实现指南与验收契约

本工程文档规定 **`compiler/cli`**（统一命令行入口 `ae`）的模块边界、内部可测分层、管线编排、外部归档器与链接器调用模板、诊断渲染与端到端黑盒验收契约。最小目标运行期符号 `@__ae_trap` 由 `ae_ir` 直接通过 LLVM C API 按目标平台内嵌发射（见 [COMPILER ir](./ir.md) 第 7.3 节），不再维护外置 `compiler/runtime` 预编译库。

---

## 1. 模块划分、CMake 目标与依赖约束

遵循 [COMPILER overview](./overview.md) 第 3–4 节的架构红线，命令行驱动不拆分顶层 `driver` 模块，在 `compiler/cli` 内部隔离可测库与薄外壳：

| 子目录 | CMake Target | 类型 | 允许依赖 | 产物定位与职责 |
| --- | --- | --- | --- | --- |
| `compiler/cli` | `ae_cli_core` | `STATIC`（内部） | `ae_common`、`ae_project`、`ae_syntax`、`ae_fmt`、`ae_semantic`、`ae_ir` | 封装命令行解析、`AE_HOME` 定位、`init`/`fmt`/`doc` 驱动、管线编排、归档/链接器调度、部署与诊断渲染，供黑盒单测直接调用 |
| `compiler/cli` | `ae_cli` | `EXECUTABLE`（输出名 `ae`） | `ae_cli_core` | 极薄命令行外壳（仅 `main.c`），输出至 `<build>/bin/ae(.exe)`；Windows 下自动在同目录复制 `LLVM-C.dll` |

关键隔离要求：

- **构建树即便携 `$AE_HOME`**：将 `ae(.exe)` 输出至 `<build>/bin/`，测试或开发期仅需指向仓库 `core/`（或设置 `AE_HOME`）即可完成完整端到端链接与运行，无需预编译任何目标运行时归档。
- **零全局可变业务状态**：`ae_cli_core` 所有外部环境依赖（`exe_path`、`cwd`、`AE_HOME`、`NO_COLOR`、`stderr_is_tty`、输出流）通过 `CliEnv` 结构体显式注入，保证单元测试无环境变量污染且可确定性覆盖所有边界条件。

---

## 2. `cli` 内部架构、数据结构与诊断编码

### 2.1 内部头文件契约（`src/cli_internal.h`）

```c
typedef enum CliCommand {
    CLI_CMD_NONE = 0,
    CLI_CMD_INIT,
    CLI_CMD_FMT,
    CLI_CMD_DOC,
    CLI_CMD_CHECK,
    CLI_CMD_BUILD,
    CLI_CMD_RUN,
    CLI_CMD_TEST,
    CLI_CMD_CLEAN,
    CLI_CMD_VERSION,
    CLI_CMD_HELP,
} CliCommand;

typedef enum CliDiagFormat {
    CLI_DIAG_FORMAT_TEXT = 0,
    CLI_DIAG_FORMAT_JSONL = 1,
} CliDiagFormat;

typedef enum CliColorMode {
    CLI_COLOR_AUTO = 0,
    CLI_COLOR_ALWAYS = 1,
    CLI_COLOR_NEVER = 2,
} CliColorMode;

typedef struct CliOptions {
    CliCommand command;
    CliCommand help_target;        /* Used when command == CLI_CMD_HELP */
    const char *project_path;      /* NULL => "." */
    const char *target_str;        /* NULL => host default */
    const char *core_dir;          /* NULL => auto */
    const char *sysroot_dir;       /* NULL => auto */
    const char *repo_dir;          /* NULL => auto */
    ProjectBuildMode mode;         /* Default DEBUG */
    bool emit_static_lib;          /* --static */
    IrEmitFlags emit_flags;        /* --emit bitmask (0 = none) */
    CliDiagFormat diag_format;     /* Default TEXT */
    CliColorMode color_mode;       /* Default AUTO */
    const char *const *run_args;   /* Passthrough args after "--" */
    size_t run_arg_count;
    const char *test_filter;       /* ae test --filter <substr> */
    bool test_list;                /* ae test --list */
    bool test_isolate;             /* ae test --isolate */
    bool test_nocapture;           /* ae test --nocapture */
    uint32_t test_jobs;            /* ae test -j/--jobs <N> (default 1) */
    uint64_t test_timeout_ms;      /* ae test --timeout <ms> (default 0) */
} CliOptions;

typedef struct CliEnv {
    const char *exe_path;          /* Resolved path of ae executable */
    const char *cwd;               /* Current working directory */
    const char *env_ae_home;    /* getenv("AE_HOME"), may be NULL */
    const char *env_no_color;      /* getenv("NO_COLOR"), may be NULL */
    bool stderr_is_tty;
    FILE *out_stream;              /* stdout in production, capture FILE* in tests */
    FILE *err_stream;              /* stderr in production, capture FILE* in tests */
} CliEnv;

int ae_cli_run_with_env(int argc, const char *const *argv, const CliEnv *env);
```

### 2.2 `DRIVER` 与 `LINK` 阶段诊断编码

与 [common/diagnostic.h](../common/include/ae/common/diagnostic.h) 中的 `DIAGNOSTIC_STAGE_DRIVER` 和 `DIAGNOSTIC_STAGE_LINK` 严格对接：

| 阶段 | 编码 | 枚举名 | 触发场景 |
| --- | --- | --- | --- |
| `DRIVER` | `1` | `CLI_ERROR_INVALID_ARGS` | 缺失/未知子命令、未知选项、缺失选项值、重复选项、非法枚举、`--static` 用于有 `@entry` 项目 |
| `DRIVER` | `2` | `CLI_ERROR_UNSUPPORTED_TARGET` | `--target` 格式非法或不在 14 组受支持三元组内 |
| `DRIVER` | `3` | `CLI_ERROR_CORE_NOT_FOUND` | 无法找到含 `project.ae.toml` 的有效 `core` 目录 |
| `DRIVER` | `4` | `CLI_ERROR_IO_FAILED` | 读取 `.ae` / `[embeds]` 文件、创建输出目录、写入产物或部署文件失败 |
| `DRIVER` | `5` | `CLI_ERROR_NOT_RUNNABLE` | `ae run` 遇到无 `@entry` 库项目，或 `--target` 与当前宿主机不兼容 |
| `DRIVER` | `6` | `CLI_ERROR_RUN_FAILED` | 启动或等待目标子进程失败 |
| `DRIVER` | `7` | `CLI_ERROR_CLEAN_FAILED` | `ae clean` 目标校验失败或删除目录失败 |
| `DRIVER` | `8` | `CLI_ERROR_DEPLOY_CONFLICT` | 入口最终产物（含 Windows MSVC 导入库）与 `[copy_to_output]` 目标冲突，或目标越界逃逸 |
| `DRIVER` | `9` | `CLI_ERROR_ARTIFACT_NAME_CONFLICT` | `deps/` 依赖静态库或入口产物命名冲突无法消解 |
| `DRIVER` | `10` | `CLI_ERROR_INIT_FAILED` | `ae init` 目标路径冲突或初始化失败 |
| `DRIVER` | `20` | `CLI_WARN_MISPLACED_DOC` | `ae doc` 发现位于非顶层声明位置或行尾的错位 `///` 文档注释（`warning`） |
| `DRIVER` | `21` | `CLI_WARN_DANGLING_DOC` | `ae doc` 发现未紧邻贴附任何顶层声明的悬空 `///` 文档注释（`warning`） |
| `LINK` | `100` | `CLI_ERROR_TOOL_NOT_FOUND` | 目标平台所需归档器或链接器未找到 |
| `LINK` | `102` | `CLI_ERROR_ARCHIVE_FAILED` | 静态库归档失败（进程内归档或外部归档器返回错误） |
| `LINK` | `103` | `CLI_ERROR_LINK_FAILED` | 链接器返回非零退出码（转发关键链接错误输出） |
| `LINK` | `104` | `CLI_ERROR_SYSROOT_NOT_FOUND` | 目标平台所需开源 sysroot（`$AE_HOME/sysroot/<target>/`）或本机 MSVC/WinSDK 缺失 |

---

## 3. 参数解析、目标校验与 `AE_HOME` 定位

### 3.1 命令行解析规则（`src/cli_args.c`）

1. 无参数（`argc <= 1`）：向 `err_stream` 输出简明用法并返回 `1`。
2. 顶层拦截：`argv[1]` 为 `-h`/`--help` 转 `CLI_CMD_HELP`，为 `--version` 转 `CLI_CMD_VERSION`。
3. 子命令识别：仅接受 `init`、`fmt`、`doc`、`check`、`build`、`run`、`test`、`clean`、`version`、`help`；未知子命令报 `CLI_ERROR_INVALID_ARGS`。
4. 选项扫描：
   - 遇到独立 `--` 立即停止选项解析，仅 `run` 允许其后携带透传参数（其余子命令在 `--` 后出现多余参数报 `CLI_ERROR_INVALID_ARGS`）；
   - 长选项统一支持 `--opt val` 与 `--opt=val`；每个选项严格检查子命令白名单与重复标志（仅 `--emit` 允许逗号列表或多次追加并做位或合并，禁止空项与未知项）；
   - 任意子命令内出现 `-h`/`--help` 立即切换为打印该子命令帮助并返回 `0`。

### 3.2 目标解析与宿主机运行兼容判定（`src/cli_env.c`）

- 编译期宏确定宿主机默认三元组（`AE_HOST_TARGET_OS`/`ARCH`/`ABI`）：
  - Windows：`windows-x86_64-gnu` / `windows-x86-gnu` / `windows-aarch64-gnu`（默认使用内置 MinGW-w64 UCRT sysroot，零 VS/WinSDK 依赖开箱可用；`--target windows-*-msvc` 仍完整支持）；
  - Linux：`linux-{x86,x86_64,aarch64}-{gnu|musl}`；
  - macOS：`macos-{x86_64,aarch64}-darwin`。
- `--target` 严格匹配 14 组受支持三元组，同时映射为 `ProjectTarget` 与 `SemanticTarget`。
- **`ae run` 宿主机兼容规则**：仅当 `target.os == host.os` 且（`target.arch == host.arch` 或 Windows x64 宿主机运行 `windows-x86-*`）时判定可运行；否则在调用 `project` 前立即报 `CLI_ERROR_NOT_RUNNABLE`。

### 3.3 `AE_HOME`、`core`、`sysroot` 与 `repo` 解析（`src/cli_env.c`）

1. **`<ae_home>` 推导**：
   - 若 `env->env_ae_home` 非空：规范化为绝对路径；
   - 否则从 `env->exe_path` 取目录 `<exe_dir>`：若 `<exe_dir>/core/project.ae.toml` 存在取 `<exe_dir>`，否则取 `<exe_dir>/..`。
2. **三项目录解析**：
   - `core_dir`：`--core-dir`（规范化绝对路径）优先，否则 `<ae_home>/core`；校验 `<core_dir>/project.ae.toml` 存在且为普通文件，失败报 `CLI_ERROR_CORE_NOT_FOUND` 并打印检查路径；
   - `sysroot_dir`：`--sysroot-dir`（规范化绝对路径）优先，否则 `<ae_home>/sysroot`；链接需要开源 sysroot 的目标时校验 `<sysroot_dir>/<target>/` 存在，缺失报 `CLI_ERROR_SYSROOT_NOT_FOUND`；
   - `repo_dir`：`--repo-dir`（规范化绝对路径）优先，否则 `<ae_home>/repo`（不要求目录预先存在，仅在 `project` 遇到生效 `repo` 依赖时校验）。

---

## 4. 端到端管线编排、分项目归档与部署（`src/cli_pipeline.c`）

### 4.1 `check` / `build` / `run` 统一编排流水线

1. **项目图加载**：
   - 将入口 `-p/--project` 解析为 `project.ae.toml` 路径（目录自动拼接 `/project.ae.toml`）；
   - 调用 `ae_project_load` 加载入口项目与全部有效依赖 DAG（`ProjectGraph`），再单独调用 `ae_project_load` 加载 `core`（确保 `core` 同样校验 `supported_targets`、`sources` 与输入输出隔离，且强制 `core` 不得声明任何有效依赖，也不得与入口 `output_root` 发生输入输出重叠）。
2. **源码与嵌入资源加载 + 语法分析**：
   - 使用单个 `SourceManager` 依次载入 `core` 及 `ProjectGraph.projects` 全部选中 `.ae` 文件，逐文件调用 `ae_syntax_parse`；
   - 同步以二进制模式读取每个项目的全部生效 `[embeds]` 文件原始字节到 `Arena`；
   - 任一 I/O 或语法阶段出现 `error` 时，汇总渲染全部诊断并立即返回 `1`。
3. **语义分析与单态化**：
   - 按固定索引映射组装 `SemanticInput`：
     - `project_id = 0`：`core`（`is_core = true`、`is_entry = false`、`project_key = "core"`，`dependencies` 为空）；
     - `project_id = 1..N`：按 `ProjectGraph.projects` 拓扑序（其中 `project_id = 1` 为入口项目，`is_entry = true`）；每个非 `core` 项目仅传递其在 `ProjectGraph` 中的真实直接依赖（**不得**人为向 `dependencies` 注入 `core` 依赖键——`semantic` 会按语义规范自动挂载 `core` 的公开根声明与子命名空间，不引入 `core::` 前缀）；
     - `project_key` 取确定性 ASCII 标识（如 `entry` 或 `p<id>_<hash16>`，基于项目规范化实际根目录 64 位 FNV-1a 哈希，保证跨项目内部符号混淆零碰撞且与宿主机路径展示解耦）；
   - 调用 `ae_semantic_analyze`；若有错误则渲染全部诊断（含 `warning`/`info`）并返回 `1`。
4. **产物定型与冲突终检**：
   - 若 `cmd == CLI_CMD_RUN && !sem.program->has_entry`：报 `CLI_ERROR_NOT_RUNNABLE`；
   - 若 `opts->emit_static_lib && sem.program->has_entry`：报 `CLI_ERROR_INVALID_ARGS`（`--static` 仅允许用于无 `@entry` 库项目）；
   - 依项目规范文件名表确定最终产物类型（`EXE` / `DYLIB` / `STATIC_LIB`）及主文件名（Windows MSVC `DYLIB` 同时计入保留导入库名 `<output>.lib`）；
   - 遍历 `ProjectGraph.all_copy_mappings`，按目标平台与实际输出文件系统大小写规则检查主产物名（及保留 `.lib` 名）是否与任意部署目标重名或互为路径前缀，冲突时报 `CLI_ERROR_DEPLOY_CONFLICT`；
   - 若 `cmd == CLI_CMD_CHECK`：渲染所有非错误诊断（`warning`/`info`）后返回 `0`（零磁盘写入）。
5. **IR 发射与依赖归档（`build` / `run`）**：
   - 创建 `<output_root>/<target>/<mode>/{out,deps,obj}`；
   - **当产物为 `EXE` 或 `DYLIB` 且为 `debug` 模式时**（分项目发射）：
     - **被依赖项目（`core` 及 `project_id = 2..N`）**：逐项目调用 `ae_ir_emit`（`emit_project_id = id`、`artifact` 与入口产物种类一致以保证 ELF/Mach-O 下入口 `@export` 可见性不被降级、`emit_flags = IR_EMIT_OBJECT`、`emit_entry_wrapper = false`、`emit_trap_runtime = false`、`prune_unreachable = true`、`verify_module = !NDEBUG`），目标文件写入 `obj/dep_<id>.<obj_ext>`，归档至 `deps/<dep_lib_name>`（基名 `<build.output>-<hash16>`，冲突时按拓扑序追加 `-2`/`-3`）；
     - **入口项目（`project_id = 1`）**：调用 `ae_ir_emit`（`emit_project_id = 1`、`artifact` 与产物种类对应、`emit_entry_wrapper = (产物为 EXE)`、`emit_trap_runtime = true`、`emit_flags = IR_EMIT_OBJECT | opts->emit_flags`、`opt_level = IR_OPT_DEFAULT`、`prune_unreachable = true`、`verify_module = !NDEBUG`），将主目标文件写入 `obj/<output>.<obj_ext>`，若指定 `--emit` 则同步写入 `obj/<output>.<ext>`。
   - **当产物为 `STATIC_LIB`（`--static`）或为 `release` 模式时**（全程序单模块发射）：
     - 跳过 `deps/` 拆分归档，直接以 `emit_project_id = SEMANTIC_INVALID_ID`、`prune_unreachable = true` 发射整程序单模块目标文件至 `obj/<output>.<obj_ext>`（同步落盘 `--emit` 产物）；
     - 该模式下所有非 `@export` 内部符号（含依赖项目、`core`、泛型单态化实例及 `@__ae_trap` / 测试钩子）均自动保持 `internal` 链接属性，在 `release` 下由 LLVM O2 直接执行跨项目内联与全程序死代码消除，在 `--static` 下确保最终静态库对 C/C++ 与其他 aelang 宿主自包含且零符号冲突；各项目的外部 `[libraries]` 仍严格按原拓扑顺序送入最终链接器。
6. **最终归档或链接**：
   - 静态库产物（`STATIC_LIB`）：将 `obj/<output>.<obj_ext>` 归档至 `out/<lib_name>`；
   - 可执行文件（`EXE`）或动态链接库（`DYLIB`）：按第 5 节模板调用系统链接器，先输出至同目录临时名，成功后再原子重命名覆盖目标（失败清理临时文件，防止残留损坏产物）。
7. **运行时文件部署与运行**：
   - 遍历 `ProjectGraph.all_copy_mappings`，校验目标路径及其已有父目录实际指向位于 `out/` 内后流式复制文件；
   - 若 `cmd == CLI_CMD_RUN`：以调用者原始 CWD 启动 `out/<exe_name>`，透传 `run_args`，原样返回子进程退出码。

### 4.2 `ae clean` 安全清理流程

1. 仅解析入口项目 `project.ae.toml`，校验 `[build].dir` 合法性及本项目自隔离约束（不因缺失外部 `repo` 或 `core` 阻止清理）；
2. 确认待删目录规范化实际路径严格位于入口项目根目录内且不是项目根目录本身；
3. 若目录不存在直接返回 `0`；存在则深度优先递归删除（遇到目录符号链接仅移除链接本身，绝不跟随删除外部目录）。

---

## 5. 跨平台进程执行与链接器命令模板（`cli_process.c` & `cli_link.c`）

### 5.1 无 Shell 注入的子进程执行（`src/cli_process.c`）

严禁调用 `system()` 或拼接 shell 命令行字符串：

- **Windows**：将 UTF-8 参数数组按 `CommandLineToArgvW` 逆向规则精确引号/反斜杠转义后转为 UTF-16，经 `CreateProcessW` 启动；归档/链接子进程通过匿名管道捕获 `stderr`/`stdout` 供错误摘要转发；`ae run` 直接继承父进程标准句柄与 CWD，等待进程结束并通过 `GetExitCodeProcess` 返回退出码。
- **Linux / macOS**：通过 `fork` + `execvp`（或 `posix_spawn`）直接传递 `argv[]`；`waitpid` 返回 `WIFEXITED` 时取 `WEXITSTATUS`，`WIFSIGNALED` 时映射为 `128 + WTERMSIG`。

### 5.2 归档器与链接器执行模式（零 `clang` 依赖）

`cli_link.c` 完全移除对外部 `clang` / `gcc` / `cc` 驱动器的依赖，统一按目标平台直接构造 LLD 参数列表：

1. **静态发行版（`ae_ir_has_embedded_archive()` / `ae_ir_has_embedded_lld()` 为 `true`）**：直接于进程内调用 `ae_ir_write_archive` 与 `ae_ir_lld_link` 完成归档与最终链接，不启动任何外部子进程；
2. **动态 LLVM 开发构建回退**：按 `<exe_dir>` → `<ae_home>/bin` → 系统 `PATH` 顺序检索独立 `lld` 家族可执行文件（`ld.lld` / `lld-link` / `ld64.lld` / `lld -flavor <flavor>`）与归档器（`llvm-ar` / `ar` / `llvm-lib` / `lib.exe`），复用与内置 LLD 完全一致的参数列表执行。

### 5.3 归档与直接 LLD 链接参数模板（`src/cli_link.c`）

以下记 `<ordered_inputs>` 为严格按拓扑序展开的输入序列：对每个入图项目 `p`（入口项目 → 各被依赖项目 → `core`），先放入 `p` 的 `.o`/`.obj` 或 `deps/` 静态库，再按 `select` 声明顺序放入 `p` 生效的 `[libraries]` 映射参数；`<sr>` 表示 `<sysroot_dir>/<target>`。

1. **静态库归档**：
   - `windows-*-msvc`：`ae_ir_write_archive(..., IR_ARCHIVE_COFF)`（开发回退 `llvm-lib` / `lld-link /lib` / `lib.exe`）；
   - `macos-*-darwin`：`ae_ir_write_archive(..., IR_ARCHIVE_DARWIN)`（开发回退 `llvm-ar` / `ar`）；
   - `linux-*-*` / `windows-*-gnu`：`ae_ir_write_archive(..., IR_ARCHIVE_GNU)`（开发回退 `llvm-ar` / `ar`）。
2. **`windows-*-gnu`（`IR_LLD_FLAVOR_MINGW`，MinGW-w64 UCRT sysroot）**：
   - 架构仿真：`-m i386pep`（`x86_64`）/ `-m i386pe`（`x86`）/ `-m arm64pe`（`aarch64`），`-L <sr>`，`--gc-sections`；
   - 可执行文件：`--subsystem <console|windows>` `<sr>/crt2.o` `<ordered_inputs>` `--start-group -lmingw32 -lmingwex -lmoldname -lucrtbase -lkernel32 <sr>/libclang_rt.builtins.a --end-group -o <out_exe>`；
   - 动态链接库：`-shared -e _DllMainCRTStartup`（x86_64/aarch64）或 `-e __DllMainCRTStartup@12`（x86）`<sr>/dllcrt2.o` `<ordered_inputs>` `--start-group -lmingw32 -lmingwex -lmoldname -lucrtbase -lkernel32 <sr>/libclang_rt.builtins.a --end-group -o <out_dll>`。
3. **`windows-*-msvc`（`IR_LLD_FLAVOR_COFF`，`lld-link`）**：
   - 库路径探测顺序：`AE_MSVC_SYSROOT` → `LIB` 环境变量 → Windows 注册表/标准路径自动探测 Visual Studio（BuildTools/Community/Professional/Enterprise）`VC\Tools\MSVC\<ver>\lib\<arch>` 与 Windows Kits `um\<arch>` + `ucrt\<arch>`（全部缺失时报 `CLI_ERROR_SYSROOT_NOT_FOUND`）；
   - 参数：`/NOLOGO /MACHINE:<X64|X86|ARM64> /OPT:REF` `/LIBPATH:...` `<ordered_inputs>` `kernel32.lib /DEFAULTLIB:libcmt /DEFAULTLIB:oldnames /OUT:<out>`；可执行文件附 `/SUBSYSTEM:CONSOLE` 或 `/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup`；动态库附 `/DLL` 与 `/IMPLIB:<out_lib>`（有导出）或 `/NOIMPLIB`（无导出）。
4. **`linux-*-musl`（`IR_LLD_FLAVOR_ELF`，静态链接 musl 1.2.5 sysroot）**：
   - 架构仿真：`-m elf_x86_64` / `-m elf_i386` / `-m aarch64linux`，`-L <sr>`，`--gc-sections`；
   - 可执行文件：`-static` `<sr>/crt1.o` `<sr>/crti.o` `<ordered_inputs>` `--start-group -lc <sr>/libclang_rt.builtins.a --end-group` `<sr>/crtn.o` `-o <out_exe>`；
   - 动态链接库：`-shared -soname lib<output>.so -rpath $ORIGIN` `<sr>/crti.o` `<ordered_inputs>` `--start-group -lc <sr>/libclang_rt.builtins.a --end-group` `<sr>/crtn.o` `-o <out_so>`。
5. **`linux-*-gnu`（`IR_LLD_FLAVOR_ELF`，动态链接 glibc 2.28 桩 DSO sysroot）**：
   - 动态链接器：`/lib64/ld-linux-x86-64.so.2` / `/lib/ld-linux.so.2` / `/lib/ld-linux-aarch64.so.1`；`-L <sr>`，`-rpath $ORIGIN`，`--eh-frame-hdr`，`--gc-sections`；
   - 可执行文件：`-pie -dynamic-linker <interp>` `<sr>/Scrt1.o` `<sr>/crti.o` `<ordered_inputs>` `-lc <sr>/libclang_rt.builtins.a` `<sr>/crtn.o` `-o <out_exe>`；
   - 动态链接库：`-shared -soname lib<output>.so` `<sr>/crti.o` `<ordered_inputs>` `-lc <sr>/libclang_rt.builtins.a` `<sr>/crtn.o` `-o <out_so>`。
6. **`macos-*-darwin`（`IR_LLD_FLAVOR_DARWIN`，`libSystem.tbd` sysroot）**：
   - 通用：`-arch <arm64|x86_64>` `-platform_version macos <11.0.0|10.15.0> <11.0.0|10.15.0>` `-syslibroot <sr>` `-L <sr>/usr/lib` `-rpath @loader_path` `-dead_strip`；
   - 可执行文件：`<ordered_inputs>` `-lSystem <sr>/libclang_rt.builtins.a -o <out_exe>`；
   - 动态链接库：`-dylib -install_name @rpath/lib<output>.dylib` `<ordered_inputs>` `-lSystem <sr>/libclang_rt.builtins.a -o <out_dylib>`。

---

## 6. 诊断渲染实现（`src/cli_diag.c`）

- **颜色开关判定**：仅当 `diag_format == CLI_DIAG_FORMAT_TEXT` 且满足（`color_mode == ALWAYS`，或 `color_mode == AUTO && env->stderr_is_tty && (env->env_no_color == NULL || env->env_no_color[0] == '\0')`）时输出 ANSI 颜色码（`error` 亮红、`warning` 亮黄、`info` 亮青）。
- **可移植路径展示**：维护 `const Source * -> display_path` 映射表：入口项目源码显示逻辑相对路径（如 `src/main.ae`），依赖项目源码显示 `<dep_key>:<rel_path>`，配置文件显示相对或规范路径。
- **`text` 源码摘录**：调用 `ae_source_get_location` 计算 1-based 行号与 UTF-8 字节列号；定位所在行完整内容（剔除 `\r`/`\n`），按 `span.begin..span.end` 在当前行内的截断范围绘制 `^~~~` 标尺（单点或空 span 绘制单个 `^`；行内制表符在标尺行同样输出 `\t` 以保持视觉对齐）。
- **`jsonl` 输出**：手工执行 RFC 8259 字符串转义（`\"`、`\\`、`\b`、`\f`、`\n`、`\r`、`\t` 及 `< 0x20` 控制字符 `\u00xx`），每条诊断输出固定键序单行 JSON 对象并换行，绝不混入非 JSON 文本。

---

## 7. 源码组织与黑盒验收用例

### 7.1 目录布局

```text
compiler/cli/
├── CMakeLists.txt           # ae_cli_core + ae_cli (OUTPUT_NAME ae) + test_ae_cli
├── src/
│   ├── cli_internal.h       # 内部类型、CliEnv、诊断编码与子模块原型
│   ├── cli_args.c           # 命令行解析、帮助文本与选项校验
│   ├── cli_env.c            # AE_HOME / core / repo 与目标平台定位
│   ├── cli_diag.c           # text / jsonl 诊断渲染与 ANSI 颜色控制
│   ├── cli_process.c        # 跨平台无 shell 子进程执行、独立 stdout/stderr 捕获与超时强杀
│   ├── cli_link.c           # 内嵌 ArchiveWriter/LLD 与三平台直接链接参数构造
│   ├── cli_init.c           # ae init 名称校验/派生、冲突预检与最小项目脚手架生成
│   ├── cli_fmt.c            # ae fmt 单文件/目录/项目递归发现、--check 校验与 --stdin 管道
│   ├── cli_test.c           # ae test 过滤、--list、批跑断点续跑、子进程隔离并行调度与报告渲染
│   ├── cli_pipeline.c       # init / fmt / check / build / run / test / clean / version 端到端编排
│   └── main.c               # 极薄入口：填充真实 CliEnv 并转调 ae_cli_run_with_env
└── tests/
    └── test_cli.c           # Unity 黑盒单元测试与端到端编译/链接/运行验收套件
```

### 7.2 黑盒验收用例

所有用例在 `debug`、`release`、`asan` 预设下全部通过（含真实构建、链接并运行生成的宿主机原生可执行文件与动态库）：

| 用例编号 | 覆盖场景与输入 | 预期结果 |
| --- | --- | --- |
| `CLI-ARGS-01` | 无参、未知子命令、未知选项、重复选项、`--mode` 非法值、非法 `--target`、`--static` 与有 `@entry` 冲突、`--` 参数透传、`-h`/`--help`/`--version` | 合法查询返回 `0` 并写 `stdout`；非法组合一律返回 `1` 并输出 `DRIVER-0001`/`0002` 至 `stderr` |
| `CLI-ENV-01` | `AE_HOME` 定位、`--core-dir`/`--repo-dir` 覆写优先级、未设 `AE_HOME` 时按 `<exe_dir>/..` 回退、缺失 `core` 报错、`ae version` 输出校验 | 路径解析顺序 100% 符合工具链规范；缺失 `core` 报 `DRIVER-0003` |
| `CLI-DIAG-01` | `text` 格式源码摘录与 `^~~~` 标尺、`--color=always/never/auto` 与 `NO_COLOR` 联动、`--diag-format=jsonl` 含特殊字符转义与无位置诊断 `path: null`、仅 `warning`/`info` 返回 `0` | `stderr` 文本与 JSONL 结构精确匹配规范，`stdout` 保持纯净 |
| `CLI-INIT-01` | `ae init` 应用模板与 `--lib` 库模板（含 `init -> check -> build -> run/test` 闭环）、当前目录 `.`、显式与非法 `--name`、非法目录名自动回退、部分文件冲突零写入保护 | 脚手架开箱通过构建与测试（含 `ae/testing`）；冲突报 `DRIVER-0010` 且不改写磁盘 |
| `CLI-FMT-01` | `ae fmt` 单文件/目录递归/无参项目模式、`--check`（未格式化返回 `1`、已格式化返回 `0`）、`--stdin`、幂等性、语法错误不破坏原文件并返回 `PARSE` 诊断 | 输出 100% 符合标准格式，非法语法不修改原文件 |
| `CLI-DOC-01` | `ae doc` 多命名空间（含 `doc`/`index` 零冲突）、`src/doc.md` 概览与严禁读取 `[project]` 元信息、私有字段隐藏与 `--internal`、`@test` 排除、标题降级（保护代码块内 `#`）、错位/悬空 `///` 告警（`text`/`jsonl`/`--check`）、跨平台条件文档与真实 `core` 冒烟 | 输出严格符合扁平 `doc.md` + `<ns>.doc.md` 布局与可见性规则，无磁盘越界写入 |
| `CLI-CHECK-01` | `ae check` 验证合法项目、语法/语义错误定位、入口产物名（含 Windows MSVC `.lib`）与 `[copy_to_output]` 冲突终检 | 零目录创建、零文件写入，冲突报 `DRIVER-0008` 并退出 `1` |
| `CLI-E2E-01` | 端到端 `ae build` + `ae run`：多项目依赖（含 `deps/<output>-<hash16>` 隔离归档）、`[embeds]` 静态嵌入、`[copy_to_output]` 部署、`--emit ir,bc,obj,asm` 落盘 `obj/`、`--mode debug` 与 `--mode release` | 产物与部署文件落位精确，运行原生可执行文件并正确校验输出与退出码 `0` |
| `CLI-E2E-02` | 运行期 `trap` 端到端验证（`debug` 与 `release` 均测）：显式 `trap("msg")` 与自动除零/越界检查触发 `__ae_trap` | 两种模式下均向 `stderr` 输出精确诊断消息（含 `@location`），并以非零退出码立即中止（`ae run` 透传非零退出码） |
| `CLI-E2E-03` | 库产物构建：无 `@entry` 项目默认构建动态库（Windows `.dll` + 有导出 `.lib` / 无导出无 `.lib`，Linux `.so`，macOS `.dylib`）以及 `--static` 静态库；`ae run` 对库项目与不兼容交叉目标拒绝执行 | 动态库/静态库产出与符号导出隔离正确；`ae run` 返回 `1` 并报 `DRIVER-0005` |
| `CLI-E2E-04` | 宿主机动态库加载与 `windows_subsystem = "gui"` 链接：`[libraries]` + `[copy_to_output]` 联合构建运行期动态库调用项目；Windows 下 `gui` 子系统可执行文件链接验证 | 无需外部路径变量即可直接运行加载同目录动态库；`gui` 产物链接成功 |
| `CLI-E2E-05` | 跨平台无外部编译器交叉编译矩阵：单次调用验证 `linux-x86_64-musl`、`linux-x86_64-gnu`、`windows-x86_64-gnu`、`macos-aarch64-darwin` 产物魔数（ELF / PE / Mach-O）与缺失 sysroot 报 `LINK-0104` | 四大目标均成功生成对应原生可执行文件，缺失 sysroot 明确报 `LINK-0104` |
| `CLI-TEST-01` | `ae test` 端到端矩阵：普通构建忽略内联 `@test` 与 `when = { test = true }` 依赖、`--list`（含跨目标）、`--filter`、`--nocapture`、`test/` 文件部署、默认批跑遇 `expect`/`assert`/`trap` 精准归因并自动续跑、`@expect_trap`（通过/消息不匹配/未 trap/命中 `assert` 判失败）、`--isolate -j 3`、`--timeout` 死循环强杀与零用例项目 | 全部通过且 `text`/`jsonl` 报告与退出码严格符合测试框架规范 |
| `CLI-CLEAN-01` | `ae clean` 清理已存在与不存在的 `build.dir`，验证配置非法/目录隔离违背时拒绝删除且不伤及项目外或源码目录 | 合法目录彻底清理并返回 `0`；不存在返回 `0`；非法路径报错并返回 `1` |
