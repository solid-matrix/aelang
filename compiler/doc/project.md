# COMPILER project

> 适用规范：[aelang 项目规范 0.1.3](../../doc/spec/project.md)
> 文档性质：项目配置模块实现指南与验收契约

`ae_project` 将入口配置、本次构建选项和文件系统中的项目布局解析为只读项目图。项目规范决定配置是否合法及构建结果的顺序。本文规定模块边界、C17 接口、求值步骤、诊断和验收方法。

## 1. 职责与调用契约

构建为 C17 静态库，公开依赖 `ae_common`，私有链接 `ae_tomlc17`。公开接口可独立、重复包含，不暴露 TOML 解析器或平台文件句柄。公共类型和生命周期遵循 [COMPILER common](./common.md)，模块依赖方向遵循 [COMPILER overview](./overview.md)。

- **驱动层**确定入口配置的绝对路径、仓库根、构建种类、模式、目标三元组和编译器对实际目标的支持。只在命令指定目录或当前目录定位入口配置，不向上搜索。隐式核心库 `core` 由驱动层以同一 `ae_project_load` 接口（按普通构建模式）加载，并由驱动层校验入口实际输出目录与 `core` 配置文件及生效输入目录的跨项目隔离。
- **项目模块**只读访问文件系统，加载配置，解析有效依赖，选择源码、外部原生库与部署映射，检查路径与边界，交付直接依赖、源码、嵌入资源路径、有序外部原生库条目及部署清单。不得向标准输出或标准错误写入内容，不使用可变全局业务状态。
- **后续阶段**由驱动层读取源码与嵌入字节，组织前端输入。语义阶段形成命名空间、检查可见性和判定入口。驱动层据此确定产物，完成产物冲突检查，再调度代码生成、归档、链接与部署。项目模块不读取源码正文，不执行项目脚本，不创建输出目录。

## 2. 公开数据模型

以下声明按顺序组成公开接口。`StringView`、`Source`、`SourceManager`、`Arena`、`DiagnosticSlice` 与 `AE_SLICE_DECLARE` 由公共模块提供。

### 构建输入

```c
typedef enum ProjectOs {
    PROJECT_OS_LINUX = 0,
    PROJECT_OS_WINDOWS = 1,
    PROJECT_OS_MACOS = 2,
} ProjectOs;

typedef enum ProjectArch {
    PROJECT_ARCH_X86 = 0,
    PROJECT_ARCH_X86_64 = 1,
    PROJECT_ARCH_AARCH64 = 2,
} ProjectArch;

typedef enum ProjectAbi {
    PROJECT_ABI_GNU = 0,
    PROJECT_ABI_MUSL = 1,
    PROJECT_ABI_MSVC = 2,
    PROJECT_ABI_DARWIN = 3,
} ProjectAbi;

typedef enum ProjectBuildMode {
    PROJECT_BUILD_MODE_DEBUG = 0,
    PROJECT_BUILD_MODE_RELEASE = 1,
} ProjectBuildMode;

typedef enum ProjectBuildKind {
    PROJECT_BUILD_KIND_NORMAL = 0,
    PROJECT_BUILD_KIND_TEST = 1,
} ProjectBuildKind;

typedef struct ProjectTarget {
    ProjectOs os;
    ProjectArch arch;
    ProjectAbi abi;
} ProjectTarget;

typedef enum ProjectWindowsSubsystem {
    PROJECT_WINDOWS_SUBSYSTEM_CONSOLE = 0,
    PROJECT_WINDOWS_SUBSYSTEM_GUI = 1,
} ProjectWindowsSubsystem;

typedef struct ProjectLoadOptions {
    ProjectTarget target;
    ProjectBuildMode mode;
    ProjectBuildKind kind;
    StringView repo_root;
} ProjectLoadOptions;
```

`repo_root` 是工具链传入的唯一仓库根目录，每次调用均须提供非空的宿主平台规范化绝对路径。加载前只检查路径格式，保留文件系统根标识，拒绝冗余分隔符、非根路径的末尾分隔符、`.` 和 `..` 路径段。仅在首次解析生效的 `repo` 依赖时访问仓库根目录，并在本次加载中复用其实际路径。模块不从安装位置、环境变量或项目配置推导仓库位置。

### 项目与文件

```c
struct Project;

typedef struct ProjectDependency {
    StringView key;
    const struct Project *target;
} ProjectDependency;

typedef struct ProjectEmbed {
    StringView key;
    StringView abs_path;
    StringView rel_path;
} ProjectEmbed;

typedef struct ProjectFile {
    StringView abs_path;
    StringView rel_path;
} ProjectFile;

typedef enum ProjectLibraryKind {
    PROJECT_LIBRARY_STATIC = 0,
    PROJECT_LIBRARY_DYNAMIC = 1,
    PROJECT_LIBRARY_FRAMEWORK = 2,
} ProjectLibraryKind;

typedef enum ProjectLibrarySource {
    PROJECT_LIBRARY_SOURCE_PATH = 0,
    PROJECT_LIBRARY_SOURCE_SYSTEM = 1,
} ProjectLibrarySource;

typedef struct ProjectCopyMapping {
    StringView src_abs_path;
    StringView dst_rel_path;
    const Source *config_source;
    size_t rule_index;
} ProjectCopyMapping;

AE_SLICE_DECLARE(ProjectDependencySlice, ae_project_dependency_slice, ProjectDependency);
AE_SLICE_DECLARE(ProjectEmbedSlice, ae_project_embed_slice, ProjectEmbed);
AE_SLICE_DECLARE(ProjectFileSlice, ae_project_file_slice, ProjectFile);
AE_SLICE_DECLARE(ProjectCopyMappingSlice, ae_project_copy_mapping_slice, ProjectCopyMapping);

typedef struct ProjectLibrary {
    StringView key;         /* 省略时为 {NULL, 0}（仅参与链接） */
    ProjectLibraryKind kind;
    ProjectLibrarySource source;
    StringView abs_path;    /* source == PATH 时非空 */
    StringView rel_path;    /* source == PATH 时非空，相对项目根目录 */
    StringView system_name; /* source == SYSTEM 时非空 */
} ProjectLibrary;

AE_SLICE_DECLARE(ProjectLibrarySlice, ae_project_library_slice, ProjectLibrary);

typedef struct Project {
    const Source *config_source;
    StringView root_dir;
    StringView build_output;
    StringView build_dir;
    StringView doc_output;
    ProjectWindowsSubsystem windows_subsystem;
    bool is_entry;
    ProjectDependencySlice dependencies;
    ProjectEmbedSlice embeds;
    ProjectFileSlice sources;
    ProjectFileSlice tests;
    ProjectLibrarySlice libraries;
    ProjectCopyMappingSlice copy_mappings;
} Project;

AE_SLICE_DECLARE(ProjectSlice, ae_project_slice, const Project *);

typedef struct ProjectGraph {
    const Project *entry_project;
    ProjectSlice projects;
    StringView output_root;
    StringView run_dir;
    ProjectCopyMappingSlice all_copy_mappings;
} ProjectGraph;
```

| 字段 | 交付约束 |
| --- | --- |
| `config_source`、`root_dir` | 配置文件的登记记录与项目根的规范化实际路径。每个项目身份对应唯一的 `Project` 对象 |
| `build_output`、`build_dir`、`doc_output` | 本项目的产物基本名、规范化相对输出目录和文档输出目录，含省略时的默认值。依赖项目的 `build_dir` 与 `doc_output` 仅用于本地隔离检查 |
| `dependencies`、`embeds` | 仅含本项目生效的直接依赖和嵌入资源，各按键的 UTF-8 无符号字节序升序排列。依赖指针引用图内对象，嵌入资源另保留相对项目根的路径，文件定位使用规范化绝对路径 |
| `sources`、`tests` | 两个独立有序序列。`abs_path` 用于文件定位，`rel_path` 分别相对各自的源码根，用于语言层命名空间和诊断 |
| `libraries` | 本项目生效的外部原生库有序序列（按 `library.select` 声明顺序）。每项对应单个外部库，保留可选逻辑库键 `key`（供语义层 `@import(key, "sym")` 锚定，单项目内唯一）、链接形态 `kind`、来源类型 `source`，以及对应的本地文件路径（`abs_path` 与相对项目根目录的 `rel_path`）或单个平台库/框架名 `system_name` |
| `copy_mappings` | 源文件规范化绝对路径、相对运行目录的目标路径及来源。`rule_index` 是原始 `select` 数组的零基下标，过滤后不重新编号 |
| `projects`、`entry_project` | 按链接拓扑顺序排列，首项与 `entry_project` 指针相同，恰有一项 `is_entry` 为真 |
| `output_root`、`run_dir` | 入口项目实际输出根及本次运行目录，均为规范化绝对路径 |
| `all_copy_mappings` | 按 `projects` 顺序逐项目拼接。共享依赖只遍历一次，不跨项目重排或合并条目 |

### 结果与诊断上下文

```c
typedef struct ProjectErrorSite {
    StringView config_path;
    StringView field;
    StringView path;
} ProjectErrorSite;

typedef struct ProjectLoadResult {
    const ProjectGraph *graph;
    DiagnosticSlice diagnostics;
    ProjectErrorSite primary;
    ProjectErrorSite related;
} ProjectLoadResult;

ProjectLoadResult ae_project_load(
    const char *config_path,
    const ProjectLoadOptions *options,
    SourceManager *source_manager,
    Arena *result_arena
);
```

调用方提供以 NUL 结尾的入口配置路径和有效的公共模块对象。下列结果在 Debug 与 Release 中一致。

| 情形 | 结果 |
| --- | --- |
| 成功 | `graph` 非空，`diagnostics` 为 `{NULL, 0}`，两处错误上下文均为空 |
| 可报告的配置或文件访问错误 | `graph == NULL`，仅发布首个确定错误及其上下文，不发布部分图 |
| 必需指针为 `NULL`、选项枚举越界、`StringView` 结构无效 | 调用 `abort()` |
| 入口路径字符串为空、入口配置基名错误、文件缺失、配置或项目图非法 | 正常返回诊断，按第 7 节分类 |

结果图、节点、所有序列及路径和键的字节由 `result_arena` 持有。空序列为 `{NULL, 0}`。所有 `Source` 归 `source_manager` 持有。使用结果期间两者须存活。模块不重置调用方分配域，不修改已发布结果。成功或失败均须释放临时分配域、解析器对象和文件系统句柄。内存分配与尺寸溢出遵循公共模块各自的契约。

## 3. 配置加载与静态校验

### 单次加载顺序

驱动层在调用 `ae_project_load` 前检查编译器对具体目标的支持。不支持时直接终止，不加载项目。项目模块只负责配置中的目标限制。

1. 检查调用参数及仓库根路径格式，定位入口配置，读取并静态校验。先从配置确定各字段的完整含义，再根据条件决定是否访问其目标。
2. 从入口出发加载有效依赖，对每个新项目重复静态校验。检查同项目别名与依赖环，生成拓扑序。
3. 按拓扑序验证所有项目的 `supported_targets`。
4. 求值源码、测试、嵌入、外部原生库和部署规则，检查目录边界、物理源文件唯一性、同项目生效库键唯一性及跨项目冲突。
5. 汇总并发布不可变结果。编译后端启动前还须完成第 6 节列出的产物检查。

配置文件名固定为 `project.ae.toml`，且须为普通文件。先解析所在目录的实际路径，以此作为项目身份和相对路径基准。文件登记使用规范化绝对路径。同一加载过程中每个身份最多解析一次。不同入口可共享配置快照，不共享上次构建的条件结果。

`SourceManager` 按路径字节查重，不负责项目身份去重。调用方为一次构建提供一致的配置快照。路径已登记时复用该记录，否则读取并登记。磁盘内容变化后应使用新的配置快照。不得将 TOML 临时缓冲区中的指针保存在结果中。

### 配置表与默认值

检查 UTF-8 和 TOML 1.1.0 语法。仅忽略文件开头的单个 UTF-8 BOM（`U+FEFF`，字节序列 `EF BB BF`），任何位置出现非法 UTF-8 均报 `PROJECT_ERROR_INVALID_UTF8`。不得执行命令、替换变量或展开用户主目录。按解析后的表结构处理普通表、内联表与点分键。表键顺序不影响结果。需要按键遍历时使用 UTF-8 无符号字节序，数组保持书写顺序。

| 表 | 字段和省略规则 |
| --- | --- |
| `[project]` | 可省略。存在时须为表，允许任意合法 TOML 元信息，不参与构建 |
| `[build]` | `output` 默认 `"output"`，`dir` 默认 `"build"`，`supported_targets` 省略时不另设限制，`windows_subsystem` 默认 `"console"` |
| `[doc]` | 可省略。仅允许可选字段 `output`，默认 `"doc"`（相对项目根目录，拒绝 `"."` 及越界路径） |
| `[dependency]` | 省略整表表示无直接依赖。声明时仅允许必填字段 `select`（规则表数组，可为空），不设 `dir` |
| `[embed]` | 省略整表表示空集合。声明时仅允许必填字段 `select`（规则表数组，可为空），不设 `dir` |
| `[source]` | `dir`、`select` 可分别省略，默认 `"src"` 和 `[{ files = "**/*.ae" }]` |
| `[test]` | `dir`、`select` 可分别省略，默认 `"test"` 和 `[{ files = "**/*.test.ae" }]`；省略整表时若默认 `test/` 不存在则视为空集合，显式声明且有生效正向规则时要求目录存在 |
| `[library]` | 省略整表表示空集合。声明时仅允许必填字段 `select`（有序规则表数组，可为空），不设 `dir` |
| `[copy_to_output]` | 省略整表表示空集合。声明时仅允许必填字段 `select`（有序规则表数组，可为空），不设 `dir` |

仅允许上述九表。除元信息外严格检查字段、类型、必填与互斥关系。依赖表省略或 `select = []` 均合法。空配置仍应用默认源码、默认文档目录与默认测试规则。`[dependency]` 只接受必填的 `select`，每条规则只允许必填的 `key`、互斥二选一的 `path` 或 `repo` 与可选的 `when`；`[source]` 与 `[test]` 只接受 `dir` 和 `select`，其选择规则只接受必填的 `files` 和可选的 `when`；`[copy_to_output]` 只接受必填的 `select`，规则接受必填的 `files` 与可选的 `when`、`strip_prefix`、`to`；`[embed]` 只接受必填的 `select`，每条规则只允许必填的 `key`、`path` 与可选的 `when`；`[library]` 只接受必填的 `select`，每条规则只允许可选 `key`、`when`，必填 `kind`（`"static"`、`"dynamic"` 或 `"framework"`），以及互斥二选一的单字符串 `path` 或单字符串 `system`；`kind = "framework"` 禁止使用 `path`。`select` 必须为规则表数组，可为空。`files` 是非空字符串或非空字符串数组，每个元素均非空。

`build.output` 非空，仅含 ASCII 字母、数字、点、下划线或连字符，首字符不能为点。`windows_subsystem` 仅允许 `console` 和 `gui`。`dependency.select[i].key` 与 `library.select[i].key` 须为合法的非保留字 aelang 标识符，`embed.select[i].key` 须匹配 `[A-Za-z_][A-Za-z0-9_]*`（允许保留字）。系统库名与框架名须为非空字符串，仅允许 ASCII 字母、数字、`.`、`_`、`-`、`+`，且不得以 `.` 或 `-` 开头（禁止 `/`、`\`、空白与控制字符），严格区分大小写。依赖项目的输出目录、文档输出目录、子系统、嵌入键、库键与系统库名称也执行静态校验。

### 目标与条件

`supported_targets` 显式提供时为非空字符串数组。每项恰有三段 `os-arch-abi`，每段为该维度的合法值或单独的 `*`。逐段校验拼写，不按编译器实际支持的组合裁剪模式。任意一项匹配即可。本版本项目配置仅定义托管操作系统目标（`linux`、`windows`、`macos`）。

`when` 适用于 `[dependency]`、`[embed]`、`[source]`、`[test]`、`[library]` 与 `[copy_to_output]` 的 `select` 规则。省略表示真，存在时须为非空表。下列维度区分大小写，不接受通配符。

| 字段 | 值 |
| --- | --- |
| `os` | `linux`、`windows`、`macos` |
| `arch` | `x86`、`x86_64`、`aarch64` |
| `abi` | `gnu`、`musl`、`msvc`、`darwin` |
| `mode` | `debug`、`release` |
| `test` | 布尔值，等于测试构建且当前项目为入口项目 |
| `not` | 非空条件表，整体取反，内部不得再有 `not` |

前四维允许单值或非空数组，数组内取或，同表各字段取与。所有字段必须先通过静态校验。条件为假只跳过对应依赖、嵌入文件与 `[library]` 本地文件存在性、同项目生效依赖键／嵌入键／库键唯一性、`framework` 的 macOS 目标适用性校验及实际选择，不跳过格式、模式、键/名称语法或项目内部隔离检查。

所有项目共用本次构建的目标和模式。`[test]` 先按项目角色及构建种类过滤，仅入口测试构建参与求值。其规则中的 `test = false` 合法但永不命中。依赖项目即便在测试构建中也按 `test = false` 求值自身的生产源码、依赖和资源。

## 4. 项目身份与依赖图

### 有效边与资源键

依赖键和选中源码的各级逻辑父目录名遵循[语法规范](../../doc/spec/syntax.md#标识符与保留字)的标识符及保留字规则。嵌入键只检查 `[A-Za-z_][A-Za-z0-9_]*`，允许保留字。两类键均区分大小写。项目模块独立执行这项词法检查，不引入语法模块依赖。

- `path` 以声明方项目根为基准，可用绝对路径和 `..`。仓库内的项目也遵循这条规则。
- `repo` 以 `repo_root` 为基准。规范化后必须是其严格子目录，即使条件为假也拒绝 `"."`。生效时验证实际指向仍为仓库的严格子目录。
- 两者直接定位含配置文件的目录，不搜索名称、解析版本、下载或回退。目录名中的 `@` 仅是路径字符。
- 生效嵌入条目必须指向项目根目录内（含实际指向）存在的普通文件，不得落入本项目 `build.dir`，多个键可指向同一文件。只向所属项目交付键和路径，驱动层按需读取原始字节。未生效条目不产生映射。

维护三种独立的查重记录。全图按项目根实际路径复用节点。每个声明方按生效依赖键查重（互斥 `when` 下允许复用同键，单次构建同一键多次生效报 `406` 并填充 `related`），另按有效目标身份查重，两条边落在同一目标时报 `402`，即使一条用 `path`、另一条用 `repo`。不同声明方可以为同一项目选用不同键。只交付直接边，不把传递依赖的键复制给上游。

### 稳定拓扑序

边从依赖方指向被依赖方。先建立完整有效图，再计算顺序。自依赖和有向环均失败。若在遍历阶段检测环，保留形成环的边及其配置位置。

1. 从入口广度优先遍历，每个节点的出边按键升序访问。入口的规范依赖键路径为空。按层及同层路径字典序处理队列，首次发现节点时记录路径，可得到段数最少且同长度中字典序最小的路径。
2. 统计每个节点尚未排列的直接依赖方数量。将数量为零的节点加入候选集。每次取规范依赖键路径字典序最小者，输出后立即递减其各目标的计数，将新归零者加入候选集。
3. 候选路径逐段比较，公共前缀相同时短者在前。此处不按段数分层，也不按物理目录排序。候选耗尽时若仍有未输出节点则报环。

例如入口 `A` 经键 `a`、`z` 分别依赖 `B`、`C`，`B` 经 `x` 依赖 `D`。选出 `B` 后，`[a,x]` 在 `[z]` 前，输出 `A,B,D,C`。若 `C` 也依赖 `D`，必须先输出 `C` 才能选取 `D`。移动仓库或调换配置键的书写顺序不改变这两种结果。

## 5. 路径、文件选择与隔离

### 路径分工

同时维护三种路径。规范化绝对路径用于打开文件，规范化实际路径用于身份和边界判断，规范化逻辑相对路径用于匹配、排序、命名空间和部署。不得用实际路径替换逻辑路径。判断同一物理文件还须比较文件身份，单纯比较实际路径无法识别硬链接。

参与构建的路径字段及文件模式均须为非空字符串，不得包含 NUL（U+0000）。普通相对路径以声明方项目根为基准，`repo` 以仓库根为基准，`[source]` 与 `[test]` 的 `files` 以所属表的 `dir` 为基准，`[copy_to_output]` 的 `files` 及 `strip_prefix` 与 `[embed]`、`[library]` 的 `path` 均以本项目根为基准，`to` 以本次运行目录为基准。

可移植的源码位置使用逻辑相对路径，必要时附加项目身份以区分来源。除明确要求物理路径的调试信息与工具链输出外，后续阶段不得将宿主机绝对路径作为程序运行时可观察的内容写入产物。

配置路径与文件模式统一使用 `/`，禁止包含 `\` 字符。仅依赖条目的 `path` 可含绝对路径或 `..`，按宿主平台解释路径形式（交叉编译时亦然），且须按实际文件系统顺序经过符号链接后再处理 `..`；Windows 宿主允许完整盘符和普通 UNC 根，禁止盘符相对、当前驱动器根相对和设备路径。除依赖条目的 `path` 外，所有受限相对路径与文件模式在任意宿主平台上均须在规范化前拒绝前导 `/`、`..` 及 Windows 盘符前缀（如首段为 `<ASCII字母>:` 形式）。

路径包含关系按完整路径段及宿主文件系统比较，不能用字符串前缀代替。受目录边界约束的路径须先检查规范化边界，再验证实际指向：项目内的输入与输出目录、`[embed]` 与 `[library]` 的 `path` 以及文件选择表选中的文件符号链接均须位于本项目根目录内（越界报 `501`），`repo` 须位于仓库根严格子目录内（`405`），部署目标须位于本次运行目录内。尚不存在的输出路径从已存在的父目录解析。只有明确允许不存在时才能跳过存在性检查，不能把权限错误当作空目录。

### 选择算法

1. 独立静态校验所有规则。仅 `*`、`?`、`**` 与前导 `!` 具有特殊含义，其余字符（含 `[`、`]`、`{`、`}`）均按字面匹配，不支持字符类、花括号展开或转义。拒绝空模式、单独的 `!`、多个前导 `!` 和将 `**` 与其他字符写在同一段内的模式；去除可选单个前导 `!` 后，拒绝前导或尾随 `/`、连续 `//`、`.`、`..`、绝对路径、Windows 盘符前缀及 `\` 字符（均报 `504`）。
2. 过滤项目角色及 `when`。对带 `dir` 的 `[source]` 与显式声明的 `[test]`，若无生效正向模式，返回空集合，不要求 `dir` 存在；否则要求 `dir` 为已存在目录，即使没有匹配或之后会全部排除也必须检查。对省略 `[test]` 整表时的默认测试组，若默认 `test/` 不存在则视为空集合返回。对以项目根为基准的 `[copy_to_output]`，按项目根执行枚举，遍历时自动跳过本项目 `build.dir` 与入口实际输出目录。
3. 只枚举普通文件，不递归跟随目录符号链接。隐藏文件参与，忽略版本控制工具的排除配置。严格区分大小写，不做 Unicode 规范化。选中文件为符号链接时，校验其实际指向位于本项目根目录内（越界报 `501`）。
4. `?` 匹配一个段内标量，`*` 匹配零个或多个段内标量，`**` 独占一段。位于开头或中间时 `**` 匹配零个或多个完整路径段（`**/*.ae` 包含根下文件）；单独的 `**` 匹配任意深度全部普通文件；末尾的 `<prefix>/**` 严格匹配 `<prefix>` 下后代普通文件（至少含一个后代路径段，不匹配名为 `<prefix>` 的普通文件）。可按路径段与模式段的下标缓存匹配结果。
5. 按规则顺序和 `files` 数组顺序逐模式执行。每个模式的命中项按规范化相对路径的 UTF-8 无符号字节序升序处理。正向匹配只追加新路径，排除移除已有路径，再加入时追加至末尾。禁止对最终集合重新排序。

`sources` 与 `tests` 各自维护独立有序集合。`copy_to_output` 的作用域见第 6 节。

`[embed]` 按 `select` 遍历规则：每条规则均校验 `path` 项目根边界（`501`）与本地输出隔离（`503`），生效时再校验跨项目输出隔离（`508`）、同项目内 `key` 尚未重复生效（冲突报 `702` 并填充 `related`）及目标为存在的普通文件（缺失报 `701`）。最终按 `key` 的 UTF-8 无符号字节序升序交付 `Project.embeds`。

`[library]` 按 `select` 声明顺序处理规则：
- 若来源为 `path`，均校验项目根边界（`501`）与本地输出隔离（`503`）；生效时再校验跨项目输出隔离（`508`）及目标为存在的普通文件（缺失报 `804`），交付 `{ abs_path, rel_path }`（`rel_path` 相对项目根）。
- 若规则生效且声明了 `key`，检查同项目内尚未有其他生效规则使用相同 `key`（冲突报 `803` 并填充 `related`）。
- 若规则生效且 `kind == PROJECT_LIBRARY_FRAMEWORK` 且目标非 macOS，报 `801`。
- 若来源为 `system`，直接交付单个 `system_name`。

### 源码及输入输出边界

只对最终保留的源码检查严格区分大小写的 `.ae` 后缀（拒绝 `.AE` 等形式）和各级逻辑父目录名。源码根自身、文件名主体和未选中文件的目录不参与命名空间校验。允许空集合、项目嵌套、生产和测试目录相同或互相包含。遇到子项目配置不停止遍历，也不据此加载项目。

每个项目内先按逻辑路径去重，再对生产与测试两份最终集合联合检查物理文件身份。不同逻辑路径指向同一物理源文件时，报告两个选择来源。不同项目可以选中相同物理文件，仍分别生成项目内的源码单元。

- 所有项目均检查本项目的 `build.dir` 与 `source.dir`、`test.dir`、`doc.output` 的重叠，`doc.output` 与 `source.dir`、`test.dir` 的重叠，对已声明 `[embed]` 与 `[library]` 的 `path` 包含关系，以及 `[copy_to_output]` 中全部正向模式最长静态字面路径前缀是否落入 `build.dir`（即使规则未生效也执行，冲突报 `503`）。检查已有目录或路径的实际指向，不要求未生效的目录或文件存在。
- 全图只有入口项目的 `build.dir` 决定实际输出根。该根与被依赖项目中存在生效正向模式的 `source.dir` / `test.dir` 不得重叠，也不得包含其生效的 `[copy_to_output]` 正向模式静态字面路径前缀（冲突报 `508`）。
- 实际输出根不得包含任一入图配置文件、选中源码、生效嵌入文件、本地外部库文件或部署源文件。目录位于其他项目根下本身不构成冲突。

## 6. 链接、部署与驱动层交接

### 输出与链接顺序

`output_root` 为入口根目录拼接 `build.dir` 的规范化绝对路径。其下按具体目标三元组、模式建立逻辑布局。普通构建的 `run_dir` 以 `out` 结尾，测试构建以 `test` 结尾。`dep` 和 `obj` 与运行目录同级。项目解析阶段仅计算路径。

驱动层根据入口判定选择产物。入口项目普通构建有合法入口时生成可执行文件，无入口默认生成动态库，可显式选择静态库。测试构建生成测试可执行文件。被依赖项目生成静态库，名称含按项目实际根派生的稳定区分信息。依赖静态库名称冲突时，驱动层须以确定性规则消解，不能依赖文件枚举顺序或覆盖其他项目的产物。无法消解时报构建错误。产物名和导入库遵循[项目规范](../../doc/spec/project.md#output-默认产物基本名)的平台表。

Windows 子系统仅对入口的普通可执行文件生效。测试可执行文件固定为控制台。仅入口项目的普通构建启用入口语义，由语义层判定入口。其他情况下，带 `@entry` 的函数保留原签名和可见性，按普通函数处理，不生成入口符号，也不执行入口专用的签名和唯一性检查。测试入口由测试运行器提供。项目模块不依据文件名推断入口。

最终链接时逐项目访问 `projects`，依次使用该项目的目标文件或静态库，再紧接该项目生效的 `libraries` 条目（按 `select` 顺序，跨项目按拓扑序传递，不跨项目合并删除）。语义阶段亦直接消费各项目的 `libraries` 表，以 `{ key -> kind }` 校验本项目 `@import(key, "symbol")` 的存在性并推导 Windows `dllimport` 链接形态。归档与最终链接分开处理。`[library]` 声明均不自动部署。

隐式核心库 `core` 由驱动层以同一 `ae_project_load` 接口（按普通构建模式）独立加载，并由驱动层补充校验入口项目实际输出目录与 `core` 的配置文件及生效输入目录互不冲突。

### 部署映射

每个项目维护自己的有序映射列表。处理每条生效规则前，先判断是否含正向模式。

- 含正向模式时，在本条规则的空集合上执行选择（以本项目根目录为基准，跳过输出目录）。本条排除模式只影响本条。对每个保留文件，按完整目录段剥离 `strip_prefix`（剥离后须保留至少一个文件段，不得剥离文件名本身，否则报 `601`），将剩余相对路径接到 `to` 下，追加映射。省略前者或指定 `"."` 时保留原相对项目根路径，省略后者使用 `"."`。
- 仅有排除模式时，禁止指定 `strip_prefix` 和 `to`。按相对于项目根目录的源文件路径从本项目历次映射中删除全部匹配项，不按目标路径匹配。后续规则可重新添加。
- 各项目完成选择后按拓扑序合并。先前已删除的映射不参与冲突判断。一个项目的排除规则不影响另一个项目。重复目标即使源文件相同也不能合并。

### 冲突检查时机

1. 项目模块在最终映射间检查同名及文件与目录前缀冲突。`assets` 与 `assets/a` 冲突，`assets` 与 `assets2/a` 不冲突。比较同时满足目标和输出文件系统的限制。目标为 Windows、macOS，或实际输出文件系统不区分大小写时，仅大小写不同的路径段均视为相同。已有路径及父目录还须比较实际指向。
2. 测试可执行文件名已知，加载时即可检查。普通构建由驱动在入口判定后、代码生成前以同一规则对全部入口产物和部署目标检查，包含 `windows-*-msvc` 动态库导入库 `<output>.lib`（无论是否存在 `@export` 导出符号均计入保留产物名）。此时还须检查文件名是否合法、是否保留及产物间重名。
3. 驱动在写入前再次解析部署目标，确保实际位置仍在本次运行目录内。实际文件创建、复制、归档或链接失败交由相应阶段报告。不得由项目模块清理历史文件。

## 7. 配置诊断

`Diagnostic.stage` 固定为 `DIAGNOSTIC_STAGE_PROJECT`，`severity` 为 `DIAGNOSTIC_SEVERITY_ERROR`。`code` 标识原因。`0` 无效，已废弃的 `204` 和 `300–303` 不复用。

```c
typedef enum ProjectDiagnosticCode {
    /* 1..99: File location, I/O, encoding & TOML syntax */
    PROJECT_ERROR_INVALID_CONFIG_PATH = 1,
    PROJECT_ERROR_CONFIG_NOT_FOUND = 2,
    PROJECT_ERROR_CONFIG_READ_FAILED = 3,
    PROJECT_ERROR_INVALID_UTF8 = 4,
    PROJECT_ERROR_TOML_SYNTAX = 5,

    /* 100..199: Top-level & strict table schema */
    PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY = 100,
    PROJECT_ERROR_UNKNOWN_FIELD = 101,
    PROJECT_ERROR_MISSING_REQUIRED_FIELD = 102,
    PROJECT_ERROR_INVALID_FIELD_TYPE = 103,
    PROJECT_ERROR_INVALID_FIELD_VALUE = 104,
    PROJECT_ERROR_INVALID_OUTPUT_NAME = 105,

    /* 200..299: Target filtering & when conditions */
    PROJECT_ERROR_EMPTY_SUPPORTED_TARGETS = 200,
    PROJECT_ERROR_INVALID_TARGET_PATTERN = 201,
    PROJECT_ERROR_UNSUPPORTED_TARGET = 202,
    PROJECT_ERROR_INVALID_WHEN_CONDITION = 203,
    PROJECT_ERROR_NESTED_WHEN_NOT = 205,

    /* Embeds */
    PROJECT_ERROR_INVALID_EMBED_KEY = 700,
    PROJECT_ERROR_EMBED_NOT_FOUND = 701,
    PROJECT_ERROR_DUPLICATE_EMBED_KEY = 702,

    /* 400..499: Dependencies & graph */
    PROJECT_ERROR_INVALID_DEPENDENCY_KEY = 400,
    PROJECT_ERROR_DEPENDENCY_NOT_FOUND = 401,
    PROJECT_ERROR_DUPLICATE_DEPENDENCY_TARGET = 402,
    PROJECT_ERROR_DEPENDENCY_CYCLE = 403,
    PROJECT_ERROR_DEPENDENCY_LOCATION = 404,
    PROJECT_ERROR_INVALID_REPO_PATH = 405,
    PROJECT_ERROR_DUPLICATE_DEPENDENCY_KEY = 406,

    /* 500..599: Paths, directories, globs & source/test rules */
    PROJECT_ERROR_INVALID_RELATIVE_PATH = 500,
    PROJECT_ERROR_PATH_ESCAPES_ROOT = 501,
    PROJECT_ERROR_DIRECTORY_NOT_FOUND = 502,
    PROJECT_ERROR_DIRECTORY_OVERLAP = 503,
    PROJECT_ERROR_INVALID_GLOB_PATTERN = 504,
    PROJECT_ERROR_NON_AE_SOURCE_FILE = 505,
    PROJECT_ERROR_INVALID_NAMESPACE_DIR_NAME = 506,
    PROJECT_ERROR_DUPLICATE_SOURCE = 507,
    PROJECT_ERROR_INPUT_OUTPUT_CONFLICT = 508,
    PROJECT_ERROR_FILE_ACCESS = 509,
    PROJECT_ERROR_INVALID_PATH = 510,

    /* 600..699: Copy-to-output mapping & conflicts */
    PROJECT_ERROR_INVALID_COPY_RULE = 600,
    PROJECT_ERROR_STRIP_PREFIX_MISMATCH = 601,
    PROJECT_ERROR_COPY_TARGET_CONFLICT = 602,
    PROJECT_ERROR_COPY_ARTIFACT_CONFLICT = 603,

    /* 800..899: External native libraries */
    PROJECT_ERROR_INVALID_SYSTEM_LIBRARY_NAME = 800,
    PROJECT_ERROR_UNSUPPORTED_FRAMEWORK_TARGET = 801,
    PROJECT_ERROR_INVALID_LIBRARY_KEY = 802,
    PROJECT_ERROR_DUPLICATE_LIBRARY_KEY = 803,
    PROJECT_ERROR_LIBRARY_NOT_FOUND = 804,
    PROJECT_ERROR_INVALID_LIBRARY_RULE = 805,
} ProjectDiagnosticCode;
```

- 定位入口配置失败用 `1–3`。已加载配置的编码和 TOML 语法错误分别用 `4`、`5`。一般字段错误用 `100–105`。有专用编号时优先选用，例如嵌套 `not` 用 `205`。
- 依赖键非法、目标目录或配置缺失、重复指向、成环依次用 `400–403`。定位字段不满足二选一用 `404`。仓库根路径格式错误、生效时仓库根不可用或 `repo` 不满足严格子目录要求用 `405`。同项目同一依赖键多次生效用 `406`（填充 `related`）。根路径格式错误时，`primary.field` 为 `repo_root`，`primary.path` 保留传入的路径。嵌入键非法用 `700`，生效文件缺失或非普通文件用 `701`，同项目同一嵌入键多次生效用 `702`（填充 `related`）。
- 受限相对路径格式错误（含跨宿主拒绝的前导 `/`、`..`、Windows 盘符前缀及 `\`）用 `500`，符号链接或目录越出项目根（含 `[embed]` 与 `[library]` 的 `path` 及文件选择命中的文件符号链接）用 `501`。应存在的源码/测试目录缺失或非目录用 `502`，本项目声明的输入目录、嵌入/库路径或部署正向模式静态前缀与输出重叠用 `503`。物理源码重复用 `507`，跨项目及配置文件与输出冲突用 `508`。文件系统访问失败用 `509`，其他非法定位路径用 `510`。
- 纯排除规则指定目标字段用 `600`，前缀无法剥离或剥离后路径为空用 `601`。映射之间冲突用 `602`，与产物冲突用 `603`。由驱动完成的配置检查也保留项目阶段编号和冲突双方。
- `[library]` 的系统库/框架名非法用 `800`，`kind = "framework"` 在非 macOS 目标生效用 `801`，逻辑库键非法用 `802`，同项目同一库键多次生效用 `803`（填充 `related`），生效的本地库 `path` 缺失或非普通文件用 `804`，规则违反 `path`/`system` 二选一或 `framework` 搭配 `path` 用 `805`。

`Diagnostic.source` 指向已登记的相关配置记录，无法登记时为 `NULL` 且 `span` 为 `{0, 0}`。已知位置使用配置内容的左闭右开字节范围。解析器只能给出行时取对应行，无法可靠定位时使用零宽范围并提供字段或文件标识。

`primary` 保存配置路径、字段标识及相关文件路径，不适用的字符串置空。字段标识与诊断范围共同定位条目，例如 `copy_to_output.select[1]`。跨项目、重复或路径冲突须同时提供 `related`，列出另一方的配置和相关标识。配置未读入时仍保留请求路径。由驱动层组合编号、上下文和位置生成可读诊断。

## 8. 验收场景

单元测试使用独立临时项目树，覆盖成功结果、诊断和生命周期。涉及产物选择、归档、链接和实际部署的场景由驱动层集成测试验收。以下为验收目标，不代表测试执行记录。

| 编号 | 场景 | 预期 |
| --- | --- | --- |
| API-01 | 仅重复包含公开接口，检查入口函数指针类型 | C17 独立编译通过，无 TOML 类型泄漏 |
| API-02 | 分别传入非法必需指针或越界枚举 | 独立进程中调用 abort() |
| API-03 | 同一配置快照依次加载 debug 和 release | 两个图独立，第一次结果仍可读 |
| API-04 | 在只读目录加载合法项目 | 成功，不创建输出目录，不产生标准流输出 |
| API-05 | 无生效仓库依赖，仓库根为空、相对路径或未规范化 | 均报 405，合法但不存在的仓库根可用 |
| CONFIG-01 | 入口配置基名错误、文件缺失、配置为目录 | 分别报 1、2、2 |
| CONFIG-02 | 空配置，src 为空目录 | 成功，默认基本名 output，目录 build，源码为空 |
| CONFIG-03 | 空配置，src 不存在 | 502 |
| CONFIG-04 | 元信息含自定义嵌套表和非推荐类型 | 接受，项目身份和默认输出不变 |
| CONFIG-05 | 等价的普通表、内联表、点分键并更改键顺序 | 交付图的逻辑内容和顺序相同 |
| CONFIG-06 | 未知顶层表、未知 build 字段、选择规则缺 files | 依次报 100、101、102 |
| CONFIG-07 | 非法 UTF-8、合法 UTF-8 的无效 TOML | 分别报 4、5，提供配置位置 |
| CONFIG-08 | output 为空、以点开头或含斜杠 | 105 |
| CONFIG-09 | 未生效规则仍含未知字段或非法模式 | 分别报 101、504 |
| CONFIG-10 | 未生效的依赖条目包含空路径 | 配置错误 |
| CONFIG-11 | 路径或文件模式含转义后的 NUL | 拒绝整个字段，不按截断后的内容访问文件 |
| CONFIG-12 | 路径包含 `$HOME`、`%USERPROFILE%` 或 `~` | 按字面值定位 |
| CONFIG-13 | 含开头单个 UTF-8 BOM 的配置与含双 BOM 的配置 | 前者成功加载，后者报 5 |
| CONFIG-14 | 非 Windows 宿主上受限相对路径使用 `D:/src` 或含 `\` | 500 |
| COND-01 | 空目标数组、局部通配、合法模式全部不匹配 | 依次报 200、201、202 |
| COND-02 | 入口支持目标但有效依赖不支持 | 202，指出依赖配置 |
| COND-03 | 仅未生效的依赖不支持目标 | 不加载该项目 |
| COND-04 | 空条件、空枚举数组、未知字段、test 非布尔值 | 依次报 203、203、101、103 |
| COND-05 | not 内再次出现 not | 205 |
| COND-06 | os 为 linux 或 macos，且 not 整体否定 debug 与 test 同时成立 | 匹配 Linux 的普通 debug 构建，不匹配入口测试 debug 构建 |
| COND-07 | 入口测试构建与依赖均声明测试条件 | 仅入口的 test 为真，依赖的生产规则仍按假求值 |
| COND-08 | 测试表内 test 为假且目录不存在 | 合法，未要求访问目录 |
| COND-09 | 目标不受编译器支持，且依赖成环 | 驱动先拒绝目标。若仅项目限制不匹配，则先报环 |
| DEP-01 | path 和 repo 均无或同时提供，条件为假 | 404 |
| DEP-02 | 使用 never 与 nevermore 作为依赖键 | 前者 400，后者允许 |
| DEP-03 | repo 指向 .，条件为假 | 405 |
| DEP-04 | 仓库不存在且无生效 repo 条目 | 合法，不访问仓库 |
| DEP-05 | 仓库项目通过相对 path 引用兄弟项目 | 按声明方项目根定位 |
| DEP-06 | 生效依赖指向缺配置的目录 | 401 |
| DEP-07 | 同一项目用 path 和 repo 指向同一项目 | 402，标明两个依赖键 |
| DEP-08 | 同一目标有两个键但仅一个生效 | 成功，仅交付有效边 |
| DEP-09 | 自依赖、跨多项目环、仅不生效边可闭环 | 前两者 403，后者成功 |
| DEP-10 | 第 4 节的两张图，分别移动仓库并逆序书写依赖 | 分别保持 A,B,D,C 与 A,B,C,D，入口无传递键 |
| DEP-11 | 同一节点既经 z 直接到达又经 a、b 间接到达 | 规范依赖键路径取 [z]，仍须等所有依赖方排完 |
| DEP-12 | 嵌套项目位于源码树中，未声明为依赖 | 不会自动入图或隐式排除其源码 |
| DEP-13 | 生效的仓库依赖经目录链接指向仓库外 | 405 |
| DEP-14 | `[dependency]` 缺 `select`、使用旧表键写法、规则缺 `key`、互斥 `when` 复用同 `key`、同 `key` 两次生效 | 前三者依次报 102、101、102；互斥复用成功；两次生效报 406（含 `related`） |
| EMBED-01 | 两个不同生效嵌入键指向同一普通文件（含保留字 `never`）；同一键在互斥 `when` 下指向不同文件 | 成功，按 `key` 升序交付生效映射 |
| EMBED-02 | 嵌入键含连字符、有效文件缺失、同项目同键重复生效 | 分别报 700、701、702（含 `related`） |
| EMBED-03 | 文件缺失但条件为假 | 不交付该键 |
| EMBED-04 | 未生效嵌入文件落在本项目输出根内 | 503 |
| EMBED-05 | 生效嵌入文件经符号链接指向本项目根外 | 501 |
| FILES-01 | select 为空、仅排除或正向规则均不生效，目录缺失 | 成功，空集合 |
| FILES-02 | 生效正向模式无匹配或被全部排除，目录缺失 | 502 |
| FILES-03 | 同一模式匹配 b.ae、a.ae，再排除后重新加入 a.ae | 结果 b.ae、a.ae |
| FILES-04 | 根和子目录均有 .ae 文件，包含隐藏文件 | `**/*.ae` 匹配两层，隐藏文件正常参与 |
| FILES-05 | ? 匹配单个汉字，*.ae 遇到 A.AE | 前者匹配，后者不匹配 |
| FILES-06 | 选中非 .ae 文件，再在另一场景中最终排除它 | 前者 505，后者合法 |
| FILES-07 | 选中源码的父目录为 never，或只有文件名为 never.ae | 前者 506，后者合法 |
| FILES-08 | 生产和测试目录相同，最终集合不相交 | 合法，分别交付两组逻辑相对路径 |
| FILES-09 | 两组源码选中同一文件，或同项目通过硬链接选中两次 | 507，指出两个逻辑来源 |
| FILES-10 | 不同项目选中同一物理文件 | 各保留独立项目内单元 |
| FILES-11 | 本项目输出根与未生效测试目录重叠，或 `[library]` `path` / `[copy_to_output]` 正向模式前缀落入 `build.dir` | 503 |
| FILES-12 | 实际输出根包含依赖项目生效的 `[library]` `path` / `[copy_to_output]` 正向模式前缀，或与依赖有效源码目录重叠 | 508 |
| FILES-13 | 输入中出现目录符号链接 | 枚举不进入该目录 |
| FILES-14 | 输出目录尚不存在，已有父目录经链接越出项目 | 501 |
| FILES-15 | 相同项目树位于不同宿主目录 | 逻辑源码路径和链接顺序一致 |
| FILES-16 | 文件选择命中的文件符号链接指向项目根外，以及指向项目根内 | 前者 501，后者合法 |
| FILES-17 | 模式含 `[a-z]`/`{a,b}`、`assets/**` 遇到普通文件 `assets`、单独 `**`；以及根遍历自动跳过已存在的 `build/` 目录 | 特殊括号按字面匹配，`assets/**` 不匹配该文件，`**` 匹配全部非输出区文件，跳过 `build/` |
| FILES-18 | 模式含 `a/`、`./a.ae`、`a//b.ae`、`!../a.ae` 或 `\`；`files = "**"` 选中 `A.AE` | 前五者报 504，后者报 505 |
| LIB-01 | `[library]` 混合声明本地 `static`/`dynamic`（`path`）、系统 `static`/`dynamic`、macOS `framework` 与匿名链接库；跨平台共享同一 `key`（互斥 `when`） | 严格按 `select` 顺序交付；本地库交付相对项目根的 `rel_path` 与 `abs_path`；跨项目按拓扑序传递不合并删除 |
| LIB-02 | `[library]` 含 `dir` 字段、缺少 `kind`、`path` 与 `system` 同缺或同有、`framework` 搭配 `path` | 分别报 101、102、805、805 |
| LIB-03 | `key` 为保留字/非法标识符；系统名非法（含 `when` 为假）；非 macOS 生效 `framework`；同项目同 `key` 两次生效；生效 `path` 缺失或非普通文件 | 分别报 802、800、801、803（含 `related`）、804 |
| OUTPUT-01 | 两个项目使用相同产物基本名 | 依赖库名称稳定且互不覆盖 |
| OUTPUT-02 | 入口和依赖均有 `[library]` 声明 | 各项目依次链接本项目产物及本项目 `libraries`，均不自动部署；无 `dir` 的 `[copy_to_output]` 按项目根部署动态库与资源 |
| OUTPUT-03 | 不同部署规则将同一源写到两个目标，随后纯排除 | 两个映射均删除，其他项目不受影响 |
| OUTPUT-04 | 正向规则内排除前一规则已选文件 | 不删除前一规则映射 |
| OUTPUT-05 | 纯排除带 to，或 strip_prefix 不匹配父目录／剥离整个文件名 | 分别报 600、601 |
| OUTPUT-06 | 相同目标、assets 与 assets/a、assets 与 assets2/a | 前两者 602，后者允许 |
| OUTPUT-07 | Windows 或 macOS 目标下文件名仅大小写不同 | 602，宿主大小写敏感时也适用 |
| OUTPUT-08 | 部署与测试可执行文件同名 | 加载时报 603 |
| OUTPUT-09 | 部署与普通构建的 MSVC 导入库同名（含无 `@export` 动态库） | 确定动态库产物后、代码生成前报 603 |
| OUTPUT-10 | 入口声明 gui，分别构建 Windows 普通程序和测试程序 | 普通程序使用 gui，测试程序使用 console |
| OUTPUT-11 | `strip_prefix = "."` | 保留源文件逻辑相对路径 |
| OUTPUT-12 | 依赖静态库派生名称发生冲突 | 确定性消解，无法消解时报构建错误 |
