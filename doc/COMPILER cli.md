# COMPILER cli

> 适用规范：[SOLID-LANG 工具链规范 0.1.1](./SOLID-LANG%20工具链.md)、[SOLID-LANG 项目规范 0.1.1](./SOLID-LANG%20项目规范.md)、[SOLID-LANG 语义规范 0.1.1](./SOLID-LANG%20语义规范.md)、[COMPILER overview](./COMPILER%20overview.md)
> 文档性质：命令行驱动（`cli`）与最小目标运行时（`runtime`）实现指南与验收契约

本工程文档规定 **`compiler/runtime`**（目标运行时 `solid_rt`）与 **`compiler/cli`**（统一命令行入口 `solid`）的模块边界、内部可测分层、管线编排、外部归档器与链接器调用模板、诊断渲染与端到端黑盒验收契约。

---

## 1. 模块划分、CMake 目标与依赖约束

遵循 [COMPILER overview](./COMPILER%20overview.md) 第 3–4 节的架构红线，命令行驱动与目标运行时分置两个独立子目录，不拆分顶层 `driver` 模块：

| 子目录 | CMake Target | 类型 | 允许依赖 | 产物定位与职责 |
| --- | --- | --- | --- | --- |
| `compiler/runtime` | `solid_rt` | `STATIC` | **无**（零内部依赖、零 `vendor/`、零 Sanitizer） | 编译为纯目标平台最小运行时，输出至 `<build>/lib/<host_target>/solid_rt.lib`（Windows MSVC）或 `libsolid_rt.a`（其余目标） |
| `compiler/cli` | `solid_cli_core` | `STATIC`（内部） | `solid_common`、`solid_project`、`solid_syntax`、`solid_semantic`、`solid_ir` | 封装命令行解析、`SOLID_HOME` 定位、管线编排、归档/链接器调度、部署与诊断渲染，供黑盒单测直接调用 |
| `compiler/cli` | `solid_cli` | `EXECUTABLE`（输出名 `solid`） | `solid_cli_core` | 极薄命令行外壳（仅 `main.c`），输出至 `<build>/bin/solid(.exe)`；Windows 下自动在同目录复制 `LLVM-C.dll` |

关键隔离要求：

- **`solid_rt` 严禁继承宿主机 Sanitizer 与调试 CRT**：`compiler/runtime/CMakeLists.txt` 独立配置 C17 警告选项，**不得**链接 `solid_build_options`（避免在 `asan` 预设下混入 `-fsanitize=address,undefined` 符号导致链接用户 SOLID 产物失败），且不调用任何 C 标准库函数（不引入 `msvcrt`/`msvcrtd`/`libcmt` 依赖冲突）。
- **构建树即便携 `$SOLID_HOME`**：将 `solid(.exe)` 输出至 `<build>/bin/`、`solid_rt` 输出至 `<build>/lib/<host_target>/`，测试或开发期仅需指向仓库 `core/`（或设置 `SOLID_HOME`）即可完成完整端到端链接与运行。
- **零全局可变业务状态**：`solid_cli_core` 所有外部环境依赖（`exe_path`、`cwd`、`SOLID_HOME`、`NO_COLOR`、`stderr_is_tty`、输出流）通过 `CliEnv` 结构体显式注入，保证单元测试无环境变量污染且可确定性覆盖所有边界条件。

---

## 2. 最小目标运行时设计（`compiler/runtime`）

`compiler/runtime/src/solid_rt.c` 仅提供语义规范与工具链规范要求的极简底层符号，严禁堆分配、严禁 `stdio` 缓冲锁、严禁写入 `.init_array`/`.fini_array`/`.CRT$XCU`：

### 2.1 `__solid_trap` 实现契约

```c
#if defined(_WIN32)
__declspec(noreturn)
#else
__attribute__((noreturn, visibility("hidden")))
#endif
void __solid_trap(const uint8_t *msg_ptr, size_t msg_len);
```

- **Windows 目标**：
  1. 调用 `GetStdHandle(STD_ERROR_HANDLE)`；若句柄有效（非 `NULL` 且非 `INVALID_HANDLE_VALUE`），循环调用 `WriteFile` 将 `msg_ptr[0..msg_len)` 全部原始字节（允许包含 `\0` 字节）写出，随后额外写出单字节 `'\n'`；
  2. 忽略任意写入失败（如无控制台的 GUI 子系统或已关闭管道），不得因此阻塞或跳过中止；
  3. 调用 `TerminateProcess(GetCurrentProcess(), 134u)` 立即终止进程（零堆分配、不执行 `atexit`/C++ 析构、不展开栈、不触发 Windows Error Reporting 弹窗挂起，返回统一异常退出码 `134`）。
- **Linux / macOS 目标**：
  1. 循环调用 `write(2, ...)` 处理 `EINTR` 与部分写，输出 `msg_ptr[0..msg_len)` 原始字节后追加 `'\n'`（输出失败忽略）；
  2. 调用 `_exit(134)` 或 `raise(SIGABRT)` + `_exit(134)` 立即终止（零堆分配、不运行 `atexit`、不展开栈）。
- **导出隔离**：ELF/Mach-O 使用 `visibility("hidden")`，Windows 不加 `dllexport`；动态链接库链接 `solid_rt` 后绝不向对外导出表暴露 `__solid_trap`。

### 2.2 CMake 目标三元组目录映射

`compiler/runtime/CMakeLists.txt` 在配置期按当前目标编译平台推导 `<host_target>`（例如 `windows-x86_64-msvc`、`linux-x86_64-gnu`、`macos-aarch64-darwin`），设置 `ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/${SOLID_HOST_TARGET}"` 与 `OUTPUT_NAME "solid_rt"`，并在 `solid_cli` 构建时确保 `solid_rt` 作为构建依赖先行就绪。

---

## 3. `cli` 内部架构、数据结构与诊断编码

### 3.1 内部头文件契约（`src/cli_internal.h`）

```c
typedef enum CliCommand {
    CLI_CMD_NONE = 0,
    CLI_CMD_CHECK,
    CLI_CMD_BUILD,
    CLI_CMD_RUN,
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
    const char *repo_dir;          /* NULL => auto */
    ProjectBuildMode mode;         /* Default DEBUG */
    bool emit_static_lib;          /* --static */
    IrEmitFlags emit_flags;        /* --emit bitmask (0 = none) */
    CliDiagFormat diag_format;     /* Default TEXT */
    CliColorMode color_mode;       /* Default AUTO */
    const char *const *run_args;   /* Passthrough args after "--" */
    size_t run_arg_count;
} CliOptions;

typedef struct CliEnv {
    const char *exe_path;          /* Resolved path of solid executable */
    const char *cwd;               /* Current working directory */
    const char *env_solid_home;    /* getenv("SOLID_HOME"), may be NULL */
    const char *env_no_color;      /* getenv("NO_COLOR"), may be NULL */
    bool stderr_is_tty;
    FILE *out_stream;              /* stdout in production, capture FILE* in tests */
    FILE *err_stream;              /* stderr in production, capture FILE* in tests */
} CliEnv;

int solid_cli_run_with_env(int argc, const char *const *argv, const CliEnv *env);
```

### 3.2 `DRIVER` 与 `LINK` 阶段诊断编码

与 [common/diagnostic.h](file:///D:/Workspace/solid-lang/compiler/common/include/solid/common/diagnostic.h) 中的 `DIAGNOSTIC_STAGE_DRIVER` 和 `DIAGNOSTIC_STAGE_LINK` 严格对接：

| 阶段 | 编码 | 枚举名 | 触发场景 |
| --- | --- | --- | --- |
| `DRIVER` | `1` | `CLI_ERROR_INVALID_ARGS` | 缺失/未知子命令、未知选项、缺失选项值、重复选项、非法枚举、`--static` 用于有 `@entry` 项目 |
| `DRIVER` | `2` | `CLI_ERROR_UNSUPPORTED_TARGET` | `--target` 格式非法或不在 14 组受支持三元组内 |
| `DRIVER` | `3` | `CLI_ERROR_CORE_NOT_FOUND` | 无法找到含 `project.solid.toml` 的有效 `core` 目录 |
| `DRIVER` | `4` | `CLI_ERROR_IO_FAILED` | 读取 `.sl` / `[embeds]` 文件、创建输出目录、写入产物或部署文件失败 |
| `DRIVER` | `5` | `CLI_ERROR_NOT_RUNNABLE` | `solid run` 遇到无 `@entry` 库项目，或 `--target` 与当前宿主机不兼容 |
| `DRIVER` | `6` | `CLI_ERROR_RUN_FAILED` | 启动或等待目标子进程失败 |
| `DRIVER` | `7` | `CLI_ERROR_CLEAN_FAILED` | `solid clean` 目标校验失败或删除目录失败 |
| `DRIVER` | `8` | `CLI_ERROR_DEPLOY_CONFLICT` | 入口最终产物（含 Windows MSVC 导入库）与 `[copy_to_output]` 目标冲突，或目标越界逃逸 |
| `DRIVER` | `9` | `CLI_ERROR_ARTIFACT_NAME_CONFLICT` | `deps/` 依赖静态库或入口产物命名冲突无法消解 |
| `LINK` | `100` | `CLI_ERROR_TOOL_NOT_FOUND` | 目标平台所需归档器或链接器未找到 |
| `LINK` | `101` | `CLI_ERROR_RUNTIME_NOT_FOUND` | 缺失目标平台运行时 `<solid_home>/lib/<target>/solid_rt.*` |
| `LINK` | `102` | `CLI_ERROR_ARCHIVE_FAILED` | 静态库归档工具返回非零退出码 |
| `LINK` | `103` | `CLI_ERROR_LINK_FAILED` | 外部链接器返回非零退出码（转发关键链接错误输出） |

---

## 4. 参数解析、目标校验与 `SOLID_HOME` 定位

### 4.1 命令行解析规则（`src/cli_args.c`）

1. 无参数（`argc <= 1`）：向 `err_stream` 输出简明用法并返回 `1`。
2. 顶层拦截：`argv[1]` 为 `-h`/`--help` 转 `CLI_CMD_HELP`，为 `--version` 转 `CLI_CMD_VERSION`。
3. 子命令识别：仅接受 `check`、`build`、`run`、`clean`、`version`、`help`；未知子命令报 `CLI_ERROR_INVALID_ARGS`。
4. 选项扫描：
   - 遇到独立 `--` 立即停止选项解析，仅 `run` 允许其后携带透传参数（其余子命令在 `--` 后出现多余参数报 `CLI_ERROR_INVALID_ARGS`）；
   - 长选项统一支持 `--opt val` 与 `--opt=val`；每个选项严格检查子命令白名单与重复标志（仅 `--emit` 允许逗号列表或多次追加并做位或合并，禁止空项与未知项）；
   - 任意子命令内出现 `-h`/`--help` 立即切换为打印该子命令帮助并返回 `0`。

### 4.2 目标解析与宿主机运行兼容判定（`src/cli_env.c`）

- 编译期宏确定宿主机默认三元组（`SOLID_HOST_TARGET_OS`/`ARCH`/`ABI`）：
  - Windows x64 → `windows-x86_64-msvc`（MinGW 构建时 `gnu`）；x86 → `windows-x86-msvc`；ARM64 → `windows-aarch64-msvc`；
  - Linux → `linux-{x86,x86_64,aarch64}-{gnu|musl}`；
  - macOS → `macos-{x86_64,aarch64}-darwin`。
- `--target` 严格匹配 14 组受支持三元组，同时映射为 `ProjectTarget` 与 `SemanticTarget`。
- **`solid run` 宿主机兼容规则**：仅当 `target.os == host.os` 且（`target.arch == host.arch` 或 Windows x64 宿主机运行 `windows-x86-*`）时判定可运行；否则在调用 `project` 前立即报 `CLI_ERROR_NOT_RUNNABLE`。

### 4.3 `SOLID_HOME`、`core`、`lib` 与 `repo` 解析（`src/cli_env.c`）

1. **`<solid_home>` 推导**：
   - 若 `env->env_solid_home` 非空：规范化为绝对路径；
   - 否则从 `env->exe_path` 取目录 `<exe_dir>`：若 `<exe_dir>/core/project.solid.toml` 存在取 `<exe_dir>`，否则取 `<exe_dir>/..`。
2. **三项目录解析**：
   - `core_dir`：`--core-dir`（规范化绝对路径）优先，否则 `<solid_home>/core`；校验 `<core_dir>/project.solid.toml` 存在且为普通文件，失败报 `CLI_ERROR_CORE_NOT_FOUND` 并打印检查路径；
   - `runtime_dir`：`<solid_home>/lib/<target_triple>`（在链接阶段查找 `solid_rt.lib` 或 `libsolid_rt.a`）；
   - `repo_dir`：`--repo-dir`（规范化绝对路径）优先，否则 `<solid_home>/repo`（不要求目录预先存在，仅在 `project` 遇到生效 `repo` 依赖时校验）。

---

## 5. 端到端管线编排、分项目归档与部署（`src/cli_pipeline.c`）

### 5.1 `check` / `build` / `run` 统一编排流水线

1. **项目图加载**：
   - 将入口 `-p/--project` 解析为 `project.solid.toml` 路径（目录自动拼接 `/project.solid.toml`）；
   - 调用 `solid_project_load` 加载入口项目与全部有效依赖 DAG（`ProjectGraph`），再单独调用 `solid_project_load` 加载 `core`（确保 `core` 同样校验 `supported_targets`、`sources` 与输入输出隔离，且强制 `core` 不得声明任何有效依赖，也不得与入口 `output_root` 发生输入输出重叠）。
2. **源码与嵌入资源加载 + 语法分析**：
   - 使用单个 `SourceManager` 依次载入 `core` 及 `ProjectGraph.projects` 全部选中 `.sl` 文件，逐文件调用 `solid_syntax_parse`；
   - 同步以二进制模式读取每个项目的全部生效 `[embeds]` 文件原始字节到 `Arena`；
   - 任一 I/O 或语法阶段出现 `error` 时，汇总渲染全部诊断并立即返回 `1`。
3. **语义分析与单态化**：
   - 按固定索引映射组装 `SemanticInput`：
     - `project_id = 0`：`core`（`is_core = true`、`is_entry = false`、`project_key = "core"`，`dependencies` 为空）；
     - `project_id = 1..N`：按 `ProjectGraph.projects` 拓扑序（其中 `project_id = 1` 为入口项目，`is_entry = true`）；每个非 `core` 项目仅传递其在 `ProjectGraph` 中的真实直接依赖（**不得**人为向 `dependencies` 注入 `core` 依赖键——`semantic` 会按语义规范自动挂载 `core` 的公开根声明与子命名空间，不引入 `core::` 前缀）；
     - `project_key` 取确定性 ASCII 标识（如 `entry` 或 `p<id>_<hash16>`，基于项目规范化实际根目录 64 位 FNV-1a 哈希，保证跨项目内部符号混淆零碰撞且与宿主机路径展示解耦）；
   - 调用 `solid_semantic_analyze`；若有错误则渲染全部诊断（含 `warning`/`info`）并返回 `1`。
4. **产物定型与冲突终检**：
   - 若 `cmd == CLI_CMD_RUN && !sem.program->has_entry`：报 `CLI_ERROR_NOT_RUNNABLE`；
   - 若 `opts->emit_static_lib && sem.program->has_entry`：报 `CLI_ERROR_INVALID_ARGS`（`--static` 仅允许用于无 `@entry` 库项目）；
   - 依项目规范文件名表确定最终产物类型（`EXE` / `DYLIB` / `STATIC_LIB`）及主文件名（Windows MSVC `DYLIB` 同时计入保留导入库名 `<output>.lib`）；
   - 遍历 `ProjectGraph.all_copy_mappings`，按目标平台与实际输出文件系统大小写规则检查主产物名（及保留 `.lib` 名）是否与任意部署目标重名或互为路径前缀，冲突时报 `CLI_ERROR_DEPLOY_CONFLICT`；
   - 若 `cmd == CLI_CMD_CHECK`：渲染所有非错误诊断（`warning`/`info`）后返回 `0`（零磁盘写入）。
5. **IR 发射与依赖归档（`build` / `run`）**：
   - 创建 `<output_root>/<target>/<mode>/{out,deps,obj}`；
   - **当产物为 `EXE` 或 `DYLIB` 时**（分项目发射）：
     - **被依赖项目（`core` 及 `project_id = 2..N`）**：逐项目调用 `solid_ir_emit`（`emit_project_id = id`、`artifact = IR_ARTIFACT_STATIC_LIB`、`emit_flags = IR_EMIT_OBJECT`、`emit_entry_wrapper = false`、`verify_module = true`），目标文件写入 `obj/dep_<id>.<obj_ext>`，归档至 `deps/<dep_lib_name>`（基名 `<build.output>-<hash16>`，冲突时按拓扑序追加 `-2`/`-3`）；
     - **入口项目（`project_id = 1`）**：调用 `solid_ir_emit`（`emit_project_id = 1`、`artifact` 与产物种类对应、`emit_entry_wrapper = (产物为 EXE)`、`emit_flags = IR_EMIT_OBJECT | opts->emit_flags`、`opt_level = IR_OPT_DEFAULT`、`verify_module = true`），将主目标文件写入 `obj/<output>.<obj_ext>`，若指定 `--emit` 则同步写入 `obj/<output>.<ext>`。
   - **当产物为 `STATIC_LIB`（`--static`）时**（全程序自包含单模块发射）：
     - 跳过 `deps/` 拆分归档，直接以 `emit_project_id = SEMANTIC_INVALID_ID`、`artifact = IR_ARTIFACT_STATIC_LIB`、`emit_entry_wrapper = false` 发射单模块目标文件至 `obj/<output>.<obj_ext>`（同步落盘 `--emit` 产物）；
     - 该模式下所有非 `@export` 内部符号（含依赖项目、`core` 及其泛型单态化实例）均自动保持 `internal` 链接属性，确保最终静态库对 C/C++ 与其他 SOLID-LANG 宿主均自包含且零符号冲突。
6. **最终归档或链接**：
   - 静态库产物（`STATIC_LIB`）：将 `obj/<output>.<obj_ext>` 归档至 `out/<lib_name>`（不打包 `solid_rt`）；
   - 可执行文件（`EXE`）或动态链接库（`DYLIB`）：按第 6 节模板调用系统链接器，先输出至同目录临时名，成功后再原子重命名覆盖目标（失败清理临时文件，防止残留损坏产物）。
7. **运行时文件部署与运行**：
   - 遍历 `ProjectGraph.all_copy_mappings`，校验目标路径及其已有父目录实际指向位于 `out/` 内后流式复制文件；
   - 若 `cmd == CLI_CMD_RUN`：以调用者原始 CWD 启动 `out/<exe_name>`，透传 `run_args`，原样返回子进程退出码。

### 5.2 `solid clean` 安全清理流程

1. 仅解析入口项目 `project.solid.toml`，校验 `[build].dir` 合法性及本项目自隔离约束（不因缺失外部 `repo` 或 `core` 阻止清理）；
2. 确认待删目录规范化实际路径严格位于入口项目根目录内且不是项目根目录本身；
3. 若目录不存在直接返回 `0`；存在则深度优先递归删除（遇到目录符号链接仅移除链接本身，绝不跟随删除外部目录）。

---

## 6. 跨平台进程执行与链接器命令模板（`cli_process.c` & `cli_link.c`）

### 6.1 无 Shell 注入的子进程执行（`src/cli_process.c`）

严禁调用 `system()` 或拼接 shell 命令行字符串：

- **Windows**：将 UTF-8 参数数组按 `CommandLineToArgvW` 逆向规则精确引号/反斜杠转义后转为 UTF-16，经 `CreateProcessW` 启动；归档/链接子进程通过匿名管道捕获 `stderr`/`stdout` 供错误摘要转发；`solid run` 直接继承父进程标准句柄与 CWD，等待进程结束并通过 `GetExitCodeProcess` 返回退出码。
- **Linux / macOS**：通过 `fork` + `execvp`（或 `posix_spawn`）直接传递 `argv[]`；`waitpid` 返回 `WIFEXITED` 时取 `WEXITSTATUS`，`WIFSIGNALED` 时映射为 `128 + WTERMSIG`。

### 6.2 工具发现顺序

查找目标外部工具时，严格按以下顺序检索可执行文件（Windows 自动补 `.exe`）：

1. `<exe_dir>`（与 `solid` 同级目录，支持自包含随附 LLVM 工具）；
2. `<solid_home>/bin`；
3. 系统 `PATH` 环境变量。

### 6.3 归档与链接精确命令模板（`src/cli_link.c`）

以下记 `<ordered_inputs>` 为严格按拓扑序展开的输入序列：对每个入图项目 `p`（入口项目 → 各被依赖项目 → `core`），先放入 `p` 的 `.o`/`.obj` 或 `deps/` 静态库，再按 `select` 声明顺序放入 `p` 生效的 `[libraries]` 映射参数。

1. **静态库归档**：
   - `windows-*-msvc`：`llvm-lib /nologo /out:<out_lib> <obj>`（回退 `lld-link /lib /nologo /out:<out_lib> <obj>` → `lib.exe /nologo /out:<out_lib> <obj>`）；
   - `linux-*-*` / `macos-*-darwin` / `windows-*-gnu`：`llvm-ar rcs <out_lib> <obj>`（回退 `ar rcs <out_lib> <obj>`）。
2. **`windows-*-msvc` 链接（优先 `clang --target=<triple> -fuse-ld=lld`，自动定位 MSVC & Windows SDK；无 `clang` 时回退 `lld-link` → `link.exe`）**：
   - 可执行文件：
     - `console`：`clang --target=<triple> -fuse-ld=lld <ordered_inputs> <solid_rt.lib> kernel32.lib -o <out_exe> -Wl,/SUBSYSTEM:CONSOLE`
     - `gui`：`clang --target=<triple> -fuse-ld=lld <ordered_inputs> <solid_rt.lib> kernel32.lib -o <out_exe> -Wl,/SUBSYSTEM:WINDOWS -Wl,/ENTRY:mainCRTStartup`
   - 动态链接库：
     - 存在入口 `@export`：`clang --target=<triple> -fuse-ld=lld -shared <ordered_inputs> <solid_rt.lib> kernel32.lib -o <out_dll> -Wl,/IMPLIB:<out_lib>`
     - 无入口 `@export`：`clang --target=<triple> -fuse-ld=lld -shared <ordered_inputs> <solid_rt.lib> kernel32.lib -o <out_dll> -Wl,/NOIMPLIB`
3. **`windows-*-gnu` 链接（`clang --target=<triple>` → `gcc`）**：
   - 可执行文件：`clang --target=<triple> <ordered_inputs> <libsolid_rt.a> -lkernel32 -o <out_exe> < -mconsole | -mwindows >`
   - 动态链接库：`clang --target=<triple> -shared <ordered_inputs> <libsolid_rt.a> -lkernel32 -o <out_dll>`
4. **`linux-*-*` 链接（`clang --target=<triple>` → `cc`）**：
   - 可执行文件：`clang --target=<triple> <ordered_inputs> <libsolid_rt.a> -Wl,-rpath,$ORIGIN -o <out_exe>`
   - 动态链接库：`clang --target=<triple> -shared -Wl,-soname,lib<output>.so -Wl,-rpath,$ORIGIN <ordered_inputs> <libsolid_rt.a> -o <out_so>`
5. **`macos-*-darwin` 链接（`clang --target=<triple>` → `cc`）**：
   - 可执行文件：`clang --target=<triple> <ordered_inputs> <libsolid_rt.a> -Wl,-rpath,@loader_path -o <out_exe>`
   - 动态链接库：`clang --target=<triple> -dynamiclib -Wl,-install_name,@rpath/lib<output>.dylib -Wl,-rpath,@loader_path <ordered_inputs> <libsolid_rt.a> -o <out_dylib>`

> 在 `windows-*-msvc` 下直接使用 `lld-link`/`link.exe` 回退路径时，将上述 `-Wl,` 内部参数去前缀直传，并补充 `/NOLOGO`、`/DEFAULTLIB:libcmt`、`/DEFAULTLIB:oldnames`。

---

## 7. 诊断渲染实现（`src/cli_diag.c`）

- **颜色开关判定**：仅当 `diag_format == CLI_DIAG_FORMAT_TEXT` 且满足（`color_mode == ALWAYS`，或 `color_mode == AUTO && env->stderr_is_tty && (env->env_no_color == NULL || env->env_no_color[0] == '\0')`）时输出 ANSI 颜色码（`error` 亮红、`warning` 亮黄、`info` 亮青）。
- **可移植路径展示**：维护 `const Source * -> display_path` 映射表：入口项目源码显示逻辑相对路径（如 `src/main.sl`），依赖项目源码显示 `<dep_key>:<rel_path>`，配置文件显示相对或规范路径。
- **`text` 源码摘录**：调用 `solid_source_get_location` 计算 1-based 行号与 UTF-8 字节列号；定位所在行完整内容（剔除 `\r`/`\n`），按 `span.begin..span.end` 在当前行内的截断范围绘制 `^~~~` 标尺（单点或空 span 绘制单个 `^`；行内制表符在标尺行同样输出 `\t` 以保持视觉对齐）。
- **`jsonl` 输出**：手工执行 RFC 8259 字符串转义（`\"`、`\\`、`\b`、`\f`、`\n`、`\r`、`\t` 及 `< 0x20` 控制字符 `\u00xx`），每条诊断输出固定键序单行 JSON 对象并换行，绝不混入非 JSON 文本。

---

## 8. 源码组织与黑盒验收用例

### 8.1 目录布局

```text
compiler/
├── runtime/
│   ├── CMakeLists.txt           # 独立编译目标运行时 solid_rt（零 Sanitizer 污染）
│   └── src/
│       └── solid_rt.c           # __solid_trap 零堆分配跨平台实现
└── cli/
    ├── CMakeLists.txt           # solid_cli_core + solid_cli (OUTPUT_NAME solid) + test_solid_cli
    ├── src/
    │   ├── cli_internal.h       # 内部类型、CliEnv、诊断编码与子模块原型
    │   ├── cli_args.c           # 命令行解析、帮助文本与选项校验
    │   ├── cli_env.c            # SOLID_HOME / core / lib / repo 与目标平台定位
    │   ├── cli_diag.c           # text / jsonl 诊断渲染与 ANSI 颜色控制
    │   ├── cli_process.c        # 跨平台无 shell 子进程执行与输出捕获
    │   ├── cli_link.c           # 外部归档器 / 链接器发现与三平台命令构造
    │   ├── cli_pipeline.c       # check / build / run / clean / version 端到端编排
    │   └── main.c               # 极薄入口：填充真实 CliEnv 并转调 solid_cli_run_with_env
    └── tests/
        └── test_cli.c           # Unity 黑盒单元测试与端到端编译/链接/运行验收套件
```

### 8.2 黑盒验收用例

所有用例在 `debug`、`release`、`asan` 预设下全部通过（含真实构建、链接并运行生成的宿主机原生可执行文件与动态库）：

| 用例编号 | 覆盖场景与输入 | 预期结果 |
| --- | --- | --- |
| `CLI-ARGS-01` | 无参、未知子命令、未知选项、重复选项、`--mode` 非法值、非法 `--target`、`--static` 与有 `@entry` 冲突、`--` 参数透传、`-h`/`--help`/`--version` | 合法查询返回 `0` 并写 `stdout`；非法组合一律返回 `1` 并输出 `DRIVER-0001`/`0002` 至 `stderr` |
| `CLI-ENV-01` | `SOLID_HOME` 定位、`--core-dir`/`--repo-dir` 覆写优先级、未设 `SOLID_HOME` 时按 `<exe_dir>/..` 回退、缺失 `core` 报错、`solid version` 输出校验 | 路径解析顺序 100% 符合工具链规范；缺失 `core` 报 `DRIVER-0003` |
| `CLI-DIAG-01` | `text` 格式源码摘录与 `^~~~` 标尺、`--color=always/never/auto` 与 `NO_COLOR` 联动、`--diag-format=jsonl` 含特殊字符转义与无位置诊断 `path: null`、仅 `warning`/`info` 返回 `0` | `stderr` 文本与 JSONL 结构精确匹配规范，`stdout` 保持纯净 |
| `CLI-CHECK-01` | `solid check` 验证合法项目、语法/语义错误定位、入口产物名（含 Windows MSVC `.lib`）与 `[copy_to_output]` 冲突终检 | 零目录创建、零文件写入，冲突报 `DRIVER-0008` 并退出 `1` |
| `CLI-E2E-01` | 端到端 `solid build` + `solid run`：多项目依赖（含 `deps/<output>-<hash16>` 隔离归档）、`[embeds]` 静态嵌入、`[copy_to_output]` 部署、`--emit ir,bc,obj,asm` 落盘 `obj/`、`--mode debug` 与 `--mode release` | 产物与部署文件落位精确，运行原生可执行文件并正确校验输出与退出码 `0` |
| `CLI-E2E-02` | 运行期 `trap` 端到端验证（`debug` 与 `release` 均测）：显式 `trap("msg")` 与自动除零/越界检查触发 `__solid_trap` | 两种模式下均向 `stderr` 输出精确诊断消息（含 `@location`），并以非零退出码立即中止（`solid run` 透传非零退出码） |
| `CLI-E2E-03` | 库产物构建：无 `@entry` 项目默认构建动态库（Windows `.dll` + 有导出 `.lib` / 无导出无 `.lib`，Linux `.so`，macOS `.dylib`）以及 `--static` 静态库；`solid run` 对库项目与不兼容交叉目标拒绝执行 | 动态库/静态库产出与符号导出隔离正确；`solid run` 返回 `1` 并报 `DRIVER-0005` |
| `CLI-E2E-04` | 宿主机动态库加载与 `windows_subsystem = "gui"` 链接：`[libraries]` + `[copy_to_output]` 联合构建运行期动态库调用项目；Windows 下 `gui` 子系统可执行文件链接验证 | 无需外部路径变量即可直接运行加载同目录动态库；`gui` 产物链接成功 |
| `CLI-CLEAN-01` | `solid clean` 清理已存在与不存在的 `build.dir`，验证配置非法/目录隔离违背时拒绝删除且不伤及项目外或源码目录 | 合法目录彻底清理并返回 `0`；不存在返回 `0`；非法路径报错并返回 `1` |
