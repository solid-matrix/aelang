# COMPILER common

## 1. 范围

`common`（CMake target：`solid_common`）是 SOLID-LANG 编译器的通用基础设施模块，向 `project`、`syntax`、`semantic`、`ir` 与 `cli` 提供内存分配、Arena、泛型只读视图、泛型动态数组、字节视图、源码管理与结构化诊断数据。模块边界与构建约束见 [COMPILER overview](./COMPILER%20overview.md)。

第 2～10 节规定可供调用方依赖的公开接口与行为契约，第 11 节给出黑盒验收用例。未在本文档中承诺的内部实现细节不作为验收依据。

---

## 2. 公开 API 契约

### 2.1 类型、命名与索引

- 公开接口严格遵守 **C17**。
- 公共函数以 `solid_` 开头，公开宏以 `SOLID_` 开头；泛型容器宏生成的函数使用调用方指定的 `prefix`。
- 除另有说明外，长度、数量、容量、索引和字节偏移均使用 `size_t`。
- 索引从 `0` 开始，范围区间统一采用左闭右开 `[begin, end)`，源码行号和列号均从 `1` 开始。

### 2.2 错误、前置条件与 I/O 约束

具体接口明确规定的空操作、查询失败、范围错误与可恢复错误优先于通用前置条件。Debug 与 Release 构建下的公开行为保持一致。

| 情形 | 调用方可观察的结果 |
| --- | --- |
| 合法的空输入 | 按对应接口的空值约定返回 |
| 未命中或可恢复的范围错误 | 按具体接口返回 `NULL` 或 `false`，遵守输出参数不变约定 |
| 源文件登记失败 | 返回 `NULL`，按第 9 节设置 `errno` |
| 内存不足（OOM）、分配尺寸或容器容量计算溢出 | 立即调用 `abort()`；登记源码时可报告的尺寸溢出按第 9 节处理 |
| 可检测的前置条件错误 | 立即调用 `abort()`，包括必需指针为 `NULL`、零尺寸分配、非法容器区间、空 Vector 弹出等（各接口已定义的可恢复情况除外） |
| 无法可靠检测的非法内存使用 | 不提供行为保证，包括悬空指针、重复释放、跨分配域释放/重分配、虚报缓冲区长度、非法别名与数据竞争 |

- 除各接口明确承诺的情况外，调用后 `errno` 的值未指定。
- `common` 不向 `stdout` 或 `stderr` 写入任何诊断或日志文本。
- `common` 不维护影响公开语义的可变全局状态。

### 2.3 所有权与并发

- 创建者负责销毁，借用者不得销毁借入的对象；视图不延长底层存储生命周期。
- 底层对象未被并发修改或销毁时，允许多个线程并发只读访问。
- 调用方负责同步同一可变容器的写操作与其他并发访问；不同容器可独立使用，并须遵守其所属 Arena 的并发约束。

---

## 3. 公开头文件

六个公开头文件均可单独包含、重复包含或按任意顺序组合包含，并自行引入所需的标准库头文件。下表仅列出 `common` 模块内依赖：

| 头文件 | 公开内容 | 模块内依赖 |
| --- | --- | --- |
| `<solid/common/memory.h>` | 普通堆分配 API、`Arena` 类型及 Arena 分配/复制 API | 无 |
| `<solid/common/slice.h>` | 类型化只读连续数组视图宏 | `memory.h` |
| `<solid/common/vector.h>` | 类型化可变动态数组宏 | `memory.h` |
| `<solid/common/string_view.h>` | 只读、非拥有型字节视图 `StringView` | 无 |
| `<solid/common/source.h>` | `SourceManager`、`Source`、`SourceLocation`、`Span` 及相关 API | `string_view.h` |
| `<solid/common/diagnostic.h>` | `Diagnostic`、`DiagnosticStage`、`DiagnosticSeverity`、`DiagnosticCode`、`DiagnosticSlice`、`DiagnosticVector` | `source.h`、`slice.h`、`vector.h` |

---

## 4. `memory.h`

调用者可选择普通堆上的独立分配，或将一组对象交给同一个 `Arena` 统一管理。两类分配域的指针不可混用。

```c
#ifndef SOLID_COMMON_MEMORY_H
#define SOLID_COMMON_MEMORY_H

#include <stddef.h>

typedef struct Arena Arena;

void *solid_malloc(size_t size);
void *solid_calloc(size_t count, size_t size);
void *solid_realloc(void *ptr, size_t size);
void *solid_mallocn(size_t count, size_t size);
void *solid_reallocn(void *ptr, size_t count, size_t size);
void solid_free(void *ptr);

Arena *solid_arena_create(void);
void solid_arena_destroy(Arena *arena);
void *solid_arena_malloc(Arena *arena, size_t size);
void *solid_arena_calloc(Arena *arena, size_t count, size_t size);
void *solid_arena_realloc(Arena *arena, void *ptr, size_t new_size);
void *solid_arena_mallocn(Arena *arena, size_t count, size_t size);
void *solid_arena_reallocn(Arena *arena, void *ptr, size_t count, size_t size);

void *solid_arena_memdup(Arena *arena, const void *src, size_t size);
char *solid_arena_strndup(Arena *arena, const char *src, size_t length);

#endif
```

### 4.1 分配、重分配与释放

下列尺寸、溢出与失败规则同时适用于普通堆与 `Arena`：

- 零尺寸分配或重分配（含 `count == 0` 或 `size == 0`）立即调用 `abort()`；零尺寸不代表释放。
- 数组乘法 `count * size` 溢出或 OOM 时立即调用 `abort()`，调用者无需检查返回值为 `NULL`。
- 尺寸有效时，普通堆与 Arena 的 `realloc(NULL, size)` 等价于对应的 `malloc(size)`，`reallocn(NULL, count, size)` 等价于对应的 `mallocn(count, size)`。
- `solid_free(NULL)` 为空操作。
- 传给释放或重分配接口的非空指针必须仍然有效，且来自对应的普通堆或同一个 `Arena`。
- 普通堆、`Arena` 与 C 标准库的 `malloc`/`free` 接口严禁混用。

### 4.2 Arena 复制便利接口

- **`solid_arena_memdup(arena, src, size)`**：
  - `arena == NULL`、`src == NULL` 或 `size == 0` 时立即调用 `abort()`。
  - 在 `arena` 中分配 `size` 字节（满足基本对齐）并按字节复制 `src[0..size)`，返回新地址。
- **`solid_arena_strndup(arena, src, length)`**：
  - `arena == NULL` 或 `length == SIZE_MAX`（`length + 1` 溢出）时立即调用 `abort()`。
  - 当 `length > 0` 且 `src == NULL` 时立即调用 `abort()`；当 `length == 0` 时允许 `src == NULL`。
  - 在 `arena` 中分配 `length + 1` 字节，按字节原样复制 `src[0..length)`（不因中间 NUL 字节提前截断），并在偏移 `length` 处写入 `'\0'`，返回非 `NULL` 的 NUL 结尾 C 字符串指针。

### 4.3 Arena 所有权与并发

- `Arena` 是不透明类型。`solid_arena_create()` 返回新 `Arena`，创建失败时调用 `abort()`。
- `solid_arena_destroy(arena)` 一次性释放该 `Arena` 中全部分配的存储，所有关联指针与视图随即失效；`solid_arena_destroy(NULL)` 为空操作。
- `Arena` 不提供单独释放或重置操作。所有接受 `Arena *` 的分配、重分配与复制接口遇到 `NULL` 时均立即调用 `abort()`。
- `solid_arena_realloc` 与 `solid_arena_reallocn` 只接受 `NULL` 或同一 `Arena` 内仍然有效的指针。
- `Arena` 的创建者负责销毁，借用者不得销毁调用者的 `Arena`。
- 普通堆支持多线程独立调用。单个 `Arena` 归属于创建它的线程，所有分配、重分配、复制与销毁操作须在该线程串行执行，不支持多线程并发操作同一 `Arena`；不同线程可各自创建并使用独立的 `Arena`。在所有写操作与分配结束且 `Arena` 保持存活期间，其中已发布的只读对象可被多线程并发读取。

### 4.4 初始化、内容保留与对齐

- 有效分配成功时均返回非 `NULL` 指针；同时存活的独立分配区域互不重叠。
- `malloc`、`mallocn` 及其 Arena 版本返回未初始化存储。
- `solid_calloc` 与 `solid_arena_calloc` 将分配区域的全部字节初始化为全零位（all-bits-zero）；这仅描述字节初始化，不承诺所有 C 类型的全零位表示均等同于其语义零值。
- `solid_realloc`、`solid_reallocn` 及其 Arena 版本保留前 `min(old_size, new_size)` 个字节，新增区域未初始化；成功后只能使用返回的新指针，即使地址数值未变化，也不得继续使用旧指针及其派生指针。
- 普通堆与 Arena 的所有分配与重分配结果均满足 C 的基本对齐要求（`alignof(max_align_t)`），不提供超额对齐（over-aligned）分配 API。

---

## 5. 泛型容器通用契约

`slice.h` 与 `vector.h` 两组宏相互独立，各提供跨翻译单元与单文件私有两种实例化方式：

- **跨翻译单元共享**：在头文件中调用一次 `DECLARE`（末尾带分号），在且仅在一个 `.c` 编译单元中调用一次对应的 `DEFINE`（末尾不带分号）。各实例的 `Name` 与 `prefix` 必须是在项目内不冲突的合法 C 标识符。
- **单文件私有**：在单个 `.c` 编译单元内部直接调用一次 `DEFINE_STATIC`（末尾不带分号，无需单独调用 `DECLARE`），一次性定义结构体与 `static inline` 函数（内部链接，不暴露全局符号，且在严格警告选项下不会触发 `-Wmissing-prototypes` 或 `-Wunused-function`）。

```c
SOLID_SLICE_DECLARE(Name, prefix, Type);
SOLID_SLICE_DEFINE(Name, prefix, Type)
SOLID_SLICE_DEFINE_STATIC(Name, prefix, Type)

SOLID_VECTOR_DECLARE(Name, prefix, Type);
SOLID_VECTOR_DEFINE(Name, prefix, Type)
SOLID_VECTOR_DEFINE_STATIC(Name, prefix, Type)
```

- `Type` 必须为具备基本对齐要求、可按值存储、复制、传参和返回并满足赋值要求的完整对象类型（支持整型、浮点、枚举、指针、结构体和联合体；排除 `void`、数组、函数、不完整类型及超额对齐类型）。复杂声明或包含逗号的类型须先定义 `typedef` 别名。
- 所有元素按值浅拷贝；容器不调用析构函数，也不接管指针元素所指对象的所有权。指针元素允许为 `NULL`，多个容器可引用同一对象。`clone` 仅复制容器自身存储。
- 接收 `Arena *` 的容器接口即使处理空输入也要求 `arena != NULL`，否则立即调用 `abort()`。
- 当 `Type` 为 `const SyntaxNode *` 时：
  - `Slice` 的 `data` 类型为 `const SyntaxNode *const *`（元素槽位本身只读）；
  - `Vector` 的 `data` 类型为 `const SyntaxNode **`（允许替换槽位）；
  - 两者均不可通过该指针修改节点内容。

---

## 6. `slice.h`

`XxxSlice` 是只读、非拥有的连续数组视图，按值保存 `data` 和 `count`。复制视图仅复制指针与元素数量，底层存储必须在视图使用期间保持有效。文本字节序列统一使用 `StringView`。

### 6.1 宏与公开类型

```c
typedef struct Name {
    Type const *data;
    size_t count;
} Name;

Name prefix_make(Type const *data, size_t count);
Name prefix_subslice(Name slice, size_t begin, size_t end);
bool prefix_is_empty(Name slice);
Type const *prefix_first(Name slice);
Type const *prefix_last(Name slice);
Name prefix_clone(Arena *arena, Name slice);
```

- `Slice` 按值传递与返回，调用方可直接读取 `data` 与 `count`。`Slice` 不持有 `Arena`。
- 空视图统一规范表示为 `{NULL, 0}`；非空视图的 `data` 指向至少 `count` 个连续有效元素。

### 6.2 公开操作

| 操作 | 行为 |
| --- | --- |
| `make` | `count == 0` 时无论 `data` 是否为 `NULL` 均返回 `{NULL, 0}`；`count > 0` 时保留原指针，`data == NULL` 则调用 `abort()`。 |
| `subslice` | 返回共享底层存储的区间 `[begin, end)`。要求 `begin <= end && end <= slice.count`，违背则调用 `abort()`。空区间返回 `{NULL, 0}`；非空结果返回 `{slice.data + begin, end - begin}`。 |
| `is_empty` | 返回 `slice.count == 0`。 |
| `first` | 非空时返回 `&slice.data[0]`，空时返回 `NULL`。 |
| `last` | 非空时返回 `&slice.data[slice.count - 1]`，空时返回 `NULL`。 |
| `clone` | 按原顺序将元素浅拷贝到目标 `arena`；非空结果使用独立数组（即使目标与原存储处于同一 `Arena`）。空视图直接返回 `{NULL, 0}`，不执行零尺寸分配（但仍要求 `arena != NULL`）。 |

- `first` 与 `last` 返回 `Type const *`，其有效期受底层存储约束。仅 `clone` 可能分配存储。
- 向 `subslice`、`first`、`last` 或 `clone` 传入非法 `Slice`（`slice.count > 0 && slice.data == NULL`）时，立即调用 `abort()`。

### 6.3 实例化示例

```c
/* diagnostic.h，位于 Diagnostic 定义之后 */
SOLID_SLICE_DECLARE(DiagnosticSlice, solid_diagnostic_slice, Diagnostic);
SOLID_VECTOR_DECLARE(DiagnosticVector, solid_diagnostic_vector, Diagnostic);

/* diagnostic.c */
SOLID_SLICE_DEFINE(DiagnosticSlice, solid_diagnostic_slice, Diagnostic)
SOLID_VECTOR_DEFINE(DiagnosticVector, solid_diagnostic_vector, Diagnostic)
```

---

## 7. `vector.h`

`XxxVector` 是构建阶段使用的可变动态数组，保存 `Arena *arena`、元素指针 `data`、`size_t count` 与 `size_t capacity`。`Vector` 借用调用者提供的 `Arena`，所有扩容与收缩均使用同一 `Arena`。

### 7.1 宏与公开类型

```c
typedef struct Name {
    Arena *arena;
    Type *data;
    size_t count;
    size_t capacity;
} Name;

Name prefix_make(Arena *arena);
void prefix_reserve(Name *vector, size_t capacity);
void prefix_push(Name *vector, Type item);
Type prefix_pop(Name *vector);
void prefix_append(Name *vector, Type const *data, size_t count);
void prefix_clear(Name *vector);
bool prefix_is_empty(const Name *vector);
Type *prefix_first(Name *vector);
Type *prefix_last(Name *vector);
void prefix_shrink_to_fit(Name *vector);
Name prefix_clone(Arena *arena, const Name *vector);
```

- 有效 `Vector` 始终满足不变量：`arena != NULL`、`count <= capacity`，且 `capacity == 0` 当且仅当 `data == NULL`。
- 仅 `[0, count)` 为有效元素；调用方可直接修改有效元素，但须维持容器元数据不变量。
- 所有接收 `Name *` 或 `const Name *` 的函数遇到 `NULL` 时均立即调用 `abort()`。

### 7.2 公开操作

| 操作 | 公开行为 |
| --- | --- |
| `make` | 绑定传入的非 `NULL` `arena`；初始 `data == NULL`、`count == capacity == 0`，不分配元素存储。 |
| `reserve` | 请求容量不超过当前 `capacity` 时无操作；否则扩至至少请求值，保持既有元素、顺序与数量。 |
| `push` | 在末尾追加一个元素，`count` 加 1。 |
| `pop` | 返回并移除最后一个元素，`count` 减 1，保留 `capacity` 与数组地址；空容器调用 `pop` 时 `abort()`。 |
| `append` | 按输入顺序追加 `count` 个连续元素，`count` 增加指定值。 |
| `clear` | 将 `count` 置零；`arena`、`data` 与 `capacity` 保持不变，不保证清零旧内容。 |
| `is_empty` | 返回 `vector->count == 0`。 |
| `first` / `last` | 空时返回 `NULL`；非空时分别返回 `&vector->data[0]` 与 `&vector->data[vector->count - 1]`，允许修改元素。 |
| `shrink_to_fit` | 空时或 `capacity == count` 时无操作；其余情况下收缩至 `capacity == count`，保持元素、顺序与数量。 |
| `clone` | 绑定目标 `arena`，保留元素顺序与数量。非空时分配独立数组且 `capacity == count`；空时返回 `{arena, NULL, 0, 0}`（即使原数组曾预留容量）。 |

- `append` 追加零个元素时为空操作，允许 `data == NULL`；`count > 0` 时要求 `data != NULL`，否则调用 `abort()`。
- 非空源区间不得与目标 `Vector` 的底层存储重叠（含自身追加或自身子区间追加）；由调用方保证，不要求运行时检测重叠。

### 7.3 容量、生命周期与视图构造

- `push` 与 `append` 在容量足够时不得重新分配，容量不足时自动扩容；不规定首次容量和增长倍率。数量加法、容量或字节数计算溢出时立即调用 `abort()`。
- `Vector` 无单独销毁函数，存储随所属 `Arena` 统一回收。未触发重分配的操作保留已有元素地址；发生扩容或收缩后须重新获取元素指针与视图。
- 按值复制 `Vector` 仅复制字段，禁止将两个副本作为独立可变容器使用；需要独立副本时使用 `clone`。
- 从已构建完成的 `Vector` 构造只读 `Slice` 视图时，直接调用对应的 `Slice` `make` 函数：

```c
DiagnosticSlice diagnostics = solid_diagnostic_slice_make(
    vector.data, vector.count
);
```

- 当 `vector.count == 0` 时，即使 `vector` 保留容量，`make` 仍返回 `{NULL, 0}`。若临时构建 `Arena` 先于结果销毁，应先将元素 `clone` 至结果 `Arena` 再发布视图。

---

## 8. `string_view.h`

```c
#ifndef SOLID_COMMON_STRING_VIEW_H
#define SOLID_COMMON_STRING_VIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct StringView {
    const uint8_t *data;
    size_t length;
} StringView;

#define SOLID_STRING_VIEW_LIT(literal) \
    ((StringView){ .data = (const uint8_t *)("" literal), .length = sizeof("" literal) - 1 })

StringView solid_string_view_from_cstr(const char *cstr);

bool solid_string_view_is_valid(StringView view);
bool solid_string_view_is_empty(StringView view);

bool solid_string_view_subview(
    StringView view,
    size_t offset,
    size_t length,
    StringView *out
);

bool solid_string_view_equal(StringView lhs, StringView rhs);
int solid_string_view_compare(StringView lhs, StringView rhs);

bool solid_string_view_starts_with(StringView view, StringView prefix);
bool solid_string_view_ends_with(StringView view, StringView suffix);

bool solid_string_view_find(
    StringView view,
    StringView needle,
    size_t *out_offset
);

#endif
```

### 8.1 表示与不变量

- `StringView` 是连续字节序列的只读、非拥有型视图，按值复制不复制底层字节。
- `length` 为字节数（非 Unicode code point 数或显示宽度）。
- 表示不变量：`length == 0 || data != NULL`。空视图的规范初始化为 `{NULL, 0}`；空视图不代表“缺失”，需要可选语义时应另设状态。
- `solid_string_view_is_valid` 仅检查表示不变量 `length == 0 || data != NULL`，不验证内存可读性或生命周期。
- 不要求 NUL 结尾，允许内嵌零字节，所有操作均按无符号字节处理。

### 8.2 构造与操作

- `SOLID_STRING_VIEW_LIT(literal)` 仅限用于 C 字符串字面量，借助 `"" literal` 拼接在编译期拒绝误传 `const char *` 指针变量，在编译期计算长度 `sizeof("" literal) - 1`，零运行时开销且可用于静态初始化器。
- `solid_string_view_from_cstr(cstr)` 遇到 `NULL` 时调用 `abort()`；否则返回 `{(const uint8_t *)cstr, strlen(cstr)}`，空 C 字符串也保留原地址。任意字节缓冲区可直接使用聚合初始化构造。
- `solid_string_view_is_empty(view)` 返回 `view.length == 0`。
- `solid_string_view_subview(view, offset, length, out)` 返回 `[offset, offset + length)` 的借用子视图：
  - 成功返回 `true` 并写入 `out`；原 `data != NULL` 时 `out->data == view.data + offset`（包括末尾空区间），`{NULL, 0}` 的唯一合法子区间 `[0, 0)` 返回 `{NULL, 0}`。
  - 当 `offset > view.length || length > view.length - offset` 时返回 `false` 且不修改 `out`（即使 `offset + length` 超过 `SIZE_MAX` 也按越界处理）。
- `solid_string_view_equal` 按长度与逐字节内容判等；两个空视图相等。
- `solid_string_view_compare` 按无符号字节字典序比较，不受 locale 影响，仅保证返回 `< 0`、`0` 或 `> 0`。
- `solid_string_view_starts_with` / `ends_with` 判断字节前后缀；空前后缀恒匹配。
- `solid_string_view_find(view, needle, out_offset)` 查找 `needle` 首次出现的字节偏移：命中返回 `true` 并写入 `*out_offset`；未命中返回 `false` 且不修改 `*out_offset`；空 `needle` 在偏移 `0` 处匹配。
- 除 `solid_string_view_is_valid` 外，其余操作均要求有效视图与非 `NULL` 输出指针，违背时立即调用 `abort()`。各操作均不分配内存。

### 8.3 文本与编码边界

`StringView` 不执行 UTF-8 验证、Unicode 规范化、大小写折叠或字符级索引；切分子视图按字节边界进行。不保证 NUL 结尾，需要 C 字符串时可配合 `solid_arena_strndup` 转换。

---

## 9. `source.h`

`SourceManager` 是不透明类型，负责登记并持有文本源码与配置文件的路径、字节缓冲区与行起始偏移索引；调用方通过只读 `const Source *` 访问已登记的源文件。`SourceManager` 会剥离开头单个 UTF-8 BOM 并构建行索引，专用于文本源码与配置文件，不用于须原样保留全部字节的 `[embeds]` 二进制嵌入资源。

```c
#ifndef SOLID_COMMON_SOURCE_H
#define SOLID_COMMON_SOURCE_H

#include <stdbool.h>
#include <stddef.h>

#include <solid/common/string_view.h>

typedef struct SourceManager SourceManager;

typedef struct Source {
    const char *path;
    StringView content;

    const size_t *line_starts;
    size_t line_count;
} Source;

typedef struct Span {
    size_t begin;
    size_t end;
} Span;

typedef struct SourceLocation {
    size_t line;
    size_t column;
} SourceLocation;

SourceManager *solid_source_manager_create(void);
void solid_source_manager_destroy(SourceManager *manager);

const Source *solid_source_manager_load_file(
    SourceManager *manager,
    const char *path
);

const Source *solid_source_manager_add_buffer(
    SourceManager *manager,
    const char *path,
    StringView content
);

const Source *solid_source_manager_find_file(
    const SourceManager *manager,
    const char *path
);

bool solid_source_get_location(
    const Source *source,
    size_t offset,
    SourceLocation *out
);

Span solid_span_make(size_t begin, size_t end);
Span solid_span_merge(Span lhs, Span rhs);

#endif
```

### 9.1 所有权与内容稳定性

- `solid_source_manager_create()` 返回独立空管理器，OOM 时调用 `abort()`；`solid_source_manager_destroy(NULL)` 为空操作。
- `Source.path` 是管理器复制并持有的 NUL 结尾路径字符串。
- `Source.content` 指向管理器拥有的只读源码缓冲区，`content.data` 始终非 `NULL`，且保证末尾存在 NUL 哨兵 `content.data[content.length] == 0`。源码有效范围以 `content.length` 为界，内嵌 NUL 不代表 EOF；`content.length` 不含剥离的开头 BOM 与末尾哨兵。
- 已登记的 `Source` 对象地址、路径、源码字节与行索引在 `SourceManager` 整个生命周期内保持稳定，不支持单独卸载、替换或清空。只要 AST、`Diagnostic` 或后续阶段仍持有 `const Source *`，`SourceManager` 就必须保持存活。

### 9.2 BOM、UTF-8 与换行索引

- `load_file` 与 `add_buffer` 仅剥离开头的一个完整 UTF-8 BOM（`EF BB BF`）；文件内部的 BOM、紧随其后的第二个 BOM 及不完整前缀均保留。所有偏移与长度均相对于剥离后的内容。
- 两个入口对相同的原始字节序列必须产生完全一致的 `content`、`line_count` 与 `line_starts`。
- 登记阶段不验证 UTF-8 合法性，也保留内嵌 NUL 字节；非法 UTF-8 与内嵌 NUL 由 `syntax` 阶段报告。
- `line_starts[0] == 0`，每次换行序列后记录下一行起始字节偏移；文件以换行结束时，EOF 偏移同样记为最后一行（空行）的起始位置。
- 支持 `LF`（`\n`）、`CR`（`\r`）与 `CRLF`（`\r\n`），其中 `CRLF` 整体视为一个换行序列。始终满足 `line_count >= 1` 且 `line_starts != NULL`。

### 9.3 输入规则、登记失败与错误优先级

- `load_file` 以二进制模式读取完整普通文件，拒绝目录路径（返回 `NULL` 并保留系统 `errno`，无错误码时使用 `EIO`）；`add_buffer` 不访问文件系统，调用期间深拷贝输入字节与路径，返回后调用方可立即释放或修改原缓冲区。
- `add_buffer` 允许零长度源码（`content.length == 0` 时允许 `content.data == NULL`）。
- 两个入口均要求非空、NUL 结尾的路径字符串。登记成功返回 `const Source *`（成功时不保证 `errno`）；以下失败返回 `NULL`，且按严格优先级设置 `errno`（参数与重复检查先于文件访问）：
  1. **参数无效**：设置 `EINVAL`（`manager == NULL`、`path == NULL`、空路径，或 `add_buffer` 传入 `content.data == NULL && content.length > 0`）。
  2. **路径已登记**：设置 `EEXIST`（即使原磁盘文件已被删除）。
  3. **打开文件失败**：保留系统 `errno`，无错误码时使用 `EIO`。
  4. **尺寸计算溢出**：路径、缓冲区或哨兵计算发生 `size_t` 溢出时设置 `EOVERFLOW`。
  5. **读取或关闭文件失败**：保留系统 `errno`，无错误码时使用 `EIO`。
- 任何可恢复失败均不新增或修改已有 `Source`，调用方消除失败原因后可重试。内存不足时调用 `abort()`。

### 9.4 路径唯一性、只读查询与并发

- 同一 `SourceManager` 内，路径按原始字节序列、区分大小写精确去重，不做路径规范化、大小写折叠或符号链接解析（如 `src/main.sl` 与 `./src/main.sl` 视为不同路径）。
- `solid_source_manager_find_file` 仅查询当前已登记记录：命中返回登记时的同一 `const Source *`，未命中或任一参数无效（`manager == NULL`、`path == NULL`、空路径）返回 `NULL`；不访问文件系统、不分配内存，且**保持 `errno` 不变**。
- 同一管理器的登记与销毁须串行执行；无并发写入或销毁时，允许多线程并发 `find_file` 及只读访问已登记 `Source`。

### 9.5 `SourceLocation` 与 `Span`

- `Span` 使用相对于 `Source.content.data` 的半开字节区间 `[begin, end)`，允许零宽范围，要求 `0 <= begin <= end <= source->content.length`。EOF 统一表示为 `[length, length)`。
- `solid_span_make(begin, end)` 构造 `{begin, end}`；当 `begin > end` 时立即调用 `abort()`。
- `solid_span_merge(lhs, rhs)` 返回覆盖两个区间的最小闭区间 `{min(lhs.begin, rhs.begin), max(lhs.end, rhs.end)}`；要求 `lhs.begin <= lhs.end` 且 `rhs.begin <= rhs.end`，违背时立即调用 `abort()`（调用方须保证两个 `Span` 属于同一 `Source`）。
- `solid_source_get_location(source, offset, out)` 将 `0 <= offset <= source->content.length` 的字节偏移转换为 1-based 行列号：
  - `source == NULL`、`out == NULL`、`source->content.data == NULL`、`source->line_starts == NULL` 或 `source->line_count == 0` 时立即调用 `abort()`。
  - `offset > source->content.length` 时返回 `false` 且不修改 `out`；合法偏移返回 `true` 并写入 `out->line` 与 `out->column`（EOF 合法）。
  - `column = offset - line_start + 1`，严格按字节计（Tab 计 1 字节，UTF-8 多字节字符按其字节数计，允许偏移落在多字节序列内部）。
  - 偏移落在换行序列（`LF`、`CR` 或 `CRLF` 的任意字节）上时归属于该换行之前的行；偏移等于换行之后的下一行起点时映射到下一行第 1 列。

---

## 10. `diagnostic.h`

`Diagnostic` 是编译器各阶段共享的结构化诊断值，`DiagnosticSlice` 与 `DiagnosticVector` 分别提供只读连续序列与可变收集容器。

```c
#ifndef SOLID_COMMON_DIAGNOSTIC_H
#define SOLID_COMMON_DIAGNOSTIC_H

#include <stdint.h>

#include <solid/common/source.h>
#include <solid/common/slice.h>
#include <solid/common/vector.h>

typedef uint16_t DiagnosticCode;

typedef enum DiagnosticStage {
    DIAGNOSTIC_STAGE_DRIVER = 0,
    DIAGNOSTIC_STAGE_PROJECT = 1,
    DIAGNOSTIC_STAGE_PARSE = 2,
    DIAGNOSTIC_STAGE_SEMANTIC = 3,
    DIAGNOSTIC_STAGE_IR = 4,
    DIAGNOSTIC_STAGE_LINK = 5,
} DiagnosticStage;

typedef enum DiagnosticSeverity {
    DIAGNOSTIC_SEVERITY_ERROR = 0,
    DIAGNOSTIC_SEVERITY_WARNING = 1,
    DIAGNOSTIC_SEVERITY_INFO = 2,
} DiagnosticSeverity;

typedef struct Diagnostic {
    DiagnosticStage stage;
    DiagnosticSeverity severity;
    DiagnosticCode code;
    const Source *source; /* NULL when there is no source location. */
    Span span;            /* {0, 0} when source is NULL. */
    StringView message;   /* Optional UTF-8 detail; {NULL, 0} when omitted. */
} Diagnostic;

SOLID_SLICE_DECLARE(DiagnosticSlice, solid_diagnostic_slice, Diagnostic);
SOLID_VECTOR_DECLARE(DiagnosticVector, solid_diagnostic_vector, Diagnostic);

#endif
```

### 10.1 结构与生命周期

- `Diagnostic` 携带 `stage`、`severity`、`code`、非拥有型 `source`、`span` 以及可选的非拥有型 UTF-8 细节文本 `message`（省略时规范表示为 `{NULL, 0}`，非空时须满足 `solid_string_view_is_valid(message)`）。
- `source == NULL` 表示无源码位置，此时 `span` 必须为 `{0, 0}`；`source != NULL` 时必须满足 `span.begin <= span.end && span.end <= source->content.length`。
- `Diagnostic`、`DiagnosticSlice` 与 `DiagnosticVector` 均不拥有 `Source` 或 `message` 的底层字节；调用方须保证对应 `SourceManager` 与 `message` 所在存储（通常为结果 `Arena` 或静态字面量）的存活期覆盖所有诊断使用期。

### 10.2 诊断身份与稳定性

- `DiagnosticCode` 固定为 `uint16_t`；`DiagnosticStage` 与 `DiagnosticSeverity` 固定使用上述显式数值，未来新增枚举项只能追加，既有数值不变。
- 诊断唯一身份由二元组 `(DiagnosticStage, DiagnosticCode)` 决定；`code` 在所属 `stage` 内唯一，不要求跨 `stage` 唯一。
- 每个 `stage` 独立维护 `code` 编号空间：`0` 保留为无效/未分配值，有效范围为 `1`～`65535`。每个诊断编号必须显式指定，不依赖 enum 自动递增；废弃编号不得复用。
- `severity` 与 `message` 不编码进 `code`，也不参与诊断身份判定。
- 词法诊断归入 `DIAGNOSTIC_STAGE_PARSE`，不单列阶段；`project.solid.toml` 与依赖图诊断归入 `DIAGNOSTIC_STAGE_PROJECT`。

### 10.3 跨模块使用

- 各编译阶段在各自模块内定义本阶段的 `DiagnosticCode` 常量。
- `DiagnosticSlice` 与 `DiagnosticVector` 保留诊断的原始产生顺序与重复项，不隐式排序或去重。
- `diagnostic.h` 直接公开 `DiagnosticSlice` 与 `DiagnosticVector`，供各编译阶段统一收集与交付诊断；诊断渲染与终端输出由 `cli` 统一负责。

---

## 11. 黑盒验收用例

每行为独立测试场景，编号为 `COMMON-组名-序号`。并列的终止用例分别独立执行，在 `debug`、`release` 与 `asan` 预设下均须观察到 `abort()`。

### 11.1 公开接口

| 用例 | 前置状态、输入与调用 | 预期结果与不变量 |
| --- | --- | --- |
| `COMMON-API-001` | 六个头文件各自单独包含两次，再按正序与逆序组合包含，并以 `struct StringView` / `struct Diagnostic` 做前置声明 | C17 声明均有效，无重定义，无需调用方补充前置声明 |
| `COMMON-API-002` | 以 `int` 和 `const SyntaxNode *` 分别实例化 `SLICE`、`VECTOR` 的外部与 `DEFINE_STATIC` 宏，且仅调用部分生成函数 | 外部实例可独立声明与链接；`DEFINE_STATIC` 在 `-Wall -Wextra -Werror` 下无未使用函数或缺失原型警告；指针元素 `data` 限定符合第 5 节 |
| `COMMON-API-003` | 仅包含 `diagnostic.h`，调用 `solid_diagnostic_slice_make(NULL, 0)` 与 `solid_diagnostic_vector_make(arena)` | 均可直接链接使用，无需调用方额外实例化 `DiagnosticSlice` 或 `DiagnosticVector` |

### 11.2 内存与 Arena

| 用例 | 前置状态、输入与调用 | 预期结果与不变量 |
| --- | --- | --- |
| `COMMON-MEM-001` | 普通堆与 Arena 分别分配两个同时存活的 8 字节区域 | 指针均非 `NULL`，满足基本对齐且内存区间互不重叠 |
| `COMMON-MEM-002` | 两种分配域分别调用 `calloc(4, 2)` | 8 个字节全部为 `0` |
| `COMMON-MEM-003` | 两种域各以 `NULL` 重分配至 4 字节，写入 `01 02 03 04`，扩至 8 字节再缩至 2 字节 | 扩容后前 4 字节不变，缩容后保留 `01 02`；每次仅使用新指针 |
| `COMMON-MEM-004` | `solid_free(NULL)`、`solid_arena_destroy(NULL)` | 正常返回，无操作 |
| `COMMON-MEM-005` | 对两个域分别请求 `0` 字节、任一维度为 `0`、`mallocn(SIZE_MAX, 2)`，或以 `0` 字节重分配有效指针 | 每种情形均触发 `abort()` |
| `COMMON-MEM-006` | Arena 分配传入 `NULL`，或在可控条件下模拟分配/创建失败 | 各自触发 `abort()`，不以 `NULL` 表示 OOM |
| `COMMON-MEM-007` | 创建两个 Arena 并各自写入数据，销毁其中之一 | 另一 Arena 内的数据保持不变 |
| `COMMON-MEM-008` | `solid_arena_memdup` 复制 4 字节缓冲区后修改源缓冲区；另测 `arena == NULL`、`src == NULL`、`size == 0` | 副本地址独立且内容不变；三种非法参数各自触发 `abort()` |
| `COMMON-MEM-009` | `solid_arena_strndup` 复制含内嵌 NUL 的 `41 00 42`（长度 3），以及 `(arena, NULL, 0)`；另测 `(arena, NULL, 1)`、`arena == NULL`、`length == SIZE_MAX` | 前者返回独立 4 字节缓冲 `41 00 42 00`，后者返回非 `NULL` 且 `res[0] == '\0'`；三种非法参数各自触发 `abort()` |

### 11.3 只读视图

| 用例 | 前置状态、输入与调用 | 预期结果与不变量 |
| --- | --- | --- |
| `COMMON-SLICE-001` | 以 `NULL` 或有效地址配合 `count == 0` 构造 | 均返回 `{NULL, 0}`，`is_empty` 为 `true`，`first`/`last` 均为 `NULL` |
| `COMMON-SLICE-002` | 令 `a = [7, 8, 9]`，构造 `s` 并取 `[1, 3)` | 结果为 `{a + 1, 2}`，`first == a + 1`、`last == a + 2`，原数组不变 |
| `COMMON-SLICE-003` | 对 `s` 取 `[0, 3)`、`[3, 3)`，对空视图取 `[0, 0)` | 完整范围保留原地址，两个空结果均为 `{NULL, 0}` |
| `COMMON-SLICE-004` | 在同一或另一 Arena 克隆非空指针序列，另克隆空视图 | 非空结果地址独立、元素值和顺序不变；空结果为 `{NULL, 0}` |
| `COMMON-SLICE-005` | `make(NULL, 1)`、对非法视图 `{NULL, 1}` 调用 `subslice`/`first`/`last`/`clone`、反向区间、`end > count`、以 `NULL` Arena 克隆空视图 | 每种情形均触发 `abort()` |

### 11.4 动态数组

| 用例 | 前置状态、输入与调用 | 预期结果与不变量 |
| --- | --- | --- |
| `COMMON-VECTOR-001` | 在 Arena A 上调用 `make` | `arena == A`，`data == NULL`，`count == capacity == 0`，`first`/`last` 为 `NULL` |
| `COMMON-VECTOR-002` | 新建后依次 `push` `10`、`20`、`30` | `count == 3`，`capacity >= 3`，元素顺序为 `[10, 20, 30]` |
| `COMMON-VECTOR-003` | 非空时记录 `data` 与 `capacity`，执行 `clear` | `count == 0`，`is_empty` 为 `true`，`arena`、`data` 与 `capacity` 不变 |
| `COMMON-VECTOR-004` | `reserve(8)` 后记录地址与容量，再依次 `reserve(0)`、`reserve(4)`、`reserve(capacity)` | 容量至少为 8，后三次不改变地址、容量或数量 |
| `COMMON-VECTOR-005` | `reserve(8)` 后 `push(1)`，从独立数组追加 `[2, 3]`，通过 `first`/`last` 改为 `4` 和 `5` | 结果 `[4, 2, 5]`，地址与容量不变，源数组仍为 `[2, 3]` |
| `COMMON-VECTOR-006` | 对 `[4, 2, 5]` 执行 `pop` | 返回 `5`，剩余 `[4, 2]`，地址与容量不变 |
| `COMMON-VECTOR-007` | 以 `NULL` 或有效指针 `append` 零个元素 | 数量、容量、地址、内容均不变 |
| `COMMON-VECTOR-008` | `count == 2` 且 `capacity > 2` 时调用 `shrink_to_fit`，再调用一次 | 首次容量变为 2 且元素不变，第二次地址不变 |
| `COMMON-VECTOR-009` | 已预留容量的空 Vector 调用 `shrink_to_fit`，再 `clone` 到 Arena B | 原容器保留容量和地址；副本绑定 B，`data == NULL`，`count == capacity == 0` |
| `COMMON-VECTOR-010` | 含 3 个元素且 `capacity > 3` 的 Vector `clone` 到 Arena B | 副本绑定 B，`count == capacity == 3`，数组独立，修改副本不影响原容器 |
| `COMMON-VECTOR-011` | 依次单独验证空 `pop`、`append(NULL, 1)`、`NULL` 容器指针、`NULL` Arena、多字节元素 `reserve(SIZE_MAX)` | 每种情形均触发 `abort()` |

### 11.5 字节视图

| 用例 | 前置状态、输入与调用 | 预期结果与不变量 |
| --- | --- | --- |
| `COMMON-STRING-001` | 以指针 `p` 指向空 C 字符串构造视图，与 `{NULL, 0}` 比较 | 保留 `p` 地址且 `length == 0`；两视图相等，`compare` 返回 `0` |
| `COMMON-STRING-002` | 以 `41 00 42 00` 分别构造 C 字符串视图和长度 3 的字节视图 | 前者长度 1；后者可在偏移 2 找到 `42` |
| `COMMON-STRING-003` | 对长度 3 的视图取 `(3, 0)`，对 `{NULL, 0}` 取 `(0, 0)` | 均返回 `true`，结果分别为 `{data + 3, 0}` 与 `{NULL, 0}` |
| `COMMON-STRING-004` | 长度 3，输出预置哨兵值，取 `(2, 2)` 或 `(1, SIZE_MAX)` | 均返回 `false`，输出保持哨兵值不变 |
| `COMMON-STRING-005` | 查找空串、未出现字节、在 `"ababa"` 中查找 `"aba"` | 依次为 `true/0`、`false`（输出不变）、`true/0` |
| `COMMON-STRING-006` | 检查空前后缀；比较单字节 `0x80` 与 `0x7F`；比较空串与非空串 | 前后缀均匹配；两个比较结果分别为正、负 |
| `COMMON-STRING-007` | `is_valid({NULL, 1})`；另测 `from_cstr(NULL)` 与必需输出指针为 `NULL` | 有效性查询返回 `false`，其余各自触发 `abort()` |
| `COMMON-STRING-008` | 使用 `SOLID_STRING_VIEW_LIT("func")` 与 `SOLID_STRING_VIEW_LIT("")`（含静态初始化场景） | 长度分别为 `4` 与 `0`，内容与对应 `from_cstr` 相等 |

### 11.6 源码登记、错误与坐标

| 用例 | 前置状态、输入与调用 | 预期结果与不变量 |
| --- | --- | --- |
| `COMMON-SOURCE-001` | 创建两个管理器各登记 `a.sl`，再在第一个登记同内容的 `A.sl` 与 `./a.sl` | 均成功，同管理器内不同路径身份独立；重复 `find_file` 返回初始指针 |
| `COMMON-SOURCE-002` | `add_buffer` 登记后修改原路径与缓冲区 | 原路径仍可查到，登记内容与行索引不变，无需磁盘文件 |
| `COMMON-SOURCE-003` | 以不同路径分别经 `load_file` 与 `add_buffer` 登记相同原始字节 | 字节、长度、行数、行起点逐项相等，`data != NULL` 且 `data[length] == 0` |
| `COMMON-SOURCE-004` | 设 `B = EF BB BF`，分别登记 `B`、`B+B+61`、`61+B`、`EF BB` | 依次得到空内容、`B+61`、`61+B`、`EF BB`，不在此阶段校验 UTF-8 |
| `COMMON-SOURCE-005` | 登记 `41 00 42`，另登记空文件 | 前者长度 3 保留内嵌 NUL；后者长度 0、`line_starts = [0]`、EOF 为 `(1, 1)` |
| `COMMON-SOURCE-006` | 无效参数登记，或以已登记路径配 `{NULL, 1}` 调用 `add_buffer` | 返回 `NULL`，`errno == EINVAL`，既有记录不变 |
| `COMMON-SOURCE-007` | 加载文件后删除磁盘文件，再次加载同路径 | 返回 `NULL`，`errno == EEXIST`，原 `Source` 仍可查询且内容不变 |
| `COMMON-SOURCE-008` | 加载不存在的文件，随后创建该文件并重试 | 首次返回 `NULL` 且设系统 `errno`，未命中查询；重试成功 |
| `COMMON-SOURCE-009` | 预置 `errno` 为哨兵值，分别查询已登记路径、未登记路径、空路径、`NULL` | 依次返回原指针、`NULL`、`NULL`、`NULL`，均保持 `errno` 不变 |
| `COMMON-SOURCE-010` | 登记 `a\r\nb\nc\r`（7 字节） | `line_count == 4`，`line_starts == [0, 3, 5, 7]`，逐字节映射见下表 |
| `COMMON-SOURCE-011` | 登记 UTF-8 文本 `中A`（4 字节），查询偏移 `0..4` | 均在第 1 行，列号依次为 `1, 2, 3, 4, 5`（允许字符内部偏移） |
| `COMMON-SOURCE-012` | 长度 4 的内容查询偏移 5（输出预置 `(9, 9)`）；另测 `source == NULL`、`out == NULL` 或 `content.data`/`line_starts` 为 `NULL`、`line_count == 0` | 越界返回 `false` 且输出仍为 `(9, 9)`；各非法前置条件分别触发 `abort()` |
| `COMMON-SOURCE-013` | 销毁一个管理器后查询另一管理器；另测 `destroy(NULL)` | 另一管理器不受影响；`destroy(NULL)` 正常返回 |
| `COMMON-SOURCE-014` | `solid_span_make(2, 5)`、`solid_span_make(3, 3)` 与 `solid_span_merge({4, 7}, {1, 3})`；另测 `solid_span_make(5, 2)` 与非法输入 `solid_span_merge({5, 2}, {1, 3})` | 前三者分别返回 `{2, 5}`、`{3, 3}`、`{1, 7}`；后两者各自触发 `abort()` |
| `COMMON-SOURCE-015` | 对已存在的目录路径调用 `solid_source_manager_load_file` | 返回 `NULL` 并设置非零系统 `errno`，不登记任何 `Source` |

**`COMMON-SOURCE-010` 逐字节映射**

| 偏移 | 内容 | 行 | 列 |
| --- | --- | --- | --- |
| 0 | `a` | 1 | 1 |
| 1 | `CR` | 1 | 2 |
| 2 | `LF` | 1 | 3 |
| 3 | `b` | 2 | 1 |
| 4 | `LF` | 2 | 2 |
| 5 | `c` | 3 | 1 |
| 6 | `CR` | 3 | 2 |
| 7 | EOF | 4 | 1 |

### 11.7 诊断值、序列与收集容器

| 用例 | 前置状态、输入与调用 | 预期结果与不变量 |
| --- | --- | --- |
| `COMMON-DIAG-001` | 检查阶段、严重度与编号公开声明 | 阶段为 `DRIVER`、`PROJECT`、`PARSE`、`SEMANTIC`、`IR`、`LINK`，值依次为 `0`～`5`；严重度 `ERROR`、`WARNING`、`INFO` 为 `0`～`2`；编号类型为 `uint16_t` |
| `COMMON-DIAG-002` | 检查无位置诊断、EOF 诊断及省略/携带 `message` 的诊断 | 无位置时 `source == NULL` 且 `span == {0, 0}`；EOF 范围为 `[length, length)`；省略 `message` 为 `{NULL, 0}`，非空 `message` 保持只读视图；有效编号范围为 `1`～`65535` |
| `COMMON-DIAG-003` | 用 `DiagnosticVector` 依次压入 `[a, b, a]`，转为 `DiagnosticSlice` 并克隆 | 顺序、数量与重复项保留，克隆数组独立，`source` 指针与 `message` 视图按值复制 |

### 11.8 验收边界

测试仅比较公开字段、逻辑值及明确规定的指针关系；不得依赖分配器内部行为、查找算法、私有布局、地址数值、扩容倍率、不透明类型尺寸或未初始化字节。不得通过访问已释放对象测试释放行为。
