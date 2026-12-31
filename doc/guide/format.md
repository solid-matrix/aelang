# 代码格式指南

aelang 提供零配置的官方格式化工具 `ae fmt`，所有项目共享同一套唯一代码风格：

- **零配置、严格幂等**：不提供风格配置文件，反复执行 `ae fmt` 输出完全一致；
- **无最大行宽限制**：不按列宽强制折行，单行/多行由源码中的显式换行或尾随逗号决定，避免无意义的 diff 抖动；
- **纯版式、零语义改动**：只调整空白、缩进、换行与合法尾随逗号；不重排声明或注解，不改写数字/字符串字面量（如 `0xFF_u8`、`1_000_i64`），不丢失任何注释。

---

## 1. 使用 `ae fmt`

```text
ae fmt [paths...] [--check] [--stdin]
```

- `ae fmt`：格式化当前项目（需存在 `project.ae.toml`）下 `[source]` 与 `[test]` 中的全部 `.ae` 文件；
- `ae fmt <file_or_dir>...`：格式化指定 `.ae` 文件或递归格式化目录中的 `.ae` 文件（无需 `project.ae.toml`）；
- `ae fmt --check [paths...]`：仅检查不写盘；有未格式化文件时向 `stdout` 输出文件路径并返回退出码 `1`，全部合规返回 `0`（适合 CI）；
- `ae fmt --stdin`：从标准输入读取源码并向 `stdout` 输出格式化结果（不可与路径或 `--check` 混用）；
- 遇语法错误时向 `stderr` 报 `PARSE` 诊断，不会覆盖原文件，并返回退出码 `1`。

---

## 2. 默认代码风格速查

### 基础排版

- **编码与缩进**：UTF-8（无 BOM）、LF 换行、4 空格缩进（禁止 Tab）、去除行尾空白、非空文件末尾恰好 1 个换行；
- **空行**：文件开头及 `{` 后 / `}` 前不留空行；块内与成员列表内最多保留 1 个连续空行；
- **顶层声明间距**：带 `{ ... }` 体的声明与相邻声明之间固定留 1 空行；连续的单行无体声明（如一组 `let` 常量或 `@import`）保留原有的 0 或 1 空行；
- **注释**：独立注释对齐所在作用域缩进，行尾注释与代码间留 1 空格。

### 注解

- **顶层声明**：所有注解**共用单独一行**放在声明关键字上方（注解间留 1 空格）；
- **字段 / 分支 / 枚举成员 / 形参**：与所修饰项同行前置，间隔 1 空格。

```ae
@public @intrinsic
func Atomic::fence_acquire();

@public
struct FixedArena {
    @internal buffer: Slice$[u8],
    @internal pos: usize,
}
```

### 类型体、函数与控制流

- **类型体**（`struct` / `union` / `variant` / `enum`）：不完整声明用 `;`，空体用 `{}`，**非空体一律多行展开并统一加尾随逗号**；
- **`require` 子句**：每条独占一行并缩进 4 空格；有体声明的 `{` 独立换行顶格；无 `require` 时 `{` 同行；
- **控制流**：`if` / `else` / `while` 一律多行展开（即使只有 1 条语句也不压成单行）；`if`、`while`、`require` 后接 `(` 留 1 空格。

```ae
@public
variant ResultWith$[T, E]: u8 {
    Value: T,
    Error: E,
}

@public
func ResultWith$[T, E]::equal(left: ResultWith$[T, E], right: ResultWith$[T, E]): bool
    require T::equal(T, T): bool
    require E::equal(E, E): bool
{
    match (left)
    ::Value as lv {
        match (right)
        ::Value as rv {
            return T::equal(lv, rv);
        }
        ::Error {
            return false;
        }
    }
    ::Error as le {
        match (right)
        ::Value {
            return false;
        }
        ::Error as re {
            return E::equal(le, re);
        }
    }
}
```

### 复合字面量、括号列表与多行表达式

- **复合字面量**（`Type{ ... }`、`Array$[T, N]{ ... }`）：`{` 紧贴类型名；单行时 `{` 后与 `}` 前各留 1 空格且无尾逗号；源码显式换行或带尾逗号时展开为每项一行 + 强制尾逗号：
  ```ae
  Option$[usize]::Some{ 0u }
  
  Error{
      domain = Error::CORE_DOMAIN,
      code = 0_u32,
      kind = kind,
  }
  ```
- **括号列表**（形参、调用实参、泛型 `$[...]`、`@builtin(...)`，语法禁止尾逗号）：源码未在分隔处换行则保持单行；显式换行则每项一行、闭合括号回退对齐；
- **类型与路径**：`::` 两侧无空格；`$[T, E]`、`Array$[u8, 16u]`、`&T` 紧贴；`&readonly T`、`& &T` 间隔 1 空格；`:` 紧贴前项、后 1 空格（`x: i32`、`&func(i32): bool`）；
- **运算符与换行**：二元运算符（含 `is` / `as`）两侧各 1 空格，一元前缀/后缀紧贴操作数；显式折行时，二元运算符或 `.member` 的 `.` 置于新行行首并缩进 4 空格：
  ```ae
  return mem_addr >= base_addr
      && mem_addr - base_addr <= cur_pos
      && cur_pos - (mem_addr - base_addr) == old_mem.len;
  ```
