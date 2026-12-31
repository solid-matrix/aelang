# aelang 语法规范

本文档是 aelang 词法与句法的权威规范，使用 EBNF 规定单个源文件（`.ae`）的词法记号与语法结构。

依据本文的分词规则、产生式和正文约束，仅凭当前源文件即可唯一确定语法结构，无需查询符号表、类型信息或其他源文件。

语言定位与设计哲学见[设计总览](./overview.md)。名称解析、类型检查、求值与运行期行为见[语义规范](./semantic.md)。项目组织与构建配置见[项目规范](./project.md)。

## 记法与解析约定

小写开头的名称表示词法规则，大写开头的名称表示句法规则。词法规则以源码字符为输入，句法规则以词法记号为输入。句法产生式中引用的词法规则表示相应种类的单个记号。

句法分析以 `Program` 为入口，允许空文件，必须解析至文件末尾（EOF）。句法产生式仅约束源码结构。通过句法分析的构造仍须满足语义规范对名称、类型、声明完整性、注解位置及控制流等方面的约束。

EBNF 中，双引号表示终结符，并列表示连接，`|` 表示选择，`( )` 分组，`[ ]` 可选，`{ }` 重复零次或多次，`…` 表示按 Unicode 标量值顺序的闭区间。每条产生式以 `.` 结束。终结符内可用 `\"`、`\\`、`\f`、`\n`、`\r`、`\t`、`\v` 转义。

终结符区分大小写。正文规定的词法限制、相邻性与消歧规则和产生式具有同等效力。

- **记号相继**指两个记号之间没有其他记号。除明确要求源码相邻外，相继记号之间允许出现空白或注释。
- **源码相邻**指两者之间没有任何字符，包括空白和注释。
- 仅 `struct` 和 `union` 的字段列表、`variant` 分支列表、`enum` 成员列表及复合字面量元素列表允许尾随逗号。

## 词法

### 源码、空白与注释

源码使用 UTF-8，仅忽略文件开头的单个 BOM（U+FEFF，字节序列 `EF BB BF`）。任何位置出现非法 UTF-8 序列或原始 NUL 字节（U+0000）均报词法错误，包括注释与字面量内部。通过转义表示 U+0000 合法。

按最长匹配分词。空白、普通注释和文档注释分隔记号，不参与句法匹配。换行不插入分号。

```ebnf
white_space           = " " | "\t" | "\v" | "\f" | "\n" | "\r" .
comment               = line_comment | documentation_comment .
line_comment          = "//" { comment_char } .
documentation_comment = "///" { comment_char } .
```

`comment_char` 是除 NUL、CR、LF 外的任意 Unicode 标量值。仅在字符和字符串字面量外识别注释。`///` 优先于 `//`（`////` 及更多连续斜杠亦归入文档注释），两种注释均在 CR、LF 或文件末尾结束。不支持块注释。

### 标识符与保留字

```ebnf
letter        = "A" … "Z" | "a" … "z" | "_" .
decimal_digit = "0" … "9" .
binary_digit  = "0" | "1" .
octal_digit   = "0" … "7" .
hex_digit     = "0" … "9" | "A" … "F" | "a" … "f" .
identifier    = letter { letter | decimal_digit } .
```

完整标识符与下列拼写相同时，识别为保留字，不得用于要求 `identifier` 的位置。其余符合标识符词法规则的名称均按普通标识符识别。

```text
func        struct      union       variant     enum
let         var         set         require
if          else        match       while       defer
break       continue    return      never
readonly    writeonly   noaccess
is          as
```

### 运算符与标点

```text
+    -    *    /    %
==   !=   <    >    <=   >=
<<   >>
~    &    |    ^
!    &&   ||
(    )
[    ]
{    }
.    ,    :    ::    ;    ->
=    @    $[
```

`@` 与其后的标识符必须在源码中相邻。多字符运算符和标点（含 `::`、`->`、`$[`、`&&` 等）各为单个记号，不得在内部插入空白或注释。`&&` 在表达式中是逻辑与运算符；在类型或 `TypeOrExpr` 起点位置，解析器将连续的 `&&` 原位拆分为嵌套的读写引用前缀（见「类型」），因此 `&&T`、`&&readonly T`、`&&func()` 分别等价于 `& &T`、`& &readonly T`、`& &func()`。

### 数字字面量

```ebnf
int_lit          = int_lit_body [ [ "_" ] int_lit_suffix ] .

int_lit_body     = decimal_lit | binary_lit | octal_lit | hex_lit .

decimal_lit      = "0"
                   | nonzero_digit { [ "_" ] decimal_digit } .

binary_lit       = "0b" [ "_" ] binary_digits .
octal_lit        = "0o" [ "_" ] octal_digits .
hex_lit          = "0x" [ "_" ] hex_digits .

decimal_digits   = decimal_digit { [ "_" ] decimal_digit } .
binary_digits    = binary_digit { [ "_" ] binary_digit } .
octal_digits     = octal_digit { [ "_" ] octal_digit } .
hex_digits       = hex_digit { [ "_" ] hex_digit } .

int_lit_suffix   = "i8" | "i16" | "i32" | "i64"
                   | "u8" | "u16" | "u32" | "u64"
                   | "i" | "u" .

nonzero_digit    = "1" … "9" .

float_lit        = decimal_float [ [ "_" ] float_lit_suffix ]
                   | decimal_lit [ "_" ] float_lit_suffix .

decimal_float    = decimal_lit "." decimal_digits [ decimal_exponent ]
                   | decimal_lit decimal_exponent .

decimal_exponent = "e" [ "+" | "-" ] decimal_digits .

float_lit_suffix = "f32" | "f64" .
```

十进制整数部分除单个 `0` 外不得以零开头。小数部分、指数和非十进制数字允许前导零。进制前缀仅限 `0b`、`0o`、`0x`，前缀后可紧跟一个 `_`，如 `0x_FF_u8`。整型后缀 `i` 和 `u` 分别对应 `isize` 和 `usize`。

浮点字面量仅支持十进制，指数标记仅限小写 `e`。指数使用十进制数字，数字之间可用单个 `_` 分隔。十六进制字面量不接受浮点后缀，`0x1E3` 与 `0x1_f32` 中的 `E`、`f` 均为十六进制数字。

仅当扫描十进制整数部分且 `.` 后紧跟十进制数字时，才将 `.` 作为小数点并入数字记号。例如，`1.5` 是一个浮点字面量，`0x1.fp2` 分为 `0x1`、`.` 和 `fp2` 三个记号。

数字字面量后不得紧邻 `letter` 或 `decimal_digit`。进制前缀、数字分隔符、指数或后缀不合法时，按一个非法数字记号报错，不回退到较短的合法前缀。

### 字节、字符、字符串与转义

```ebnf
byte_lit       = "b'" ( byte_char | byte_escape ) "'" .
rune_lit       = "'" ( rune_char | escape ) "'" .
string_lit     = "\"" { string_char | escape } "\"" .

byte_escape    = simple_escape | hex_escape .
escape         = byte_escape | unicode_escape .
simple_escape  = "\\'" | "\\\"" | "\\\\"
                 | "\\0" | "\\n" | "\\r" | "\\t" .
hex_escape     = "\\x" ( "0" … "7" ) hex_digit .
unicode_escape = "\\u{" hex_digit { hex_digit } "}" .
```

`byte_lit` 的前缀 `b` 与开单引号 `'` 必须源码相邻。`byte_char` 为单个 ASCII 字符（`0x01` 至 `0x7F`），排除 NUL、单引号、反斜杠、CR 和 LF。字节字面量仅支持 `simple_escape` 与 `hex_escape`（`\x00` 至 `\x7F`），不支持 `unicode_escape`（`\u{...}`）和非 ASCII 字符；语言不支持字节字符串字面量 `b"..."`。

`rune_char` 和 `string_char` 均为单个 Unicode 标量值，排除 NUL、反斜杠、CR 和 LF。前者另排除单引号，后者另排除双引号。字符和字符串共用转义规则，`\xNN` 的范围为 `\x00` 至 `\x7F`。相邻字符串字面量不隐式拼接。

| 简单转义 | Unicode 标量值 | 含义 |
| --- | --- | --- |
| `\'` | `U+0027` | 单引号 |
| `\"` | `U+0022` | 双引号 |
| `\\` | `U+005C` | 反斜杠 |
| `\0` | `U+0000` | 空字符（NUL） |
| `\n` | `U+000A` | 换行（LF） |
| `\r` | `U+000D` | 回车（CR） |
| `\t` | `U+0009` | 水平制表符（HT） |

`unicode_escape` 的花括号内限 1–6 位十六进制数字，数值必须在 `U+0000`–`U+D7FF` 或 `U+E000`–`U+10FFFF` 范围内。

## 名称与通用构造

### 名称路径与泛型实参

```ebnf
NameSegment = identifier [ "$[" TypeOrExpr { "," TypeOrExpr } "]" ] .
Named       = NameSegment { "::" NameSegment } .
```

名称路径由 `::` 分隔的一个或多个名称段组成。每段均可带非空泛型实参列表，如 `math::Vector$[T, 4u]`。`$[` 是单个多字符标点记号，不得在 `$` 与 `[` 之间插入空白或注释；名称与 `$[` 之间允许空白，例如 `Vector $[T]` 与 `Vector$[T]` 语法等价。

### 注解与内建表达式

```ebnf
Annotations = Annotation { Annotation } .
Annotation  = "@" identifier [ AtArguments ] .
BuiltinExpr = "@" identifier AtArguments .
AtArguments = "(" [ TypeOrExpr { "," TypeOrExpr } ] ")" .
```

注解可省略实参括号，内建表达式必须带括号。`@f(x)(y)` 中的 `@f(x)` 构成内建表达式，后续 `(y)` 构成普通调用。

### 类型与表达式的消歧

```ebnf
TypeOrExpr = ReferenceType | FuncType | Expr .
```

泛型实参与 `AtArguments` 中的实参共用 `TypeOrExpr`。独立名称路径按 `Expr` 解析为 `Named`（含 `Array$[T, N]` 等泛型类型及其复合字面量 `Array$[T, N]{ ... }`），其含义由语义分析确定。

| 实参 | 语法结构 |
| --- | --- |
| `T` | 名称路径 |
| `&T` | 数据引用类型 |
| `&func(T): T` | 函数引用类型 |
| `Array$[T, 4u]` | 名称路径（泛型固定数组类型） |
| `Array$[T, 1u]{ x }` | 复合字面量 |
| `Array$[T, 1u]{ x }[0u]` | 下标表达式 |

## 类型

```ebnf
Type          = Named | ReferenceType | FuncType .

ReferenceType = "&" [ "readonly" | "writeonly" | "noaccess" ] Type .
FuncType      = "&" "func" "(" [ Type { "," Type } ] ")" [ CallConv ] [ ":" ( Type | "never" ) ] .
```

`never` 仅可出现在函数声明、函数引用类型与能力约束的返回位置，不能作为类型使用。例如，`&func(String): never` 合法，`&never` 非法。

类型起点的连续 `&&` 记号（如 `&&T`、`&&readonly T`、`&&func()`、`&&&T`）由解析器按逐个 `&` 拆分为嵌套引用类型，其语义与 `& &T`、`& &readonly T`、`& &func()`、`& & &T` 完全一致。引用权限修饰词仅绑定紧邻其左侧的单个 `&`。

## 声明

### 源文件与顶层声明

```ebnf
Program = { Decl } .
Decl    = StructDecl | UnionDecl | VariantDecl | EnumDecl | LetDecl | FuncDecl .
```

### 类型声明

```ebnf
StructDecl  = [ Annotations ] "struct" identifier [ GenericParameterList ]
              { StaticRequire } ( ";" | "{" [ Field { "," Field } [ "," ] ] "}" ) .
UnionDecl   = [ Annotations ] "union" identifier [ GenericParameterList ]
              { StaticRequire } ( ";" | "{" [ Field { "," Field } [ "," ] ] "}" ) .
Field       = [ Annotations ] identifier ":" Type .

VariantDecl = [ Annotations ] "variant" identifier [ GenericParameterList ] ":" Type
              { StaticRequire } ( ";" | "{" [ VariantCase { "," VariantCase } [ "," ] ] "}" ) .
VariantCase = [ Annotations ] identifier [ ":" Type ] .

EnumDecl    = [ Annotations ] "enum" identifier ":" Type
              ( ";" | "{" [ EnumMember { "," EnumMember } [ "," ] ] "}" ) .
EnumMember  = [ Annotations ] identifier [ "=" Expr ] .
```

`variant` 在类型名和可选的泛型形参列表后显式指定标签类型，如 `variant Option$[T]: u8 { None, Some: T }`。分支名后的可选类型指定该分支的载荷类型。标签类型与 `enum` 底层类型的合法性由语义分析检查。

### 绑定与函数声明

```ebnf
LetDecl              = [ Annotations ] "let" [ Associated "::" ] identifier ":" Type [ "=" Expr ] ";" .

FuncDecl             = [ Annotations ] "func" [ Associated "::" ] identifier [ GenericParameterList ]
                       CallParameterList [ CallConv ] [ ":" ( Type | "never" ) ] { RequireClause }
                       ( ";" | BlockStmt ) .
RequireClause        = StaticRequire | CapabilityRequire .
StaticRequire        = "require" "(" Expr ")" .
CapabilityRequire    = "require" identifier "::" identifier "(" [ Type { "," Type } ] ")"
                       [ CallConv ] [ ":" ( Type | "never" ) ] .

GenericParameterList = "$[" GenericParameter { "," GenericParameter } "]" .
GenericParameter     = [ Annotations ] identifier [ ":" Type ] .

CallParameterList    = "(" [ CallParameter { "," CallParameter } ] ")" .
CallParameter        = [ Annotations ] identifier ":" Type .

CallConv             = identifier .

Associated           = identifier [ "$[" identifier { "," identifier } "]" ] .
```

函数声明中，`func` 后的首段标识符与紧随的 `$[...]` 列表可能与 `Associated` 具有相同前缀；仅当标识符之后或该标识符列表的 `]` 之后紧接 `::` 时按 `Associated` 解析，否则按函数名及自身的 `GenericParameterList` 解析。

静态约束的条件须带括号。类型声明仅接受静态约束，函数声明可交错列出静态约束与能力约束。约束的适用范围由语义规范规定。

调用约定按普通标识符解析，允许使用的名称由语义规范规定。

## 语句

```ebnf
Stmt         = BlockStmt | LetStmt | SetStmt | IfStmt | MatchStmt | WhileStmt | DeferStmt
               | BreakStmt | ContinueStmt | ReturnStmt | ExprStmt .

BlockStmt    = "{" { Stmt } "}" .
LetStmt      = "let" identifier [ ":" Type ] "=" Expr ";" .
SetStmt      = "set" Expr "=" Expr ";" .
ExprStmt     = Expr ";" .

IfStmt       = "if" "(" Expr ")" BlockStmt
               [ "else" ( IfStmt | BlockStmt ) ] .
MatchStmt    = "match" "(" Expr ")" MatchArm { MatchArm } [ MatchElse ] .
MatchArm     = MatchCase { "," MatchCase } BlockStmt .
MatchCase    = "::" identifier [ "as" identifier ] .
MatchElse    = "else" BlockStmt .
WhileStmt    = "while" "(" Expr ")" BlockStmt .
BreakStmt    = "break" ";" .
ContinueStmt = "continue" ";" .
ReturnStmt   = "return" [ Expr ] ";" .

DeferStmt    = "defer" Stmt .
```

`if`、`while` 与 `match` 的主体表达式均强制带圆括号，从而避免与复合字面量花括号 `{` 产生歧义。`match` 须至少包含一个 `MatchArm`；多分支合并列表（`::A, ::B`）不允许尾随逗号，多分支与 `as` 绑定的合法组合及穷尽性由语义阶段检查。

## 表达式

### 优先级与结合性

表达式按产生式的嵌套层次分组。下表按优先级从高到低排列。

| 级别 | 运算符或形式 | 结合性 |
| --- | --- | --- |
| 1 | 字面量、名称路径、内建表达式、分组表达式 | — |
| 2 | `.field`、`->method[$[...]] (args)`、`[index]`、`(args)` | 左 |
| 3 | `-`、`!`、`~`、`*`（解引用） | 右 |
| 4 | `is`、`as` | 左 |
| 5 | `*`、`/`、`%` | 左 |
| 6 | `+`、`-` | 左 |
| 7 | `<<`、`>>` | 左 |
| 8 | `&` | 左 |
| 9 | `^` | 左 |
| 10 | `\|` | 左 |
| 11 | `==`、`!=`、`<`、`>`、`<=`、`>=` | 不可连写 |
| 12 | `&&` | 左 |
| 13 | `\|\|` | 左 |
| 14 | `var expr` | 右 |

`*p is ::Value` 按 `(*p) is ::Value` 分组。对 `as` 的提取结果继续访问字段、调用方法、取下标或调用时，须将提取表达式括起，如 `(v as ::Value).field`、`(v as ::Value)->len()`、`(v as ::Array)[0u]`、`(v as ::Callback)(x)`。对解引用结果调用方法时同理，如 `(*p)->add(1)`；`*list->at(0u)` 按 `*(list->at(0u))` 分组。`var` 位于表达式最低优先级，因此 `var a + b` 按 `var (a + b)` 分组；`var` 的合法使用位置由语义规范进一步约束。

### 运算表达式

```ebnf
Expr               = "var" Expr | LogicalOrExpr .
LogicalOrExpr      = LogicalAndExpr { "||" LogicalAndExpr } .
LogicalAndExpr     = RelationalExpr { "&&" RelationalExpr } .
RelationalExpr     = BitwiseOrExpr [ ComparisonOp BitwiseOrExpr ] .
ComparisonOp       = "==" | "!=" | "<" | ">" | "<=" | ">=" .
BitwiseOrExpr      = BitwiseXorExpr { "|" BitwiseXorExpr } .
BitwiseXorExpr     = BitwiseAndExpr { "^" BitwiseAndExpr } .
BitwiseAndExpr     = ShiftExpr { "&" ShiftExpr } .
ShiftExpr          = AdditiveExpr { ( "<<" | ">>" ) AdditiveExpr } .
AdditiveExpr       = MultiplicativeExpr { ( "+" | "-" ) MultiplicativeExpr } .
MultiplicativeExpr = VariantExpr { ( "*" | "/" | "%" ) VariantExpr } .
VariantExpr        = UnaryExpr { ( "is" | "as" ) "::" identifier } .
UnaryExpr          = ( "-" | "!" | "~" | "*" ) UnaryExpr | PostfixExpr .

PostfixExpr        = PrimaryExpr { PostfixDot | PostfixMethodCall | PostfixCall | PostfixIndex } .
PostfixDot         = "." identifier .
PostfixMethodCall  = "->" NameSegment "(" [ Expr { "," Expr } ] ")" .
PostfixIndex       = "[" Expr "]" .
PostfixCall        = "(" [ Expr { "," Expr } ] ")" .
```

### 初等表达式与复合字面量

```ebnf
PrimaryExpr        = LitExpr | Named | BuiltinExpr | "(" Expr ")" .
LitExpr            = int_lit | float_lit | byte_lit | rune_lit | string_lit | CompositeLit .

CompositeLit       = Named "{" [ NamedElements | PositionalElements ] "}" .
NamedElements      = NamedElement { "," NamedElement } [ "," ] .
NamedElement       = identifier "=" Expr .
PositionalElements = Expr { "," Expr } [ "," ] .
```

在初等表达式中，当 `Named` 的后继记号为 `{` 时，整体按 `CompositeLit` 解析，否则按 `Named` 解析。
