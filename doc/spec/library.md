# aelang 库设计规范

> 版本：0.1.3

本文档规定 aelang 核心库 `core`、官方库（`ae/*`）及推荐生态库共同遵循的设计原则、通用契约、标准泛型契约与正交命名规范。

> 本文档不维护具体库的 API 清单。核心库 `core` 的编译器受信任内建契约归属[语义规范](./semantic.md)「核心库受信任契约」；`core` 与各官方库的具体公开 API 文档均以源码 `///` 注释与目录 `doc.md` 为唯一真相源，通过 `ae doc` 生成（见[编写文档注释与使用 `ae doc`](../guide/doc.md)）。

相关规范：
- [设计总览](./overview.md)：语言定位与设计哲学。
- [语义规范](./semantic.md)：类型系统、存储与并发模型、求值规则、`trap`、FFI 及核心库受信任契约。
- [项目规范](./project.md)：项目配置、依赖解析与源码选择。
- [工具链规范](./toolchain.md)：命令行工具 `ae` 与目标平台契约。

---

## 1. 分层与设计原则

aelang 库生态坚持**显式所有权、显式分配器、零隐式运行期与按需组合**，严格按“是否依赖操作系统”与能力边界分层拆分：

1. **核心库 `core`（编译器隐式注入，零 OS 依赖）**：收敛全生态共享的公共词汇（基础标量、原子与内存原语、结果与错误模型、统一分配器与缓冲 I/O 抽象、切片与 UTF-8 字符串、通用可变缓冲、时间值、哈希器与随机数接口）。`core` 不得声明外部依赖，不依赖隐式堆分配或全局初始化。
2. **操作系统库 `ae/os`（显式依赖）**：提供跨平台 OS 能力（虚拟页、拥有型分配器、文件与目录、控制台输出、单调/墙钟时间、密码学随机源、进程与环境变量等）及显式平台逃生舱（如 `os::windows`、`os::linux`、`os::macos`）。
3. **官方专项库 `ae/*`（独立项目，按需依赖）**：测试断言（`ae/testing`）、数据结构（`ae/ds`）、文本处理（`ae/text`）、数学（`ae/math`）、哈希与 PRNG 算法（`ae/hash`）、路径、并发、网络与编解码等均作为独立项目按需引入；所有动态内存接口显式接收 `Allocator` 或外部缓冲区，纯算法库保持零 OS 依赖。

---

## 2. 通用设计约定

### 2.1 生命周期与错误处理边界

- **释放幂等律**：
  - `T::destroy(&T)` 返回空且幂等（销毁前归零内部指针/长度/容量，重复调用安全无副作用）；
  - `T::close(&T)` 返回 `Status$[Error]` 且幂等（先置无效再关闭底层句柄，重复关闭返回 `Ok`）。
- **错误返回与 `trap` 边界**：
  - 可预期或环境失败（OOM、非法输入/编码/格式、缓冲不足、EOF、OS 错误）返回 `Result` / `Status` + `Error`；
  - 程序逻辑或前置契约违背（越界、非 2 的幂对齐、空回调函数指针、错误态 `unwrap`）触发 `trap`。

### 2.2 标准泛型契约

跨库泛型函数通过能力约束 `require` 复用以下统一关联函数签名：

| 契约 | 标准签名 | 备注 |
| --- | --- | --- |
| 相等 | `T::equal(T, T): bool` | 拥有型大对象可用 `&readonly T` |
| 全序 | `T::compare(T, T): Ordering` | 拥有型大对象可用 `&readonly T` |
| 哈希 | `T::hash(&Hasher, T)` | 拥有型大对象可用 `&readonly T`；浮点类型刻意不提供 |
| 格式化 | `T::format(&Writer, T, String): Status$[Error]` | 拥有型大对象可用 `&readonly T` |
| 解析 | `T::parse(String, String): Result$[T, Error]` | — |
| 随机生成 | `T::random(&Random): T` | — |
| I/O 源 / 汇 | `S::read(&S, MutSlice$[u8]): Result$[usize, Error]`<br>`S::write(&S, Slice$[u8]): Result$[usize, Error]` | 供 `Reader::of_ref` / `Writer::of_ref` 适配 |
| 分配器实现 | `S::alloc_proc(&S, u8, MutSlice$[u8], usize, usize): &u8` | 供 `Allocator::of_ref` 适配 |

---

## 3. 正交命名规范

标准库统一采用**四词性正交命名法**：

```text
主语名词 :: [前置副词_] 谓词 [_介词] [_宾语名词] [_后置副词]
```

### 3.1 谓词

**资源获取 / 释放配对**：

| 获取谓词 | 释放谓词 | 语义 |
| --- | --- | --- |
| `make` | 无 | 纯值构造，无需释放 |
| `new` / `clone` | `destroy` | 拥有型内存/复合资源构造与销毁 |
| `alloc` | `free` | 分配器内存分配与归还 |
| `open` | `close` | 外部 OS 句柄打开与关闭 |
| `bind` / `connect` | `unbind` / `disconnect` | 网络端点绑定与连接 |
| `acquire` / `reserve` / `commit` / `map` / `lock` | `release` / `unreserve` / `decommit` / `unmap` / `unlock` | 许可、虚拟页与同步锁 |
| `create` / `enable` | `remove` / `disable` | 外部实体创建与开关 |

**常用动作谓词**：
- 对称：`read`/`write`、`push`/`pop`、`insert`/`extract`、`grow`/`shrink`、`encode`/`decode`、`get`/`set`、`format`/`parse`。
- 非对称：`peek`/`take`/`skip`/`consume`/`flush`（流游标）；`fill`/`copy`/`move`/`zero`/`swap`/`replace`/`rename`/`sync`/`seek`/`protect`（原地操作）；`add`/`sub`/`mul`/`div`/`rem`/`negate`/`shift_left`/`shift_right`/`bit_and`/`bit_or`/`bit_xor`/`bit_not`（算术与位运算）；`is_*`/`has_*`/`start_with`/`end_with`/`contain`（布尔谓词，使用动词原形）；`equal`/`compare`（比较）；`unwrap`/`unwrap_or`/`unwrap_err`（解包）；`min`/`max`/`clamp`/`abs`（数学）。

### 3.2 介词

**所有权方向性介词**（直接决定调用点的释放责任）：

| 介词 | 所有权语义 | 方向 | 示例 |
| --- | --- | --- | --- |
| `of` | 借入 / 纯值输入（不转移所有权） | 客体 → 主体 | `String::of_bytes`、`Buffer::clone_of_string`、`Writer::of_slice`、`Duration::of_seconds` |
| `as` | 零拷贝借出视图或接口适配器 | 主体 → 客体 | `Buffer::as_string`、`Buffer::as_writer`、`File::as_reader`、`FixedArena::as_allocator` |
| `from` | 移入并接管所有权（消费入参） | 客体 → 主体 | `windows::file_from_handle` |
| `into` | 移出所有权（消费主体） | 主体 → 客体 | `T::into_*` |
| `to` | 值转换 / 编码产出（不消耗主体） | 主体 → 客体 | `Duration::to_milliseconds`、`u32::to_le_bytes`、`Buffer::to_cstring` |

**其他关系介词**：`with`/`without`（附加配置或条件）、`in`（目标分配器/空间，如 `Buffer::clone_in`）、`by`（策略/比较器）、`or`（回退值）、`if`（条件）、`at`/`before`/`after`（索引与先后）、`since`/`until`/`while`/`for`（时间与游标条件）。

### 3.3 名词、缩写与副词

- **大小写**：类型用 `PascalCase`，命名空间与函数用 `snake_case`，常量用 `SCREAMING_SNAKE_CASE`（平台原生 FFI 逃生舱保留平台官方符号名，不受此限）。
- **固有属性**：直接用名词，不加无意义 `get_` 前缀；零值/哨兵直接用 `empty`/`zero`/`one`/`discard`/`failing`。
- **标准缩写表**：统一使用 `len`、`cap`、`size`、`pos`、`ctx`、`buffer`、`allocator`、`string`、`slice`、`array`、`seconds`、`milliseconds`、`microseconds`、`nanoseconds`、`id`、`handle`、`path`；仅允许强共识系统短词（`io`、`vt`、`utf8`、`utf16`、`env`、`exe`、`temp`、`meta`、`raw`、`ptr`、`le`/`be`、`min`/`max`、`cas`、`acq_rel`/`seq_cst`）。
- **前置副词**：`checked_*`（返回 `Option`）、`wrapping_*`（回绕）、`saturating_*`（饱和）、`try_*`（非阻塞尝试）、`raw_*`（无类型裸字节/对齐原语）、`volatile_*` / `unaligned_*`（特殊访存）。
- **后置副词**：`*_all`（循环/递归完成）、`*_exact`（精确字节或容量）、`*_zeroed`（分配并清零）、`*_weak`（弱 CAS）、`*_relaxed` / `*_acquire` / `*_release` / `*_acq_rel` / `*_seq_cst`（内存序）。

### 3.4 单行审查不变量与参数顺序

| 调用形式 | 释放责任 | 所有权语义 |
| --- | --- | --- |
| `T::make(...)` / `T::of_*(...)` / `T::empty()` | 无需释放 | 纯值或借入视图 |
| `T::as_*(x)` / `T::to_*(x)` | 无需释放 | 借出视图（绑定 `x` 生命周期）或值转换 |
| `T::new*(...)` / `T::clone*(...)` | 必须 `T::destroy` | 构造或深拷贝拥有对象 |
| `T::open*(...)` / `*_from_handle(...)` | 必须 `T::close` | 获取或移入 OS 句柄 |
| `Allocator::alloc*` / `os::page_alloc` | 必须 `free*` / `page_free` | 分配内存 |

接收者始终为第 1 参数（变更/销毁用 `&T`，拥有型只读查询用 `&readonly T`，轻量纯值按值 `T` 传递）；需要 `Allocator` 的构造函数将 `alloc: Allocator` 置于第 1 参数（`clone_in(x, alloc)` 例外，接收者 `x` 仍为第 1 参数）。
