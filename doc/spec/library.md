# aelang 库设计规范

本文档规定 aelang 核心库 `core`、官方库（`ae/*`）及推荐生态库共同遵循的设计原则、标准泛型契约与正交命名规范。

相关规范：
- [设计总览](./overview.md)：语言定位与设计哲学。
- [语言规范](./spec.md)：词法与句法、类型系统、存储与并发模型、求值规则、`trap`、FFI 及核心库受信任契约。
- [项目规范](./project.md)：项目配置、依赖解析与源码选择。
- [工具链规范](./toolchain.md)：命令行工具 `ae` 与目标平台契约。

## 分层与设计原则

aelang 库生态坚持**显式所有权、显式分配器、零隐式运行期与按需组合**，严格按“是否依赖操作系统”与能力边界分层：

1. **核心库 `core`（编译器隐式注入，零 OS 依赖）**：收敛全生态共享的基础词汇（基础标量、原子与内存原语、结果与错误模型、统一分配器与缓冲 I/O 抽象、视图、切片与 UTF-8 字符串、通用可变缓冲、时间值、哈希器与随机数接口）。`core` 不得声明外部依赖，不依赖隐式堆分配或全局初始化。
2. **操作系统库 `ae/os`（显式依赖）**：提供跨平台 OS 能力（虚拟页、拥有型分配器、文件与目录、控制台输出、单调/墙钟时间、密码学随机源、进程与环境变量等）及显式平台逃生舱（`os::windows`、`os::linux`、`os::macos`）。
3. **官方专项库 `ae/*`（独立项目，按需依赖）**：测试断言（`ae/testing`）、数据结构（`ae/ds`）、文本处理（`ae/text`）、数学（`ae/math`）、密码学与哈希/随机数算法（`ae/crypto`）、路径、并发、网络与编解码等均独立按需引入；所有动态内存接口显式接收 `Allocator` 或外部缓冲区，纯算法库保持零 OS 依赖。

## 正交命名规范

标准库统一采用**四词性正交命名法**：

```text
主语名词 :: [前置副词_] 谓词 [_介词] [_宾语名词] [_后置副词]
```

### 谓词

#### 所有权谓词

所有权谓词严格成对偶出现，分为**创生 / 湮灭对偶**与**移入 / 移出对偶**两类。

**创生 / 湮灭对偶**（线性资源的引入 `I → R` 与消去 `R → I` 严格 1 对 1 配对）：

| 创生谓词 | 湮灭谓词 | 语义 |
| --- | --- | --- |
| `new` | `destroy` | 拥有型复合资源的创生与销毁 |
| `alloc` | `free` | 分配器底层内存的分配与归还 |
| `open` | `close` | 外部 OS 句柄的打开与关闭 |
| `bind` / `connect` | `unbind` / `disconnect` | 网络端点的绑定与连接 |
| `acquire` / `reserve` | `release` / `unreserve` | 许可获取与虚拟空间预留 |
| `commit` / `map` / `lock` | `decommit` / `unmap` / `unlock` | 虚拟页提交、映射与同步锁 |
| `spawn` | `join` | 执行体（子进程、线程）的派生与汇合回收 |
| `create` / `enable` | `remove` / `disable` | 外部实体的创建与开关 |

**移入 / 移出对偶**（线性所有权转移 `R1 ⊸ R2`，不创生亦不销毁底层资源，总债务守恒）：

| 移入谓词 | 移出谓词 | 语义 |
| --- | --- | --- |
| `own` | `disown` | 显式接管所有权（`own_from_*`）与显式交出所有权（`disown_to_*`，原对象置空） |

所有权组合遵循**严格对偶、纯借用优先**原则：
- 常规组合优先采用零拷贝借用（`as_*`、`from_*`），使线性资源在所属类型内通过创生/湮灭对偶自然闭环；
- 确需跨类型或跨抽象边界转移所有权时，统一使用显式移动对偶 `own_from_*` ↔ `disown_to_*`。

#### 普通谓词

**常用对偶谓词**：
- `read` / `write`、`push` / `pop`、`insert` / `extract`、`grow` / `shrink`、`encode` / `decode`、`get` / `put`、`format` / `parse`

**常用非对偶谓词**：
- **值构造**：`make`
- **流游标**：`peek`、`take`、`skip`、`consume`、`flush`
- **原地操作**：`fill`、`copy`、`move`、`zero`、`swap`、`replace`、`rename`、`sync`、`seek`、`protect`、`shutdown`
- **算术与位运算**：`add`、`sub`、`mul`、`div`、`rem`、`negate`、`shift_left`、`shift_right`、`bit_and`、`bit_or`、`bit_xor`、`bit_not`
- **布尔谓词**：`is_*`、`has_*`、`start_with`、`end_with`、`contain`（使用动词原形）
- **比较与数学**：`equal`、`compare`、`min`、`max`、`clamp`、`abs`

### 介词

- **方向介词**：仅 `from`（入向）与 `to`（出向），只表数据流向，不承载所有权生杀。
- **其他关系介词**：`with` / `without`（附加配置或条件）、`in`（目标空间/范围）、`by`（策略/比较器）、`or`（回退值）、`if`（条件）、`at` / `before` / `after`（索引与先后）、`since` / `until` / `while` / `for`（时间与游标条件）。

### 名词、缩写与副词

- **大小写**：类型用 `PascalCase`，命名空间与函数用 `snake_case`，常量用 `SCREAMING_SNAKE_CASE`（平台原生 FFI 逃生舱保留平台官方符号名，不受此限）。
- **固有属性**：直接用名词，不加无意义 `get_` 前缀。
- **标准词表**：统一使用 `len`、`cap`、`size`、`pos`、`ctx`、`buffer`、`allocator`、`string`、`view`、`slice`、`array`、`seconds`、`milliseconds`、`microseconds`、`nanoseconds`、`id`、`handle`、`path`；仅允许强共识系统短词（`io`、`vt`、`utf8`、`utf16`、`cmd`、`env`、`dir`、`exe`、`temp`、`meta`、`raw`、`ref`、`le` / `be`、`min` / `max`、`cas`、`acq_rel` / `seq_cst`、`fn`、`simd`）。
- **前置副词**：`checked_*`（返回 `Result`）、`saturating_*`（饱和）、`try_*`（非阻塞尝试）、`volatile_*` / `unaligned_*`（特殊访存）。
- **后置副词**：`*_raw`（无类型裸字节与对齐原语）、`*_all`（循环/递归完成）、`*_exact`（精确字节或容量）、`*_zeroed`（分配并清零）、`*_weak`（弱 CAS）、`*_relaxed` / `*_acquire` / `*_release` / `*_acq_rel` / `*_seq_cst`（内存序）。

### 固定简写

仅非所有权构造/转换允许使用以下固定简写；**所有权谓词一律不可省略**（如 `new_from_*`、`new_with_*`、`own_from_*`、`disown_to_*`）：

| 简写 | 完整形式 | 语义 |
| --- | --- | --- |
| `from_*` | `make_from_*` | 由完整数据来源（纯值或借入视图）构造，不夺取入参所有权 |
| `with_*` | `make_with_*` | 按配置参数或辅助对象（部分/间接输入）构造，不承载所有权 |
| `as_*` | `lend_to_*` | 遗忘投影或零拷贝借出视图/接口，返回值生命周期绑定主体 |
| `to_*` | `cast_to_*` | 独立值转换或编码产出，返回值脱离主体生命周期 |
| `empty` / `zero` / `one` / `discard` / `failing` | `make_*` | 零值、空视图或哨兵值构造，债务为 0 |

### 单行审查不变量与参数顺序

| 调用形式 | 债务变化 | 释放责任与生命周期语义 |
| --- | :---: | --- |
| `T::make(...)` / `T::from_*(...)` / `T::with_*(...)` / `T::empty()` | 0 | 纯值或借用包装，无需释放 |
| `T::as_*(x)` | 0 | 遗忘投影或借出视图/接口（生命周期绑定 `x`），无需释放 |
| `T::to_*(x)` | 0 | 独立值转换或编码（脱离 `x`），无需释放 |
| `T::new*(...)` | +1 | 创生拥有型复合资源，必须配对 `T::destroy` |
| `T::open*(...)` | +1 | 打开外部 OS 句柄，必须配对 `T::close` |
| `T::spawn*(...)` | +1 | 派生执行体（子进程、线程），必须配对 `T::join`（或成功的 `T::try_join`） |
| `Allocator::alloc*` | +1 | 分配裸内存，必须配对 `free*` |
| `T::own_from_*(src)` | 来源 -1 / 主体 +1 | 所有权移入：接管 `src` 的所有权，此后由主体 `close` / `destroy` 终结 |
| `T::disown_to_*(x)` | 主体 -1 / 目标 +1 | 所有权移出：交出 `x` 的所有权（`x` 置空、不销毁底层），此后由目标终结 |

**参数顺序规则**（无例外）：

- 所有实例方法与值契约方法（含 `T::hash`、`T::format`）始终将接收者置于第 1 参数（变更/销毁用 `&T`，只读查询用 `&readonly T`，纯值与视图按值 `T` 传递），天然适配 `->` 接收器语法；
- 凡需 `Allocator` 的构造函数一律将 `alloc: Allocator` 置于第 1 参数。

## 标准泛型契约

跨库泛型代码通过 `require` 按需约束以下唯一签名的关联函数：

| 契约 | 标准签名 | 备注 |
| --- | --- | --- |
| 相等 | `T::equal(T, T): bool` | 仅纯值与只读视图 |
| 全序 | `T::compare(T, T): Ordering` | 仅纯值与只读视图；浮点使用 `partial_compare` / `total_compare` |
| 哈希 | `T::hash(T, &Hasher)` | 仅纯值与只读视图；浮点、可写视图与拥有型资源不提供；亦可通过 `h->write_value$[T](v)` 链式调用 |
| 格式化 | `T::format(T, &Writer, String): Status` | 仅纯值与只读视图；亦可通过 `w->write_fmt$[T](v, spec)` 链式调用 |
| 解析 | `T::parse(String, String): Result$[T]` | 亦可通过 `s->parse$[T](spec)` 链式调用 |
| 随机生成 | `T::random(&Random): T`、`T::random_range(&Random, T, T): T`、`T::random_range_inclusive(&Random, T, T): T` | 区间采样分别为 `[min, max)` 与 `[min, max]`（浮点无闭区间）；亦可通过 `r->next$[T]()` / `r->range$[T](min, max)` / `r->range_inclusive$[T](min, max)` 链式调用 |
| 零元 / 幺元 | `T::zero(): T`、`T::one(): T` | 加法 / 乘法单位元 |
| 算术 | `T::{add,sub,mul,div,rem}(T, T): T`、`T::negate(T): T` | 整型默认回绕（`div`/`rem` 非法时 `trap`）；浮点遵循 IEEE 754（无 `rem`）；无符号无 `negate` |
| 检查算术 | `T::checked_{add,sub,mul,div,rem}(T, T): Result$[T]`、`T::checked_negate(T): Result$[T]` | 溢出/下溢/除零返回 `Error`；按类型能力提供子集 |
| 饱和算术 | `T::saturating_{add,sub,mul}(T, T): T`、`T::saturating_negate(T): T` | 越界钳位至边界；按类型能力提供子集 |
| 位运算 | `T::bit_{and,or,xor}(T, T): T`、`T::bit_not(T): T`、`T::shift_{left,right}(T, usize): T` | 整型与位集类类型 |
