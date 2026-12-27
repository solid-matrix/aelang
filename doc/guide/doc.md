# 文档注释指南

aelang 使用 `///` 文档注释与目录内 `doc.md` 编写 API 文档，并通过 `ae doc` 生成标准 Markdown 文档。

---

## 1. `///` 写在哪里

- **紧贴顶层声明正上方**：`///` 仅附着在顶层声明（`struct`、`union`、`variant`、`enum`、`let`、`func`，含类型关联声明）上方；若声明带 `@public` 等注解行，`///` 写在注解行正上方，中间**不能空行或夹入 `//`**。
- **其余位置一律用 `//`**：结构体字段、变体分支、枚举成员、函数参数、函数体内及行尾不支持 `///`；分隔线也请使用 `// ---` 而非 `////`。

```ae
/// 在 `s` 中从左向右查找字节 `needle`，返回首次出现的下标；未找到时返回 `Option::None`。
@public
func String::index_of_byte(s: String, needle: u8): Option$[usize]
```

---

## 2. 文档内容怎么写

`///` 正文为纯 CommonMark（不引入 `@param` / `@return` 等专有标签），每行剥离 `///` 及至多 1 个前导空格：

- **首段即摘要**：首个空行前的一句话会进入目录索引表，建议直接陈述行为与返回值；
- **正文中用反引号引用符号**：简单函数直接在正文点名参数（如 `` `dst` ``、`` `len` ``）即可，无需机械罗列参数表；
- **按需使用约定 `##` 小节**（`ae doc` 生成文档时会自动将 `##` 调整到对应嵌套层级，且不会改动代码块内的 `#`）：

| 小节 | 何时使用 | 建议写法 |
| --- | --- | --- |
| `## Fields` / `## Variants` / `## Members` | 类型的公开字段、变体分支或枚举成员需要解释时 | `- \`名称\`: 说明` |
| `## Parameters` / `## Returns` | 参数多、约束复杂或返回分支需展开时 | `- \`参数名\`: 说明` |
| `## Traps` | 函数在特定前置条件违背时会触发 `trap` | 说明触发条件 |
| `## Safety` | 违反前置条件会导致未定义行为（UB） | 说明调用方须保证的约束 |
| `## Ownership` | 涉及资源所有权转移、配对释放或借用生命周期 | 说明释放函数（`destroy`/`close`/`free`） |
| `## Examples` | 展示最小用法示例（仅静态展示，不执行；回归验证请写 `@test`） | ```` ```ae ... ``` ```` |

### 书写示例

```ae
/// 分配一块满足指定大小与对齐要求的未初始化内存。
///
/// ## Parameters
/// - `self`: 分配器实例引用。
/// - `size`: 请求的字节数，允许为 `0u`。
/// - `align`: 对齐字节数，必须为 2 的幂。
///
/// ## Returns
/// 成功时返回已对齐起始地址；内存不足时返回 `ErrorKind::OutOfMemory`。
///
/// ## Traps
/// 当 `align` 不是 2 的幂时触发 trap。
///
/// ## Ownership
/// 调用方须通过同一 `Allocator` 的 `raw_free` 归还内存。
@public
func Allocator::raw_alloc(self: &Allocator, size: usize, align: usize): Result$[&u8, Error]
```

```ae
/// 流或文件的定位目标。
///
/// ## Variants
/// - `Start`: 从起始位置向后偏移的无符号字节数。
/// - `Current`: 相对当前位置的有符号字节偏移。
/// - `End`: 相对总长度末尾的有符号字节偏移。
@public
variant SeekPos: u8 {
    Start: u64,
    Current: i64,
    End: i64,
}
```

---

## 3. 项目与命名空间概览（`doc.md`）

在源码目录中放置普通 Markdown 文件 `doc.md`，即可为整个项目或子命名空间添加概览说明：

- `src/doc.md`（或 `<sources.dir>/doc.md`）：项目与根命名空间概览；
- `src/<子目录>/doc.md`（如 `src/io/doc.md`）：对应子命名空间概览（首段同时作为首页导航表摘要）。

> 建议直接从概述正文写起，不必重复写 `# 标题`（页面标题由 `ae doc` 生成）。`ae doc` 不会读取 `README.md`，也绝不读取 `project.ae.toml` 中的 `[project]` 字段。

---

## 4. 使用 `ae doc`

```text
ae doc [-p <path>] [--target <os>-<arch>-<abi>] [--mode <debug|release>] [-o <dir>] [--internal] [--check]
```

常用用法：

- `ae doc`：为当前项目生成 Markdown 文档，默认输出至 `<build.dir>/doc/`；
- `ae doc -o docs/api`：指定输出目录；
- `ae doc --internal`：同时导出 `@internal` 声明与私有字段（默认仅导出 `@public`，含私有字段的公开结构体末尾自动标 `// private fields`，`@test` 始终忽略）；
- `ae doc --check`：不写盘，仅检查错位或悬空 `///` 注释（存在告警时退出码为 `1`，适合 CI）；
- `ae doc --target windows-x86_64-gnu`：在任意宿主机上按指定目标平台生成条件编译文档（无需链接或 sysroot）。

### 输出文件布局

所有文件平铺在输出目录同一层，零命名冲突：

```text
build/doc/
├── doc.md              # 项目概览（src/doc.md）+ 全部子命名空间索引 + 根命名空间 API
├── io.doc.md           # io 命名空间 API
└── io.windows.doc.md   # io::windows 命名空间 API
```

没有子命名空间的项目仅生成单个 `doc.md`。
