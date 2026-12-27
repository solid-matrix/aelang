# aelang 代码格式规范与 `ae fmt`

本文档规定 aelang 的官方默认代码风格及格式化工具 `ae fmt` 的行为约定。

---

## 1. 设计理念

- **零配置、唯一规范**：不提供风格配置文件（无 `.aefmt.toml`），所有项目共享同一套标准格式；严格幂等（反复执行 `ae fmt` 输出完全一致）。
- **无最大行宽限制**：不因标识符增减几个字符而触发全局重排，避免无意义的 diff 抖动；列表与长表达式的单/多行由源码中的显式换行或尾随逗号决定。
- **纯版式、零语义改动**：仅规范空白、缩进、换行与合法尾随逗号；绝不重排声明或注解顺序，绝不删改括号，绝不改写数字/字符串/字符字面量拼写（如 `0xFF_u8`、`1_000_i64` 保持原样），绝不丢失注释。

---

## 2. 基础排版规则

| 项目 | 规范 |
| --- | --- |
| 编码与换行符 | UTF-8（无 BOM），统一使用 LF（`\n`） |
| 缩进 | 4 个空格，禁止使用 Tab 缩进 |
| 行尾空白与文件尾 | 去除所有行尾空白；非空文件末尾保留恰好 1 个 `\n`，空文件保持 0 字节 |
| 行宽上限 | 无硬性最大行宽 |
| 空行折叠 | 文件开头与代码块 `{` 后 / `}` 前禁止空行；块内与成员列表内最多保留 1 个连续空行 |

### 顶层声明间距

- 任意带 `{ ... }` 体的声明（函数定义、完整 `struct`/`union`/`variant`/`enum`）与其相邻声明之间**固定留 1 个空行**；
- 连续的单行无体声明（如一组 `@import`、一组 `@public let` 常量或不完整 `struct`）之间保留原有的 0 或 1 个空行（多于 1 个空行折叠为 1 个），便于按组归类；
- 文件顶部注释与首个声明之间保留原有的 0 或 1 个空行。

---

## 3. 注释

- 保留全部 `//` 普通注释与 `///` 文档注释，不改写注释正文（仅修剪行尾空白）；
- 独立行注释对齐所在作用域缩进；
- 行尾注释与同行代码之间留 **1 个空格**。

---

## 4. 注解

- **顶层声明的注解**：所有注解**共用单独一行**置于声明上方（注解之间以 1 个空格分隔），随后换行接声明关键字；仅当注解之间夹带 `//` 注释时保留必要换行。
- **字段 / 变体分支 / 枚举成员 / 形参的注解**：与所修饰成员同行前置，与后继标识符间隔 1 个空格。

```ae
@public @intrinsic
func Atomic::fence_acquire();

@test @expect_trap("div zero")
func test_div_zero() {
    trap(@location("div zero"));
}

@public
struct FixedArena {
    @internal buffer: MutSlice$[u8],
    @internal pos: usize,
}
```

---

## 5. 类型、路径与泛型

| 构造 | 标准格式 | 说明 |
| --- | --- | --- |
| 命名空间与关联路径 | `core::String`、`Result$[T, E]::Ok` | `::` 两侧无空格 |
| 泛型参数与实参 | `Slice$[u8]`、`Result$[T, E]` | `$[` 紧贴，`[` 后与 `]` 前无空格，`,` 后 1 空格 |
| 数据引用 | `&T`、`&readonly T`、`& &T`、`& &func()` | 无修饰符紧贴；有修饰符间隔 1 空格；紧邻 `&` 或 `&func` 时强制插 1 空格避免词法合并为 `&&` |
| 数组类型 | `[16u]u8`、`[N + 1u]T` | `]` 与元素类型紧贴 |
| 函数引用类型 | `&func(i32, String): bool`、`&func(u32) cdecl: never` | `:` 紧贴前项、后 1 空格；调用约定前 1 空格 |
| 类型标注 | `x: i32`、`variant Option$[T]: u8`、`enum ErrorKind: u16` | `:` 紧贴名称、后 1 空格 |

---

## 6. 类型与函数声明

### 类型体（`struct` / `union` / `variant` / `enum`）

- 不完整声明：
  ```ae
  @public
  struct Opaque;
  ```
- 空体：
  ```ae
  @public
  enum Empty: u32 {}
  ```
- **非空体一律多行展开**，每项独占一行、缩进 4 空格，且**统一加尾随逗号**：

```ae
@public
enum ErrorKind: u16 {
    Unknown = 0_u16,

    // I/O
    InvalidInput = 1_u16,
    UnexpectedEof = 5_u16,
}

@public
variant Result$[T, E]: u8 {
    Ok: T,
    Err: E,
}
```

### 函数声明与 `require` 子句

- 无 `require` 时采用同行 `{`：
  ```ae
  @public
  func add(a: i32, b: i32): i32 {
      return a + b;
  }
  ```
- 带 `require` 子句时（含类型声明的静态 `require`），每条 `require` 独占一行并缩进 4 空格；静态约束写 `require (expr)`；无体声明 `;` 紧贴末条 `require`，有体声明的 `{` 独立换行顶格书写：
  ```ae
  @public
  func Result$[T, E]::equal(left: Result$[T, E], right: Result$[T, E]): bool
      require T::equal(T, T): bool
      require E::equal(E, E): bool
  {
      if (left is Result$[T, E]::Ok) {
          if (right is Result$[T, E]::Ok) {
              return T::equal(left as Result$[T, E]::Ok, right as Result$[T, E]::Ok);
          }
          return false;
      }
      if (right is Result$[T, E]::Err) {
          return E::equal(left as Result$[T, E]::Err, right as Result$[T, E]::Err);
      }
      return false;
  }
  ```

---

## 7. 语句与控制流

- **`if` / `else` / `while` 与语句块一律多行展开**（即使块内仅有 1 条语句，也不压成单行；空块保持 `{}`）：
  ```ae
  if (Status$[Error]::is_err(st)) {
      return st;
  } else if (done) {
      return Status$[Error]::Ok;
  } else {
      set pos = pos + 1u;
  }
  ```
- 关键字 `if`、`while`、`require` 与 `(` 间留 **1 空格**，`(` 后与 `)` 前无空格，`)` 与 `{` 间留 **1 空格**；
- `let x: T = expr;`、`let x = expr;`、`set lhs = rhs;`、`defer stmt;`、`return;`、`return expr;`、`break;`、`continue;`。

---

## 8. 列表、表达式与复合字面量

### 复合字面量

- 类型名或数组类型与 `{` **紧贴无空格**；
- 空字面量：`Error{}`、`[0u]u8{}`；
- **单行形态**（源码未在元素间隙换行、无尾随逗号且无内部注释）：`{` 后与 `}` 前各留 **1 空格**，无尾随逗号：
  ```ae
  Option$[usize]::Some{ 0u }
  Error{ domain = Error::CORE_DOMAIN, code = 0_u32, kind = ErrorKind::Unknown }
  [3u]u8{ 1_u8, 2_u8, 3_u8 }
  ```
- **多行形态**（源码在元素间隙换过行、带尾随逗号或含注释）：每项独占一行、+4 缩进、**强制尾随逗号**：
  ```ae
  Error{
      domain = Error::CORE_DOMAIN,
      code = 0_u32,
      kind = kind,
  }
  ```

### 括号列表（函数形参、调用实参、泛型 `$[...]`、`@builtin(...)`）

根据语法规范，以上位置禁止尾随逗号：
- 源码在元素分隔处未换行且无内部注释 → 保持单行（`,` 后 1 空格，括号内侧无空格）；
- 源码在元素分隔处存在换行或注释 → 规范为每项一行、+4 缩进、闭合 `)` / `]` 独立回退对齐（无尾随逗号）：
  ```ae
  @internal
  func fixed_arena_proc(
      ctx: &Opaque,
      op: u8,
      old_mem: MutSlice$[u8],
      align: usize,
      new_len: usize
  ): &u8 {
      ...
  }
  ```
- 若仅单个元素自身跨多行（如 `@const(ErrorDomain{\n ... \n})`），外层括号列表不强制拆行。

### 运算符与多行表达式

- 二元运算符（`+` `-` `*` `/` `%` `==` `!=` `<` `>` `<=` `>=` `<<` `>>` `&` `|` `^` `&&` `||` `is` `as`）两侧各 **1 空格**；
- 一元前缀运算符（`-` `!` `~` `*`）、后缀（`.field` `[i]` `(args)`）与内建（`@sizeof(T)`）紧贴操作数；
- 源码在二元运算符前后显式换行时，统一将**运算符置于新行行首并缩进 4 空格**；在 `.member` 前显式换行时，`.` 置于新行行首并缩进 4 空格：
  ```ae
  return mem_addr >= base_addr
      && mem_addr - base_addr <= cur_pos
      && cur_pos - (mem_addr - base_addr) == old_mem.len;
  ```

---

## 9. 使用 `ae fmt`

```text
ae fmt [paths...] [--check] [--stdin] [--diag-format <text|jsonl>] [--color <auto|always|never>]
```

- `ae fmt`（不传路径）：读取当前目录 `project.ae.toml`，格式化本项目全部 `[sources]` 与 `[tests]` 中的 `.ae` 文件（不扫描 `build/` 与外部依赖）；
- `ae fmt <file_or_dir>...`：直接格式化指定的 `.ae` 文件或递归扫描目录中的所有 `.ae` 文件（无需 `project.ae.toml`，可独立用于单文件或编辑器保存钩子）；
- `ae fmt --check [paths...]`：仅校验不写盘；若有文件不符合标准格式，向 `stdout` 逐行输出待格式化文件路径并以退出码 `1` 退出，全部合规返回 `0`；
- `ae fmt --stdin`：从 `stdin` 读取源码并将格式化结果输出至 `stdout`（不可与路径参数或 `--check` 混用）；
- 遇语法错误时向 `stderr` 输出标准 `PARSE` 诊断（支持 `--diag-format=jsonl`），不覆盖损坏原文件并返回退出码 `1`。
