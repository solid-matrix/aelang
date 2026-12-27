# aelang 标准库规范

> 版本：0.1.2

本文档规定 aelang 标准库的设计原则、命名规范、核心库 `core`（含编译器受信任内建契约）及各官方标准库的公开接口。

相关规范：
- [设计总览](./aelang-design.md)：语言定位与设计原则。
- [语法规范](./aelang-design-syntax.md)：词法与句法结构。
- [语义规范](./aelang-design-semantic.md)：类型系统、存储与并发模型、求值规则、`trap` 及 FFI。
- [项目规范](./aelang-design-project.md)：项目配置、依赖解析与源码选择。
- [工具链规范](./aelang-design-toolchain.md)：命令行工具 `ae` 与目标平台契约。

---

## 1. 设计原则

aelang 标准库坚持**显式所有权、显式分配器、零隐式运行期与按需组合**，严格按“是否依赖操作系统”与能力边界拆分为独立官方库：

1. **核心库 `core`（编译器隐式注入，零 OS 依赖）**：收敛全生态共享的公共词汇——基础标量、原子与内存原语、结果与错误模型、统一分配器与缓冲 I/O 抽象、切片与 UTF-8 字符串、通用可变缓冲、时间值、哈希器与随机数接口。`core` 不得声明外部依赖，不依赖隐式堆分配或全局初始化。
2. **操作系统库 `os`（`repo = "aelang/os"`，显式依赖）**：提供跨平台 OS 能力（虚拟页、拥有型分配器、文件与目录、控制台输出、单调/墙钟时间、密码学随机源、进程与环境变量）及显式平台逃生舱（如 `os::windows`）。
3. **更高层标准库（独立仓库，按需依赖）**：容器、路径、网络、并发原语、编解码与序列化等均按“每库一章”扩展，构建于 `core`（及按需的 `os`）之上，所有动态内存接口显式接收 `Allocator` 或外部缓冲区。

### 通用设计约定

- **释放幂等律**：`T::destroy(&T)` 返回空且幂等（归零内部指针/长度/容量）；`T::close(&T)` 返回 `Status$[Error]` 且幂等（先置无效再关闭，重复关闭返回 `Ok`）。
- **错误返回与 `trap` 边界**：可预期或环境失败（OOM、非法输入/编码/格式、缓冲不足、EOF、OS 错误）返回 `Result`/`Status` + `Error`；程序逻辑或前置契约违背（越界、非 2 的幂对齐、空回调函数指针、错误态 `unwrap`）触发 `trap`。
- **标准泛型契约**：
  - 相等：`T::equal(T, T): bool`（拥有型大对象可用 `&readonly T`）
  - 全序：`T::compare(T, T): Ordering`（拥有型大对象可用 `&readonly T`）
  - 哈希：`T::hash(&Hasher, T)`（拥有型大对象可用 `&readonly T`）
  - 格式化：`T::format(&Writer, T, String): Status$[Error]`
  - 解析：`T::parse(String, String): Result$[T, Error]`
  - 随机生成：`T::random(&Random): T`
  - I/O 源/汇：`S::read(&S, MutSlice$[u8]): Result$[usize, Error]`、`S::write(&S, Slice$[u8]): Result$[usize, Error]`
  - 分配器实现：`S::alloc_proc(&S, u8, MutSlice$[u8], usize, usize): &u8`

---

## 2. 命名规范

标准库统一采用**四词性正交命名法**：

```text
主语名词 :: [前置副词_] 谓词 [_介词] [_宾语名词] [_后置副词]
```

### 2.1 谓词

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

### 2.2 介词

**所有权方向性介词**（决定调用点的释放责任）：

| 介词 | 所有权语义 | 方向 | 示例 |
| --- | --- | --- | --- |
| `of` | 借入 / 纯值输入（不转移所有权） | 客体 → 主体 | `String::of_bytes`、`Buffer::clone_of_string`、`Writer::of_slice`、`Duration::of_seconds` |
| `as` | 零拷贝借出视图或接口适配器 | 主体 → 客体 | `Buffer::as_string`、`Buffer::as_writer`、`File::as_reader`、`FixedArena::as_allocator` |
| `from` | 移入并接管所有权（消费入参） | 客体 → 主体 | `windows::file_from_handle` |
| `into` | 移出所有权（消费主体） | 主体 → 客体 | `T::into_*` |
| `to` | 值转换 / 编码产出（不消耗主体） | 主体 → 客体 | `Duration::to_milliseconds`、`u32::to_le_bytes`、`Buffer::to_cstring` |

**其他关系介词**：`with`/`without`（附加配置或条件）、`in`（目标分配器/空间，如 `Buffer::clone_in`）、`by`（策略/比较器）、`or`（回退值）、`if`（条件）、`at`/`before`/`after`（索引与先后）、`since`/`until`/`while`/`for`（时间与游标条件）。

### 2.3 名词与副词

- **主语与常量**：类型用 `PascalCase`，命名空间用 `snake_case`，常量用 `SCREAMING_SNAKE_CASE`。
- **固有属性**：直接用名词，不加无意义 `get_` 前缀；零值/哨兵直接用 `empty`/`zero`/`one`/`discard`/`failing`。
- **标准缩写表**：统一使用 `len`、`cap`、`size`、`pos`、`ctx`、`buffer`、`allocator`、`string`、`slice`、`array`、`seconds`、`milliseconds`、`microseconds`、`nanoseconds`、`id`、`handle`、`path`；仅允许强共识系统短词（`io`、`vt`、`utf8`、`utf16`、`env`、`exe`、`temp`、`meta`、`raw`、`ptr`、`le`/`be`、`min`/`max`、`cas`、`acq_rel`/`seq_cst`）。
- **前置副词**：`checked_*`（返回 `Option`）、`wrapping_*`（回绕）、`saturating_*`（饱和）、`try_*`（非阻塞尝试）、`raw_*`（无类型裸字节/对齐原语）、`volatile_*` / `unaligned_*`（特殊访存）。
- **后置副词**：`*_all`（循环/递归完成）、`*_exact`（精确字节或容量）、`*_zeroed`（分配并清零）、`*_weak`（弱 CAS）、`*_relaxed` / `*_acquire` / `*_release` / `*_acq_rel` / `*_seq_cst`（内存序）。

### 2.4 单行审查不变量与参数顺序

| 调用形式 | 释放责任 | 所有权语义 |
| --- | --- | --- |
| `T::make(...)` / `T::of_*(...)` / `T::empty()` | 无需释放 | 纯值或借入视图 |
| `T::as_*(x)` / `T::to_*(x)` | 无需释放 | 借出视图（绑定 `x` 生命周期）或值转换 |
| `T::new*(...)` / `T::clone*(...)` | 必须 `T::destroy` | 构造或深拷贝拥有对象 |
| `T::open*(...)` / `windows::file_from_handle(...)` | 必须 `T::close` | 获取或移入 OS 句柄 |
| `Allocator::alloc*` / `os::page_alloc` | 必须 `free*` / `page_free` | 分配内存 |

接收者始终为第 1 参数（变更/销毁用 `&T`，拥有型只读查询用 `&readonly T`，轻量纯值按值 `T` 传递）；需要 `Allocator` 的构造函数将 `alloc: Allocator` 置于第 1 参数（`clone_in(x, alloc)` 例外，接收者 `x` 仍为第 1 参数）。

---

## 3. `core`

`core` 采用扁平根命名空间（无子命名空间），由工具链隐式挂载到所有项目的根命名空间，无需声明依赖，不引入 `core::` 前缀（命名冲突规则见[语义规范](./aelang-design-semantic.md)「项目、命名空间与可见性」）。

### 3.1 编译器受信任契约

仅 `core` 可使用 `@intrinsic`。编译器按项目身份、限定名称、声明类别与完整签名/约束识别受信任声明；缺失、篡改或出现未知 `@intrinsic` 均报编译错误。

1. **基础类型与布尔常量**：根命名空间以无定义体 `@public @intrinsic struct` 声明 `bool`、`i8`、`i16`、`i32`、`i64`、`isize`、`u8`、`u16`、`u32`、`u64`、`usize`、`f32`、`f64`（均为完整类型），并以无初值 `@public @intrinsic let` 声明 `true: bool` 与 `false: bool`。
2. **终止原语**：`@public @intrinsic func trap(message: String): never;`。求值 `message` 一次后立即触发不可恢复终止（行为见[语义规范](./aelang-design-semantic.md)「不可恢复终止」）。
3. **语言识别的布局契约**（普通名义类型，不标注 `@intrinsic`，字段/分支顺序与类型须严格匹配）：
   ```aelang
   @public struct String { data: &readonly u8, len: usize }
   @public struct Slice$[T] { data: &readonly T, len: usize }
   @public variant Result$[T, E]: u8 { Ok: T, Err: E }
   ```
   分别用于字符串字面量与 `trap`、`@embed`、以及 `Atomic::cas*`。
4. **内建函数清单（共 90 项）**：
   - `trap`（1 项）。
   - `Memory`（7 项）：`volatile_load$[T]` / `volatile_store$[T]`（须声明 `require (@is_scalar(T))`）、`unaligned_load$[T]` / `unaligned_store$[T]`、`copy_bytes`、`move_bytes`、`set_bytes`。
   - `Atomic`（63 项）：`fence_{acquire,release,acq_rel,seq_cst}`、`compiler_fence_{acquire,release,acq_rel,seq_cst}`、`spin_loop`；以及泛型 `load_{3序}$[T]`、`store_{3序}$[T]`、`swap_{5序}$[T]`、`cas_{9序}$[T]`、`cas_weak_{9序}$[T]`（须声明 `require (@is_type(T, bool, i8..usize) || @is_ref(T))`）、`fetch_{add,sub}_{5序}$[T]`（仅整数）、`fetch_{and,or,xor}_{5序}$[T]`（`bool` 与整数）。
   - 无符号位操作（19 项）：`u8`/`u16`/`u32`/`u64`/`usize` 的 `count_ones`、`leading_zeros`、`trailing_zeros`，以及 `u16`/`u32`/`u64`/`usize` 的 `byte_swap`（`u8::byte_swap` 为普通函数）。
5. **底层访存前置条件**：`Memory::unaligned_*` 仅免除 `T` 的对齐要求，按目标字节序读写 `@sizeof(T)` 字节；`Memory::volatile_*` 要求 `@alignof(T)` 对齐（可观察性见[语义规范](./aelang-design-semantic.md)「易失访问」）；`Memory::{copy,move,set}_bytes` 在 `len == 0` 时为空操作；`Atomic::*` 要求按 `@sizeof(T)` 对齐且满足目标无锁宽度限制（否则在实例化使用点报编译错误；内存序与同步规则见[语义规范](./aelang-design-semantic.md)「并发模型」）。违反上述运行期前置条件属于未定义行为。

### 3.2 基础标量、不透明类型与终止

| 类型 / 符号 | 公开成员 |
| --- | --- |
| `bool`、`true`、`false` | `not`、`equal`、`compare`、`hash`、`format`、`parse`、`random` |
| 有符号整数 `I`（`i8`..`isize`） | 常量 `MIN`/`MAX`/`BITS`；`zero`/`one`/`negate`/`add`/`sub`/`mul`/`div`/`rem`；`shift_left`/`shift_right`/`bit_or`/`bit_and`/`bit_xor`/`bit_not`；`equal`/`compare`/`min`/`max`/`clamp`；`checked_{negate,abs,add,sub,mul,div,rem}`；`saturating_{negate,abs,add,sub,mul}`、`unsigned_abs`；`count_ones`/`leading_zeros`/`trailing_zeros`/`byte_swap`/`rotate_left`/`rotate_right`；定宽多字节类型额外提供 `of_le_bytes`/`to_le_bytes`/`of_be_bytes`/`to_be_bytes`；`hash`/`format`/`parse`/`random` |
| 无符号整数 `U`（`u8`..`usize`） | 同上整数集合（不含 `negate`/符号绝对值族），额外提供 `is_power_of_two`、`next_power_of_two`（`u16`/`u32`/`u64` 提供端序字节转换） |
| 浮点数 `F`（`f32`、`f64`） | 常量 `NAN`/`INF`/`NEG_INF`/`MIN`/`MAX`/`BITS`/`EPSILON`/`MIN_POSITIVE`；`zero`/`one`/`negate`/`abs`/`copysign`/`add`/`sub`/`mul`/`div`；`is_nan`/`is_infinite`/`is_finite`/`is_subnormal`/`is_normal`/`is_sign_positive`/`is_sign_negative`；`equal`/`partial_compare`/`total_compare`（IEEE 754 totalOrder）/`min`/`max`/`clamp`；`to_bits`/`of_bits`/`of_le_bytes`/`to_le_bytes`/`of_be_bytes`/`to_be_bytes`；`format`/`parse`/`random`（刻意不提供 `hash`） |
| `struct Opaque;` | 不透明外部类型占位符（仅限通过引用使用） |
| `trap(message: String): never` | 触发不可恢复运行期终止 |

### 3.3 顺序与结果类型

| 类型 | 公开成员 |
| --- | --- |
| `variant Ordering: u8 { Less, Equal, Greater }` | `is_less`/`is_equal`/`is_greater`/`is_less_or_equal`/`is_greater_or_equal`、`reverse`、`then`、`equal`/`compare`/`hash`/`format` |
| `variant Option$[T]: u8 { None, Some: T }` | `is_some`/`is_none`、`unwrap`/`unwrap_or`、`equal`/`compare`/`hash`/`format` |
| `variant Result$[T, E]: u8 { Ok: T, Err: E }` | `is_ok`/`is_err`、`unwrap`/`unwrap_or`/`unwrap_err`、`equal`/`hash`/`format` |
| `variant Status$[E]: u8 { Ok, Err: E }` | `is_ok`/`is_err`、`unwrap`/`unwrap_err`、`equal`/`hash`/`format` |

### 3.4 统一错误模型

| 类型 | 公开成员 |
| --- | --- |
| `enum ErrorKind: u16` | 37 项跨平台错误分类（`Unknown`、`InvalidInput`、`OutOfMemory`、`NotFound`、`PermissionDenied`、`AlreadyExists`、`InvalidHandle`、`NotADirectory`、`IsADirectory`、`DirectoryNotEmpty`、`EndOfStream`、`UnexpectedEof`、`BrokenPipe`、`Interrupted`、`WouldBlock`、`TimedOut`、`BufferTooSmall`、`InvalidEncoding`、`InvalidFormat`、`Unsupported`、`ConnectionRefused`、`ConnectionReset`、`AddrInUse`、`Overflow`、`Closed`、`ConnectionAborted`、`NotConnected`、`AddrNotAvailable`、`HostUnreachable`、`NetworkUnreachable`、`Busy`、`Deadlock`、`StorageFull`、`ReadOnlyFilesystem`、`CrossDeviceLink`、`TooManyOpenFiles`、`NameTooLong`）；`equal`/`name`/`format` |
| `struct ErrorDomain` | 字段 `name: String`、`message: &func(u32): String`（以静态地址区分错误域） |
| `struct Error` | 16B 零分配统一错误值（字段 `domain`、`code: u32`、`kind: ErrorKind`）；`Error::CORE_DOMAIN`、`make`/`of_domain`、`is_kind`/`is_domain`、`domain_name`/`message`、`equal`/`format` |

### 3.5 内存原语、原子操作、分配器与线性池

| 类型 | 公开成员 |
| --- | --- |
| `struct Memory;` | 特殊访存：`volatile_load`/`volatile_store`/`unaligned_load`/`unaligned_store`；裸字节块：`copy_bytes`/`move_bytes`/`set_bytes`；类型化块：`copy`/`move`/`fill`/`zero_many`；字节比较与扫描：`equal_bytes`/`compare_bytes`/`find_byte`；原地单对象：`swap`/`replace`/`zero`；地址对齐：`is_aligned`/`align_up`/`align_down` |
| `struct Atomic;` | 屏障与提示：`fence_{acquire,release,acq_rel,seq_cst}`、`compiler_fence_{acquire,release,acq_rel,seq_cst}`、`spin_loop`；泛型原子访问：`load_{3序}`、`store_{3序}`、`swap_{5序}`、`fetch_{add,sub,and,or,xor}_{5序}`、`cas_{9序}`、`cas_weak_{9序}` |
| `struct Allocator` | 16B 单回调统一分配器句柄。操作码常量 `OP_ALLOC`..`OP_FREE`（`u8`）；构造与查询：`of_raw`/`of_ref`/`failing`/`ctx`；裸对齐字节：`raw_alloc`/`raw_alloc_zeroed`/`raw_resize`/`raw_realloc`/`raw_free`；单对象：`alloc`/`alloc_zeroed`/`alloc_with`/`free`；类型化切片：`alloc_slice`/`alloc_slice_zeroed`/`alloc_slice_of`/`resize_slice`/`realloc_slice`/`free_slice` |
| `struct FixedArena` | 基于外部 `MutSlice$[u8]` 的非拥有线性分配器：`of_slice`/`of_array`、`as_allocator`、`reset`/`rewind`、`used`/`cap`/`remaining` |

### 3.6 切片、字符串、UTF-8 与可变缓冲

| 类型 | 公开成员 |
| --- | --- |
| `struct Slice$[T]` | 公开字段 `data: &readonly T`、`len: usize`。`empty`/`of_array`、`is_empty`/`at`/`subslice`、`index_of`/`contain`、`equal`/`compare`/`hash`/`format` |
| `struct MutSlice$[T]` | 公开字段 `data: &T`、`len: usize`。`empty`/`of_array`、`is_empty`/`at`/`subslice`/`as_readonly`、`fill`/`zero`/`copy`/`swap`/`reverse`、`equal`/`compare`/`hash`/`format` |
| `struct String` | 公开字段 `data: &readonly u8`、`len: usize`。常量 `MAX_RUNE_BYTES`、`REPLACEMENT_RUNE`；构造与视图：`empty`/`of_bytes`/`of_utf8`/`of_cstring`、`is_empty`/`as_bytes`/`byte_at`/`subslice`；比较与检索：`equal`/`compare`/`start_with`/`end_with`/`index_of_byte`/`index_of`/`contain`；RFC 3629 UTF-8 / Rune 编解码：`is_valid_rune`/`rune_len`/`is_rune_boundary`/`encode_rune`/`next_rune`/`prev_rune`/`next_rune_lossy`/`validate_utf8`/`is_valid_utf8`/`rune_count`；`hash`/`format` |
| `struct Buffer` | 内嵌 `Allocator` 的拥有型可增长字节缓冲（64 位 40B）。构造与销毁：`new`/`new_with_cap`/`clone_of_bytes`/`clone_of_string`/`clone`/`clone_in`/`destroy`；查询与借出：`len`/`cap`/`is_empty`/`allocator`/`as_bytes`/`as_mut_bytes`/`as_string`/`byte_at`；比较与哈希（接收 `&readonly Buffer`）：`equal`/`compare`/`hash`；容量管理：`reserve`/`reserve_exact`/`shrink_to_fit`/`clear`/`truncate`/`resize`；增删：`push_byte`/`push_rune`/`push_bytes`/`push_string`/`pop_byte`；I/O 与 C FFI：`write`/`as_writer`/`to_cstring`（校验无内嵌 `\0` 并在末尾写入隐藏 `\0`，返回 `Result$[&readonly u8, Error]`，直接兼容 C `const char*` ABI） |

### 3.7 统一缓冲 I/O 与定位

| 类型 | 公开成员 |
| --- | --- |
| `variant SeekPos: u8 { Start: u64, Current: i64, End: i64 }` | `resolve(pos, current, total_len): Result$[u64, Error]`、`equal`/`hash`/`format` |
| `struct Reader` | 外部缓冲统一输入接口。构造与查询：`of_raw`/`of_slice`/`of_array`/`of_string`/`empty`/`of_ref`/`ctx`/`cap`；游标与窥视：`buffered`/`consume`/`peek`/`peek_exact`/`take`/`take_byte`/`take_until`/`take_line`/`skip`/`skip_while`/`take_while`；解析与读取：`parse_line`/`parse_until`/`read`/`read_exact`/`copy_to`/`read_all` |
| `struct Writer` | 外部缓冲统一输出接口。构造与查询：`of_raw`/`of_slice`/`of_array`/`discard`/`of_ref`/`ctx`/`cap`/`remaining`/`buffered`/`buffered_string`；缓冲控制：`clear`/`consume`/`flush`；写入与格式化：`write`/`write_byte`/`write_string`/`write_line`/`write_rune`/`write_repeat`/`format` |

### 3.8 时间、哈希与随机接口

| 类型 | 公开成员 |
| --- | --- |
| `struct Duration` | 非负纳秒时长（16B）。`ZERO`、`make`/`of_seconds`/`of_milliseconds`/`of_microseconds`/`of_nanoseconds`、`is_zero`/`seconds`/`subsecond_nanoseconds`、`to_milliseconds`/`to_microseconds`/`to_nanoseconds`/`to_seconds_f64`、`equal`/`compare`/`hash`/`checked_add`/`checked_sub`/`saturating_add`/`saturating_sub`/`format` |
| `struct Time` | UTC Unix 纪元墙钟时间点（16B）。`UNIX_EPOCH`、`of_unix`、`unix_seconds`/`subsecond_nanoseconds`、`equal`/`compare`/`hash`/`duration_since`/`checked_add`/`checked_sub` |
| `struct Hasher` | 零虚表具体值哈希器（48B，SipHash-1-3）。`make`/`make_with_key`/`make_with_random`、`write`/`write_u8`/`write_u16`/`write_u32`/`write_u64`/`write_usize`、`hash$[T]`、`finish`；快捷入口：`hash_with$[T]`、`hash_one$[T]`、`hash_with_key$[T]` |
| `struct Random` | 16B 算法无关无失败随机数接口。`of_raw`/`of_ref`/`ctx`/`fill`；通用与标量生成：`next$[T]`、`next_{bool,i8..isize,u8..usize,f32,f64}`；无偏区间：`range_{u32,u64,usize,i32,i64,isize,f32,f64}`（半开 `[min, max)`）、`range_inclusive_{u32,u64,usize,i32,i64,isize}`（闭区间 `[min, max]`）；切片辅助：`shuffle$[T]`、`choose$[T]` |

---

## 4. `os`

`os`（`repo = "aelang/os"`）是跨平台操作系统接口层，需在 `project.ae.toml` 中显式声明依赖（通常挂载为 `key = "os"`）。

### 4.1 虚拟内存页与拥有型分配器

| 符号 | 说明 |
| --- | --- |
| `enum PageProtect: u32`（`None`/`Read`/`ReadWrite`/`ReadExec`） | 虚拟页访问保护权限 |
| `page_size()` / `page_granularity(): usize` | 系统页大小与虚拟地址分配粒度 |
| `page_alloc(size)` / `page_free(buf)` | 保留并提交读写页 / 释放页 |
| `page_reserve(size)` / `page_commit(buf, prot)` / `page_decommit(buf)` / `page_release(buf)` / `page_protect(buf, prot)` | 细粒度虚拟地址保留、提交、撤销提交、释放与改权 |
| `page_allocator(): Allocator` | 无状态页级 `Allocator` 单例 |
| `struct Arena` | 基于虚拟页按需提交的拥有型线性分配器：`new`/`new_with_step`/`as_allocator`/`used`/`committed`/`reserved`/`reset`/`rewind`/`reclaim`/`destroy` |
| `struct Heap` | 分级 Slab + 大对象追踪拥有型通用堆：`new`/`new_with_backing`/`as_allocator`/`live_slabs`/`live_large`/`reclaim`/`destroy`（`destroy` 同步回收全部小 Slab 与未释放大块） |

### 4.2 文件与目录

| 符号 | 说明 |
| --- | --- |
| `enum FileAccess: u8`（`Read`/`Write`/`ReadWrite`/`Append`/`ReadAppend`） | 文件访问模式 |
| `enum FileCreate: u8`（`OpenExisting`/`OpenOrCreate`/`CreateTruncate`/`CreateNew`） | 文件创建策略 |
| `enum FileKind: u8`（`File`/`Directory`/`Symlink`/`Other`） | 文件系统条目类别 |
| `struct FileMeta`（`kind`, `size`, `is_readonly`, `modified: Time`, `created: Option$[Time]`） | 跨平台文件元数据 |
| `struct File` | 文件句柄：`open`/`close`/`is_valid`/`is_terminal`/`enable_vt`；原始 I/O 与定位：`read`/`read_exact`/`write`/`write_all`/`seek(file, SeekPos)`/`pos`/`size`/`set_size`/`sync`；元数据与路径操作：`meta`/`meta_of_path`/`meta_of_symlink`/`exists`/`remove`/`copy`/`rename`；标准流与缓冲适配：`stdin`/`stdout`/`stderr`（借用单例，**不得 `close`**）、`as_reader`/`as_writer`/`stdin_reader`/`stdout_writer`/`stderr_writer` |
| `struct DirEntry`（`name: String`, `kind: FileKind`） | 目录遍历条目（`name` 借用调用方缓冲） |
| `struct Dir` | 零堆分配目录流：`open`/`next`/`is_valid`/`close`；目录与系统路径操作：`exists`/`create`/`create_all`/`remove`/`remove_all`/`current`/`set_current`/`temp` |

### 4.3 控制台输出

| 符号 | 说明 |
| --- | --- |
| `print(s)` / `println(s): Status$[Error]` | 向标准输出写入 UTF-8 文本（Windows 交互控制台自动转 UTF-16） |
| `eprint(s)` / `eprintln(s): Status$[Error]` | 向标准错误写入 UTF-8 文本 |

### 4.4 时钟、休眠与密码学随机源

| 符号 | 说明 |
| --- | --- |
| `struct Instant` | 单调时钟时间点（仅用于测距，无公开裸构造）：`now`/`elapsed`/`duration_since`/`saturating_duration_since`/`checked_add`/`checked_sub`/`equal`/`compare`/`hash` |
| `now(): Time` | 读取当前系统墙钟 UTC 时间 |
| `sleep(d: Duration)` | 阻塞休眠至少 `d` 时长 |
| `random_bytes(dst: MutSlice$[u8]): Status$[Error]` | 从 OS 密码学安全随机源填充字节 |
| `random$[T](): Result$[T, Error]` | 基于 `T::random(&Random): T` 契约生成密码学随机值 |

### 4.5 进程与环境变量

| 符号 | 说明 |
| --- | --- |
| `exit(code: i32): never` | 立即终止当前进程并报告退出码 |
| `process_id(): u32` | 查询当前进程 PID |
| `exe_path(buf: MutSlice$[u8]): Result$[String, Error]` | 查询当前可执行文件完整路径 |
| `env_get(name, buf)` / `env_set(name, value)` / `env_remove(name)` / `env_exists(name)` | 当前进程环境变量读写、删除与存在性检查 |

### 4.6 平台逃生舱（`os::windows`）

`os::windows` 仅在 Windows 目标生效，包含两类符号：
1. **互操作辅助接口**：`WINDOWS_ERROR_DOMAIN`、`error_of_code(code: u32): Error`、`last_error(): Error`、`file_handle(file: &readonly File): &Opaque`（借出底层句柄）、`file_from_handle(handle: &Opaque): File`（移入并接管句柄所有权，须配 `File::close`）。
2. **Win32 原生 FFI 绑定**：保留微软官方符号名，不适用第 2 章 `snake_case` 规范。

---

## 5. `testing` 测试断言库

官方仓库路径：`repo = "aelang/testing"`（推荐在 `[dependencies]` 中配合 `when = { test = true }` 以 `key = "testing"` 引入）。

`testing` 仅依赖隐式核心库 `core` 与测试构建内嵌的 `__ae_test_abort` / `__ae_test_fail` / `__ae_test_log` 钩子（见[测试框架规范](./aelang-design-test.md)），**零 `os` 依赖、全平台通用**。

### 5.1 失败语义分工

- **`assert_*`（致命断言）**：条件不满足时输出诊断消息并立即调用 `__ae_test_abort`（退出码 `135`）中止当前测试，与业务 `trap`（退出码 `134`）严格区分。
- **`expect_*`（非致命断言）**：条件不满足时输出诊断消息并调用 `__ae_test_fail` 累加失败计数，继续执行当前测试剩余语句；测试返回后由测试运行器统一判 `FAIL`。
- 所有断言末尾统一接收 `msg: String`（推荐传 `@location()` 或 `@location("...")`），与 `core::trap(msg)` 保持一致。

### 5.2 公开接口清单

| 分组 | 函数签名 | 说明 |
| --- | --- | --- |
| 基础控制 | `fail(msg: String)`<br>`abort(msg: String): never`<br>`log(msg: String)` | 记录非致命失败 / 立即失败中止（退出码 `135`）/ 输出测试调试日志 |
| 布尔断言 | `assert(cond: bool, msg: String)`<br>`expect(cond: bool, msg: String)` | 校验布尔条件为 `true` |
| 通用相等 | `assert_eq$[T](actual: T, expected: T, msg: String)` / `expect_eq$[T]`<br>`assert_ne$[T](actual: T, unexpected: T, msg: String)` / `expect_ne$[T]`<br>`assert_ref_eq$[T](actual: &readonly T, expected: &readonly T, msg: String)` / `expect_ref_eq$[T]` | 基于 `require { T::equal }` 或 `require { T::ref_equal }` 比较 |
| 字符串与切片 | `assert_str_eq(actual: String, expected: String, msg: String)` / `expect_str_eq`<br>`assert_slice_eq$[T](actual: Slice$[T], expected: Slice$[T], msg: String)` / `expect_slice_eq$[T]` | `*_str_eq` 失败时打印 `actual`/`expected` 原文与差异字节位置；`*_slice_eq` 基于 `T::equal`，失败时报告长度差或首个差异下标 |
| 数值专用 | `assert_i64_eq(actual: i64, expected: i64, msg: String)` / `expect_i64_eq`<br>`assert_u64_eq(actual: u64, expected: u64, msg: String)` / `expect_u64_eq`<br>`assert_near_f64(actual: f64, expected: f64, tol: f64, msg: String)` / `expect_near_f64`<br>`assert_near_f32(actual: f32, expected: f32, tol: f32, msg: String)` / `expect_near_f32` | 整数比较失败时打印实际值与期望值；浮点近似比较正确处理 `NaN`（恒失败）与同号无穷大 |
| 解包型致命断言 | `assert_ok$[T, E](res: Result$[T, E], msg: String): T`<br>`assert_err$[T, E](res: Result$[T, E], msg: String): E`<br>`assert_status_ok$[E](st: Status$[E], msg: String)`<br>`assert_status_err$[E](st: Status$[E], msg: String): E`<br>`assert_some$[T](opt: Option$[T], msg: String): T`<br>`assert_none$[T](opt: Option$[T], msg: String)` / `expect_none$[T]` | 校验变体状态并直接返回解包载荷（`assert_ok`/`assert_err`/`assert_status_err`/`assert_some`），大幅减少测试内 `match` 样板 |
