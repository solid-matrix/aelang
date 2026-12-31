# COMPILER syntax

> 适用规范：[aelang 语言规范](../spec/spec.md)
> 文档性质：语法分析模块实现指南与验收契约

`ae_syntax` 将单个源文件解析为保留源码位置的只读 AST。语法规范决定哪些输入合法，本文规定如何表示解析结果、如何定位错误，以及如何验收模块。实现只依赖 [COMPILER common](./common.md) 提供的公共类型和服务，模块边界遵循 [COMPILER overview](./overview.md)。

解析从 `Program` 开始，成功时必须消费至 EOF。判断只依赖当前文件的字节，不读取项目配置、依赖或符号表。名称解析、注解合法性、约束求解、类型检查、字面量解码、常量求值与控制流检查由[语义阶段](./semantic.md)（对齐[语言规范](../spec/spec.md)）负责。

## 1. 入口与所有权

模块以 C17 静态库交付。公开接口须自包含、可重复包含，提供结果类型和唯一解析入口。扫描器、记号、解析上下文及临时缓冲区均为模块私有。

```c
typedef struct SyntaxParseResult {
    const SyntaxProgram *program;
    DiagnosticSlice diagnostics;
} SyntaxParseResult;

SyntaxParseResult ae_syntax_parse(const Source *source, Arena *result_arena);
SyntaxParseResult ae_syntax_parse_ex(
    const Source *source,
    bool collect_comments,
    Arena *result_arena
);
```

调用方借出不可变的 `Source` 和可分配的 `Arena`。模块不访问文件系统，不向 `stdout` 或 `stderr` 输出，不维护可变全局业务状态。

| 结果 | `program` | `diagnostics` |
| --- | --- | --- |
| 成功 | 完整的 `const SyntaxProgram *` | `{NULL, 0}` |
| 词法或句法错误、嵌套超限 | `NULL` | 恰好一条诊断 |

空文件和只有空白或注释的文件也返回根节点。失败时不发布部分树，不承诺回退已分配空间。返回后 `errno` 未指定。

- `source`、`result_arena`、`content.data`、`line_starts` 为空指针或 `line_count == 0` 时，Debug 与 Release 均调用 `abort()`。空文件也须满足这些前提。其他可检测的结构错误、分配失败与尺寸溢出遵循 `common` 契约。悬空指针、虚报长度和数据竞争无行为保证。
- AST、子节点指针数组和非空诊断数组归 `result_arena` 所有，发布后地址稳定。解析器不重置或销毁调用方的分配域，不修改输入或此前的结果。
- `SyntaxProgram` 不保存 `Source`。调用方须维护两者的对应关系，并在使用结果期间保持分配域、源码对象和源码缓冲区有效。
- 同一线程可顺序复用分配域。多个线程可使用各自创建的独立分配域并发解析同一只读输入。

## 2. 扫描与源码定位

### 单次解析的状态

每次调用建立独立的解析上下文，保存输入、结果分配域、扫描偏移、当前记号、前瞻状态、嵌套深度和首条错误。记号至少携带种类和字节范围，原始拼写可由范围直接取得。

1. 扫描器按需跳过空白和注释，按最长匹配返回记号。EOF 的范围为 `[content.length, content.length)`，重复读取 EOF 不推进偏移。
2. 解析器按声明顺序消费记号。每次循环要么消费输入，要么结束当前结构或报告错误。前瞻不得改变已提交的消费位置。前瞻发现的错误仅在解析需要该位置时生效。
3. 构造列表时可暂存子节点指针，完成后按源码顺序交付只读序列。结果不得借用临时容器或解析上下文的内存。
4. 到达 EOF 后发布完整根节点。首个错误确定时停止解析，仅发布诊断。两条路径均须释放由模块单独持有的临时资源。

### 输入边界

以 `content.length` 判定 EOF，不能把内嵌 NUL 当作结束。`SourceManager` 已剥离文件开头的一个 BOM，扫描器不得再次剥离。即使在注释和字面量中也检查 UTF-8 与原始 NUL。不得因预扫描整个文件而优先报告后文错误。

### 记号边界

| 输入 | 扫描要求 |
| --- | --- |
| 空格、HT、VT、FF、CR、LF | 分隔记号，换行不补分号 |
| `///`、`//` | 仅在字面量外识别，优先识别文档注释（`////` 及更多连续斜杠亦归入文档注释），跳过至 CR、LF 或 EOF，不生成 AST 节点 |
| `never`、`nevermore` | 对完整 ASCII 标识符查保留字表，前者为保留字，后者为标识符 |
| `trap`、`true`、`false`、`cdecl`、`system` | 普通标识符，不查询语义环境 |
| `@name`、`@ name` | `@` 与标识符分别成记号，用前者的结束偏移和后者的起始偏移检查源码相邻性 |
| `A $ [T]`、`!x`、`a != b` | `$` 与 `[` 独立成记号，`!` 用于逻辑非，`!=` 为单个比较记号 |
| `& &T`、`&&T` | 前者含两个 `&`，后者以单个 `&&` 开头 |
| `1.5`、`1f32`、`0x1E3`、`0x1_f32`、`0x1.fp2` | 依次为两个浮点示例、两个十六进制整数和三个记号 `0x1`、`.`、`fp2` |

数字先按进制确定主体。仅十进制整数部分后的点且下一字符为十进制数字时才并入小数点。指数标记为小写 `e`。十六进制字面量不接受浮点后缀，`0x1_f32` 中的 `f` 是十六进制数字，按十六进制整数分词。错误前缀、分隔符、指数、后缀或紧邻的标识符字符按整个非法拼写诊断。合法数字不受宿主机数值范围限制。

字符字面量恰含一个标量或转义。字符串可为空，相邻字符串不拼接。检查引号、原始换行、7 种简单转义（`\'`、`\"`、`\\`、`\0`、`\n`、`\r`、`\t`）、`\x00` 至 `\x7F` 及 `\u{…}` 的位数和标量范围。保留原始拼写，不在扫描时构造语言值。

### 字节范围

所有 `Span` 均为相对 `Source.content` 的左闭右开字节区间。根覆盖 `[0, content.length)`。普通节点从首记号起至末记号之后，包含内部空白与注释，排除首尾空白和注释。父区间包含子区间。列表分隔逗号不计入元素。

- 声明、形参及成员从首个注解的 `@` 或自身首记号开始。以分号结束的声明和语句包含分号。块和复合字面量包含右花括号。
- 名称段包含实参列表的 `]`。关联前缀排除末尾 `::`。约束从 `require` 起，止于条件右括号或完整能力签名末尾。
- 后缀链从原表达式起，逐层扩展至成员名、`]` 或 `)`。一元表达式从运算符起，二元、`is` 和 `as` 从左操作数起。显式分组包含两侧括号。
- `SyntaxIdentifier.value` 与四种原子字面量的 `raw_value` 直接引用 `content.data + span.begin`，长度为 `span.end - span.begin`。保留引号、转义、前缀、分隔符和后缀，不保证以 NUL 结尾。

`op_span` 覆盖触发操作的完整记号。二元表达式记录运算符，`IsExpr` 和 `AsExpr` 分别记录 `is` 和 `as`，`CallExpr` 和 `IndexExpr` 分别记录左圆括号和左方括号。范围不含两侧空白与注释，必须落在 `header.span` 内。一元运算符可直接取节点起点，字段名使用 `member` 的范围。

源码位置查询按普通内建表达式解析。`@location("bad")` 的节点从 `@` 起，语义阶段可直接用 `span.begin` 向 `common` 查询行列。解析器无需计算函数限定名称或拼接消息。

## 3. AST 数据模型

### 公共类型与节点编号

`SyntaxNode` 按顺序包含 `SyntaxKind kind` 和 `Span span`。每个具体节点均以 `SyntaxNode header` 为首字段。`SyntaxNodeSlice` 按 `common` 的只读序列契约定义，元素类型为 `const SyntaxNode *`，操作前缀为 `ae_syntax_node_slice`。

`SyntaxKind` 由类别标志和唯一 ID 按位或组成。`SYNTAX_KIND_ID_MASK` 为 `0x00FFFFFFu`，`SYNTAX_KIND_CATEGORY_MASK` 为 `0x3F000000u`。`SYNTAX_CATEGORY_` 后依次接 `PROGRAM`、`DECL`、`EXPR`、`STMT`、`TYPE`、`AUX`，分别占第 24–29 位。第 30、31 位为零。类别标志本身不能用作节点种类。

下表省略类型名前缀 `Syntax`。节点枚举名由 `SYNTAX_KIND_` 和大写下划线形式的节点名组成，例如 `SYNTAX_KIND_STATIC_REQUIRE` 的值为 `SYNTAX_CATEGORY_AUX | 41u`。同一行内按列出顺序分配连续 ID。

| ID | 类别 | 节点 |
| --- | --- | --- |
| 1 | PROGRAM | Program |
| 2–7 | DECL | StructDecl、UnionDecl、VariantDecl、EnumDecl、LetDecl、FuncDecl |
| 8–13 | STMT | BlockStmt、LetStmt、SetStmt、IfStmt、WhileStmt、DeferStmt |
| 14–17 | STMT | BreakStmt、ContinueStmt、ReturnStmt、ExprStmt |
| 18–23 | EXPR | UnaryExpr、BinaryExpr、IsExpr、AsExpr、DotExpr、CallExpr |
| 24–29 | EXPR | IndexExpr、ParenthesizedExpr、BuiltinExpr、IntegerLiteralExpr、FloatLiteralExpr、RuneLiteralExpr |
| 30–31 | EXPR | StringLiteralExpr、CompositeLiteralExpr |
| 32–34 | TYPE | ReferenceType、FuncType（ID 33 保留未使用） |
| 35–40 | AUX | Identifier、NameSegment、Annotation、GenericParameter、Associated、CallParameter |
| 41–46 | AUX | StaticRequire、CapabilityRequire、Field、VariantCase、EnumMember、NamedElement |
| 47 | EXPR、TYPE | Named |
| 48 | EXPR | ByteLiteralExpr |
| 49 | STMT | MatchStmt |
| 50–51 | AUX | MatchArm、MatchCase |
| 52 | EXPR | MethodCallExpr |
| 53 | EXPR | VarExpr |

`ae_syntax_kind_is_decl`、`ae_syntax_kind_is_expr`、`ae_syntax_kind_is_stmt`、`ae_syntax_kind_is_type` 和 `ae_syntax_kind_is_aux` 接受 `SyntaxKind`，返回对应类别位是否置位的 `bool` 值。向下转型前须核对完整种类。`Named` 是唯一同时属于两个类别的节点。`Annotation` 仅属 `AUX`，`BuiltinExpr` 仅属 `EXPR`。

### 结构不变量

每份成功结果为单根无环树。除根外每个节点恰有一个结构父节点。`a + a` 中的两个名称及各自的名称段、标识符均独立。不得折叠、重排、去重或补入隐式节点。

`SyntaxNodeSlice` 按书写顺序存放节点首字段指针。空序列为 `{NULL, 0}`，非空序列的数组与元素均非空。全部字段显式初始化。可选子节点缺省时为 `NULL`，必需子节点不得为空。

### 节点字段

以下 C17 声明给出完整字段及其顺序。注释标明通用节点指针的允许种类、序列的元素类型及可空指针。`TypeOrExpr` 直接保存类型或表达式节点，消歧规则见第 4 节。`SyntaxKind`、`SyntaxOperator` 和 `SyntaxReferenceModifier` 的枚举值由本章规定，`AE_SLICE_DECLARE` 遵循 `common` 的只读序列契约。

#### 节点头与根节点

```c
typedef struct SyntaxNode {
    SyntaxKind kind;
    Span span;
} SyntaxNode;

AE_SLICE_DECLARE(SyntaxNodeSlice, ae_syntax_node_slice, const SyntaxNode *);

typedef struct SyntaxComment {
    Span span;         /* 原始注释字节区间 [begin, end)（含 // 或 ///，不含 CR/LF） */
    uint32_t line;     /* 1-based 行号 */
    bool is_doc;       /* true 当且仅当以 "///" 开头 */
    bool is_inline;    /* true 当且仅当同行之前已有代码记号 */
    bool blank_before; /* true 当且仅当与上一非空行之间存在至少一个空行 */
} SyntaxComment;

AE_SLICE_DECLARE(SyntaxCommentSlice, ae_syntax_comment_slice, SyntaxComment);

typedef struct SyntaxProgram {
    SyntaxNode header;
    SyntaxNodeSlice declarations; // DECL
    SyntaxCommentSlice comments;  // collect_comments == true 时填充，否则为空
} SyntaxProgram;
```

#### 名称、关联前缀与注解

```c
typedef struct SyntaxIdentifier {
    SyntaxNode header;
    StringView value;
} SyntaxIdentifier;

typedef struct SyntaxNameSegment {
    SyntaxNode header;
    const SyntaxIdentifier *identifier;
    SyntaxNodeSlice generic_arguments; // TypeOrExpr
} SyntaxNameSegment;

typedef struct SyntaxNamed {
    SyntaxNode header;
    SyntaxNodeSlice segments; // SyntaxNameSegment，至少一项
} SyntaxNamed;

typedef struct SyntaxAssociated {
    SyntaxNode header;
    const SyntaxIdentifier *type_name;
    SyntaxNodeSlice generic_names; // SyntaxIdentifier
} SyntaxAssociated;

typedef struct SyntaxAnnotation {
    SyntaxNode header;
    const SyntaxIdentifier *name;
    SyntaxNodeSlice arguments; // TypeOrExpr
    bool has_argument_list;
} SyntaxAnnotation;
```

#### 形参、返回说明与约束

```c
typedef struct SyntaxGenericParameter {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    const SyntaxNode *type; // TYPE，可空
} SyntaxGenericParameter;

typedef struct SyntaxCallParameter {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    const SyntaxNode *type; // TYPE
} SyntaxCallParameter;

typedef enum SyntaxReturnKind {
    SYNTAX_RETURN_NONE = 0,
    SYNTAX_RETURN_TYPE = 1,
    SYNTAX_RETURN_NEVER = 2,
} SyntaxReturnKind;

typedef struct SyntaxStaticRequire {
    SyntaxNode header;
    const SyntaxNode *condition; // EXPR
} SyntaxStaticRequire;

typedef struct SyntaxCapabilityRequire {
    SyntaxNode header;
    const SyntaxIdentifier *type_name;
    const SyntaxIdentifier *function_name;
    SyntaxNodeSlice parameter_types; // TYPE
    const SyntaxIdentifier *calling_convention; // 可空
    SyntaxReturnKind return_kind;
    const SyntaxNode *return_type; // TYPE，仅 SYNTAX_RETURN_TYPE 时非空
} SyntaxCapabilityRequire;
```

#### 类型成员与类型声明

```c
typedef struct SyntaxField {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    const SyntaxNode *type; // TYPE
} SyntaxField;

typedef struct SyntaxVariantCase {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    const SyntaxNode *payload_type; // TYPE，可空
} SyntaxVariantCase;

typedef struct SyntaxEnumMember {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    const SyntaxNode *value; // EXPR，可空
} SyntaxEnumMember;

typedef struct SyntaxStructDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    SyntaxNodeSlice generic_parameters; // SyntaxGenericParameter
    SyntaxNodeSlice require_clauses; // SyntaxStaticRequire
    SyntaxNodeSlice fields; // SyntaxField
    bool has_body;
} SyntaxStructDecl;

typedef struct SyntaxUnionDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    SyntaxNodeSlice generic_parameters; // SyntaxGenericParameter
    SyntaxNodeSlice require_clauses; // SyntaxStaticRequire
    SyntaxNodeSlice fields; // SyntaxField
    bool has_body;
} SyntaxUnionDecl;

typedef struct SyntaxVariantDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    SyntaxNodeSlice generic_parameters; // SyntaxGenericParameter
    const SyntaxNode *tag_type; // TYPE
    SyntaxNodeSlice require_clauses; // SyntaxStaticRequire
    SyntaxNodeSlice cases; // SyntaxVariantCase
    bool has_body;
} SyntaxVariantDecl;

typedef struct SyntaxEnumDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxIdentifier *name;
    const SyntaxNode *underlying_type; // TYPE
    SyntaxNodeSlice members; // SyntaxEnumMember
    bool has_body;
} SyntaxEnumDecl;
```

#### 顶层绑定与函数声明

```c
typedef struct SyntaxLetDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxAssociated *associated; // 可空
    const SyntaxIdentifier *name;
    const SyntaxNode *type; // TYPE
    const SyntaxNode *initializer; // EXPR，可空
} SyntaxLetDecl;

struct SyntaxBlockStmt;

typedef struct SyntaxFuncDecl {
    SyntaxNode header;
    SyntaxNodeSlice annotations; // SyntaxAnnotation
    const SyntaxAssociated *associated; // 可空
    const SyntaxIdentifier *name;
    SyntaxNodeSlice generic_parameters; // SyntaxGenericParameter
    SyntaxNodeSlice parameters; // SyntaxCallParameter
    const SyntaxIdentifier *calling_convention; // 可空
    SyntaxReturnKind return_kind;
    const SyntaxNode *return_type; // TYPE，仅 SYNTAX_RETURN_TYPE 时非空
    SyntaxNodeSlice require_clauses; // SyntaxStaticRequire 或 SyntaxCapabilityRequire，按书写顺序
    const struct SyntaxBlockStmt *body; // 可空
} SyntaxFuncDecl;
```

#### 语句

```c
typedef struct SyntaxBlockStmt {
    SyntaxNode header;
    SyntaxNodeSlice statements; // STMT
} SyntaxBlockStmt;

typedef struct SyntaxLetStmt {
    SyntaxNode header;
    const SyntaxIdentifier *name;
    const SyntaxNode *type; // TYPE，可空
    const SyntaxNode *initializer; // EXPR
} SyntaxLetStmt;

typedef struct SyntaxSetStmt {
    SyntaxNode header;
    const SyntaxNode *lhs; // EXPR
    const SyntaxNode *rhs; // EXPR
} SyntaxSetStmt;

typedef struct SyntaxIfStmt {
    SyntaxNode header;
    const SyntaxNode *condition; // EXPR
    const SyntaxBlockStmt *then_branch;
    const SyntaxNode *else_branch; // SyntaxBlockStmt 或 SyntaxIfStmt，可空
} SyntaxIfStmt;

typedef struct SyntaxWhileStmt {
    SyntaxNode header;
    const SyntaxNode *condition; // EXPR
    const SyntaxBlockStmt *body;
} SyntaxWhileStmt;

typedef struct SyntaxMatchCase {
    SyntaxNode header;
    const SyntaxIdentifier *case_name;
    const SyntaxIdentifier *binding_name; // 可空
} SyntaxMatchCase;

typedef struct SyntaxMatchArm {
    SyntaxNode header;
    SyntaxNodeSlice cases; // SyntaxMatchCase，至少一项
    const SyntaxBlockStmt *body;
} SyntaxMatchArm;

typedef struct SyntaxMatchStmt {
    SyntaxNode header;
    const SyntaxNode *expression; // EXPR
    SyntaxNodeSlice arms; // SyntaxMatchArm，至少一项
    const SyntaxBlockStmt *else_branch; // 可空
} SyntaxMatchStmt;

typedef struct SyntaxDeferStmt {
    SyntaxNode header;
    const SyntaxNode *statement; // STMT
} SyntaxDeferStmt;

typedef struct SyntaxBreakStmt {
    SyntaxNode header;
} SyntaxBreakStmt;

typedef struct SyntaxContinueStmt {
    SyntaxNode header;
} SyntaxContinueStmt;

typedef struct SyntaxReturnStmt {
    SyntaxNode header;
    const SyntaxNode *value; // EXPR，可空
} SyntaxReturnStmt;

typedef struct SyntaxExprStmt {
    SyntaxNode header;
    const SyntaxNode *expression; // EXPR
} SyntaxExprStmt;
```

#### 类型

```c
typedef struct SyntaxReferenceType {
    SyntaxNode header;
    SyntaxReferenceModifier modifier;
    const SyntaxNode *referenced_type; // TYPE
} SyntaxReferenceType;

typedef struct SyntaxFuncType {
    SyntaxNode header;
    SyntaxNodeSlice parameter_types; // TYPE
    const SyntaxIdentifier *calling_convention; // 可空
    SyntaxReturnKind return_kind;
    const SyntaxNode *return_type; // TYPE，仅 SYNTAX_RETURN_TYPE 时非空
} SyntaxFuncType;
```

#### 内建、运算、访问与分组表达式

```c
typedef struct SyntaxVarExpr {
    SyntaxNode header;
    Span var_span;
    const SyntaxNode *initializer; // EXPR
} SyntaxVarExpr;

typedef struct SyntaxBuiltinExpr {
    SyntaxNode header;
    const SyntaxIdentifier *name;
    SyntaxNodeSlice arguments; // TypeOrExpr
} SyntaxBuiltinExpr;

typedef struct SyntaxUnaryExpr {
    SyntaxNode header;
    SyntaxOperator op;
    const SyntaxNode *operand; // EXPR
} SyntaxUnaryExpr;

typedef struct SyntaxBinaryExpr {
    SyntaxNode header;
    const SyntaxNode *left; // EXPR
    SyntaxOperator op;
    Span op_span;
    const SyntaxNode *right; // EXPR
} SyntaxBinaryExpr;

typedef struct SyntaxIsExpr {
    SyntaxNode header;
    const SyntaxNode *expression; // EXPR
    Span op_span;
    const SyntaxIdentifier *case_name;
} SyntaxIsExpr;

typedef struct SyntaxAsExpr {
    SyntaxNode header;
    const SyntaxNode *expression; // EXPR
    Span op_span;
    const SyntaxIdentifier *case_name;
} SyntaxAsExpr;

typedef struct SyntaxDotExpr {
    SyntaxNode header;
    const SyntaxNode *expression; // EXPR
    const SyntaxIdentifier *member;
} SyntaxDotExpr;

typedef struct SyntaxCallExpr {
    SyntaxNode header;
    const SyntaxNode *callee; // EXPR
    Span op_span;
    SyntaxNodeSlice arguments; // EXPR
} SyntaxCallExpr;

typedef struct SyntaxMethodCallExpr {
    SyntaxNode header;
    const SyntaxNode *receiver; // EXPR
    Span arrow_span;
    const SyntaxNameSegment *method;
    Span op_span;
    SyntaxNodeSlice arguments; // EXPR
} SyntaxMethodCallExpr;

typedef struct SyntaxIndexExpr {
    SyntaxNode header;
    const SyntaxNode *expression; // EXPR
    Span op_span;
    const SyntaxNode *index; // EXPR
} SyntaxIndexExpr;

typedef struct SyntaxParenthesizedExpr {
    SyntaxNode header;
    const SyntaxNode *expression; // EXPR
} SyntaxParenthesizedExpr;
```

#### 字面量与具名元素

```c
typedef struct SyntaxIntegerLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxIntegerLiteralExpr;

typedef struct SyntaxFloatLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxFloatLiteralExpr;

typedef struct SyntaxByteLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxByteLiteralExpr;

typedef struct SyntaxRuneLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxRuneLiteralExpr;

typedef struct SyntaxStringLiteralExpr {
    SyntaxNode header;
    StringView raw_value;
} SyntaxStringLiteralExpr;

typedef struct SyntaxNamedElement {
    SyntaxNode header;
    const SyntaxIdentifier *name;
    const SyntaxNode *value; // EXPR
} SyntaxNamedElement;

typedef struct SyntaxCompositeLiteralExpr {
    SyntaxNode header;
    const SyntaxNode *type; // SyntaxNamed
    SyntaxNodeSlice elements; // 全为 SyntaxNamedElement 或全为 EXPR
} SyntaxCompositeLiteralExpr;
```

### 运算符与引用权限

`SyntaxOperator` 使用前缀 `SYNTAX_OPERATOR_`，`SyntaxReferenceModifier` 使用前缀 `SYNTAX_REFERENCE_MODIFIER_`。各行从左到右连续编号，编号不表示优先级。

| 枚举 | 编号 | 名称后缀 |
| --- | --- | --- |
| 一元运算 | 0–3 | NEGATIVE、LOGICAL_NOT、BITWISE_NOT、DEREFERENCE |
| 二元运算 | 4–8 | ADD、SUBTRACT、MULTIPLY、DIVIDE、REMAINDER |
| 二元运算 | 9–13 | BITWISE_AND、BITWISE_OR、BITWISE_XOR、SHIFT_LEFT、SHIFT_RIGHT |
| 二元运算 | 14–19 | EQUAL、NOT_EQUAL、LESS、GREATER、LESS_EQUAL、GREATER_EQUAL |
| 二元运算 | 20–21 | LOGICAL_AND、LOGICAL_OR |
| 引用权限 | 0–3 | READWRITE、READONLY、WRITEONLY、NOACCESS |

### 返回标注

`FuncDecl`、`FuncType` 和 `CapabilityRequire` 各自直接保存 `return_kind` 与 `return_type` 两个字段，不引入独立包装类型或节点编号。三个位置按相同规则解析 `[ ":" ( Type | "never" ) ]`。

| 返回标注 | `return_kind` | `return_type` |
| --- | --- | --- |
| 省略 | `SYNTAX_RETURN_NONE` | `NULL` |
| `: T` | `SYNTAX_RETURN_TYPE` | 类型节点 |
| `: never` | `SYNTAX_RETURN_NEVER` | `NULL` |

`never` 不生成名称或类型节点。嵌套签名分别记录返回标注。例如 `func f(): &func(): never;` 的外层返回类型为 `FuncType`，仅内层使用 `SYNTAX_RETURN_NEVER`。

## 4. 解析决策与节点映射

按记号递归下降。列表和左结合运算采用循环。遇到公共前缀时只根据后继记号消歧，不查询符号表，不因试探分支而提前发布诊断。

### 名称、注解与实参

`Named.segments` 至少含一个 `NameSegment`。每段保存标识符和独立的 `generic_arguments`。`::` 连接名称段，`.` 构造 `DotExpr`。`$[` 为单个多字符标点记号，孤立 `$` 报词法错 `3`；显式 `$[…]` 至少含一项。

注解位置生成 `Annotation`，表达式位置生成 `BuiltinExpr`。两者共享 `@` 相邻性检查和 `AtArguments` 解析逻辑。`name` 必需，`arguments` 为 `TypeOrExpr` 序列。注解 `@a` 和 `@a()` 的序列均为空，`has_argument_list` 分别为假和真。内建表达式必须有实参括号，不保存 `has_argument_list`。`@f(x)(y)` 的外层为普通 `CallExpr`。未知算子、参数数量及参数含义交给语义阶段。

泛型实参和 `AtArguments` 共用以下分派。普通函数调用实参仅接受 `Expr`。

| 实参开头 | 解析动作 |
| --- | --- |
| `& func` | 读取 `FuncType` |
| 其他 `&` / `&&` | 读取 `ReferenceType`（`&&` 原位拆分为连续单字节 `&`） |
| 其他表达式起点 | 解析完整 `Expr`。独立路径保留为 `Named` |

例如 `@f(Array$[T, 4u]{}[0] == x)` 的实参根是比较表达式。若仅解析到 `}` 或 `]` 就返回，会错误地把后续运算符当作列表分隔符。

### 声明与约束

`Program.declarations` 仅含六种声明。各声明均有名称与注解序列。类型声明以 `has_body` 区分分号与空定义体。两者成员序列都可以为空。

| 声明 | 子节点与可选项 |
| --- | --- |
| `StructDecl`、`UnionDecl` | 泛型形参、静态约束、`fields`。每个 `Field` 有名称和类型 |
| `VariantDecl` | 泛型形参、`: Type`、静态约束、`cases`。`VariantCase.payload_type` 可省略 |
| `EnumDecl` | 必需的 `underlying_type` 和 `members`。不接受泛型形参或约束。`EnumMember.value` 在句法上可省略，语义阶段要求显式初值 |
| `LetDecl` | 可选 `associated`、必需类型、可选 `initializer` |
| `FuncDecl` | 可选 `associated`、泛型形参、调用形参、签名、约束、可选 `body`。分号对应空指针，`{}` 对应空块节点 |

字段、分支、枚举成员、泛型形参和调用形参均保留注解。`GenericParameter.type` 可省略，`CallParameter.type` 必需。

`func A$[T]::f$[U]()` 与 `func f$[T]()` 有共同前缀。首个名字后直接出现 `::`，或其标识符列表闭合后出现 `::`，才按 `Associated` 读取所属类型及 `generic_names`。列表中出现注解或类型标注即可排除关联前缀。函数自身的泛型形参单独保存。关联绑定也可带所属类型形参名列表。

`struct`、`union`、`variant` 仅接受静态约束，`enum` 不接受约束。函数将两类约束按书写顺序保存在同一序列中。`require` 后见 `(` 读取静态条件，保留内部表达式，必需的这一层括号不生成分组节点。能力约束读取 `type_name::function_name`、参数类型序列、可选调用约定和返回说明。`RequireClause` 只表示产生式选择，直接生成 `StaticRequire` 或 `CapabilityRequire`，不创建包装节点。声明是否具有所需的泛型形参、条件是否成立及能力是否满足由语义阶段判定。

### 类型与表达式

`Type` 仅允许 `Named`、`ReferenceType` 和 `FuncType`。引用省略权限时为 `READWRITE`，其余按 `readonly`、`writeonly`、`noaccess` 记录。`&func()` 直接生成函数引用类型，`& &func()` 与 `&&func()` 均有外层读写数据引用。类型与 `TypeOrExpr` 起点处的连续 `&&` 由解析器原位拆分为两个 1 字节 `&`（分别计入递归深度与 `Span`），因此 `&&T`、`&&readonly T`、`&&func()` 与带空格写法生成完全一致的 AST。函数引用与能力约束的形参列表只存类型。三种签名的调用约定均为可选标识符。

表达式层次以[语言规范的优先级表](../spec/spec.md#优先级与结合性)为准。`is` 与 `as` 使用独立节点。

| 构造 | 建树规则 |
| --- | --- |
| `-42`、`!-x` | 前缀右结合，负号与字面量分开。仅允许 `-`、`!`、`~`、`*` 四种一元前缀 |
| `f(x).a[i]`、`a->m$[T](x)` | 后缀从左到右包裹前一节点，依次生成 `CallExpr`、`DotExpr`、`IndexExpr`、`MethodCallExpr` |
| `*p is ::A`、`x as ::A is ::B` | 左操作数从一元层起，目标为 `::` 后跟单个 `Identifier`（`case_name`），同层左嵌套。提取后继续访问须写 `(x as ::A).m` |
| `a-b-c`、`a < b < c` | 普通二元层左结合，比较层至多一次。显式分组产生独立的 `ParenthesizedExpr` |
| `var a + b`、`var 0` | `VarExpr` 位于表达式最低优先级（右结合前缀），`var a + b` 构造 `VarExpr(ADD(a, b))`；合法位置由语义阶段收紧至 `let` 直接初值 |
| `T{x=1}`、`Array$[T, 2u]{a,b,}` | `CompositeLiteralExpr.type` 为 `Named`。首项以 `identifier =` 开始则全为 `NamedElement`，否则全为表达式。`==` 不引出具名元素 |

仅字段、分支、枚举成员和复合字面量元素允许尾逗号。语法允许空复合字面量，完整性由语义阶段检查。

### 语句

`BlockStmt.statements` 按顺序保留全部语句，包括不可达语句。局部 `LetStmt` 必须有名称与初值，`type` 可省略（此时为 `NULL`），不接受注解及关联前缀；顶层 `LetDecl` 仍强制显式 `: Type`；两者的 `= var expr` 统一在初值位置表示为 `VarExpr`。`SetStmt` 的两侧均按表达式读取，不判断左侧能否写入。

`if`、`while` 与 `match` 的必需条件/主体括号不建分组节点，`if ((x))` 仍保留内层分组。主体须为块。`if` 的 `else_branch` 可缺省、为块或嵌套 `IfStmt`。`match` 须含至少一个 `MatchArm`（每臂至少一个 `MatchCase`，支持可选 `as identifier` 绑定，多分支用 `,` 分隔且禁尾逗号）及可选 `else` 块。`defer` 接受任意完整语句。`break`、`continue` 无子节点，`return` 的值可省略。

`trap(@location("bad"));` 构造 `ExprStmt → CallExpr`，被调用者为 `Named(trap)`，实参为 `BuiltinExpr`。终止行为和返回完备性由语义阶段处理。

## 5. 诊断契约

失败诊断的 `stage` 为 `DIAGNOSTIC_STAGE_PARSE`，`severity` 为 `DIAGNOSTIC_SEVERITY_ERROR`，`source` 与输入指针相同。`SyntaxDiagnosticCode` 使用前缀 `SYNTAX_ERROR_`，写入 `Diagnostic.code`。零值无效，已分配编号不得复用。

| 编号 | 常量后缀 | 触发条件 |
| --- | --- | --- |
| 1 | `INVALID_UTF8` | 输入含非法 UTF-8，取首个最大无效子部分 |
| 2 | `EMBEDDED_NUL` | 原始零字节，取该字节 |
| 3 | `INVALID_CHARACTER` | 合法标量在此处无法构成任何记号，取完整字符 |
| 4 | `INVALID_AT_ADJACENCY` | `@` 与后续标识符被空白或注释隔开，取整个间隔 |
| 100 | `INVALID_NUMBER` | 重复指数或其他未被 101～108 分类的非法数字 |
| 101 | `INVALID_NUMERIC_PREFIX` | `0B`、`0O` 或 `0X` 等非法进制前缀 |
| 102 | `MISSING_DIGITS` | 合法进制前缀后缺少数字且未出现错误进制字符 |
| 103 | `INVALID_DIGIT` | 基数不允许的数字，或非十进制主体中的非法字母 |
| 104 | `LEADING_ZERO` | 十进制整数部分有多余前导零 |
| 105 | `INVALID_DIGIT_SEPARATOR` | 连续、悬空或位置非法的数字下划线 |
| 106 | `INVALID_EXPONENT` | 指数缺数字、符号位置非法或使用大写 `E` 作十进制指数 |
| 107 | `INVALID_NUMERIC_SUFFIX` | 后缀以 `i`/`u`/`f` 起始但不合法或与主体不匹配 |
| 108 | `INVALID_NUMERIC_ADJACENCY` | 完整数字或合法后缀后紧邻其余标识符字符 |
| 200 | `UNTERMINATED_RUNE` | 单引号至行末或 EOF 未闭合 |
| 201 | `EMPTY_RUNE` | 闭合字符字面量内容为空 |
| 202 | `MULTIPLE_RUNE_VALUES` | 闭合字符字面量含两个及以上值 |
| 203 | `UNTERMINATED_STRING` | 双引号至行末或 EOF 未闭合 |
| 204 | `INVALID_ESCAPE` | 未知或不支持的简单转义（含已移除的 `\a`、`\b`、`\f`、`\v`） |
| 205 | `INVALID_HEX_ESCAPE` | `\x` 转义缺位、含非法数字或超出 `7F` |
| 206 | `INVALID_UNICODE_ESCAPE` | `\u` 转义缺花括号、非十六进制或位数不在 1～6 |
| 207 | `INVALID_UNICODE_SCALAR` | Unicode 值落入代理区或大于 `10FFFF` |
| 208 | `UNTERMINATED_BYTE` | 字节字面量 `b'` 至行末或 EOF 未闭合 |
| 209 | `EMPTY_BYTE` | 闭合字节字面量内容为空（`b''`） |
| 210 | `MULTIPLE_BYTE_VALUES` | 闭合字节字面量含两个及以上值 |
| 211 | `NON_ASCII_BYTE` | 字节字面量中出现非 ASCII 字符 |
| 300 | `UNEXPECTED_TOKEN` | 存在多个合法分支但当前记号均不匹配，且无更具体规则 |
| 301 | `UNEXPECTED_EOF` | 同上，输入已到达 EOF |
| 302 | `EXPECTED_IDENTIFIER` | 必需名称位置缺少标识符 |
| 303 | `EXPECTED_SEMICOLON` | 缺 `;` |
| 304 | `EXPECTED_COLON` | 缺 `:` |
| 305 | `EXPECTED_COMMA` | 列表元素之间缺 `,` |
| 306 | `EXPECTED_EQUAL` | 缺 `=` |
| 307 | `EXPECTED_LEFT_PAREN` | 缺 `(` |
| 308 | `EXPECTED_RIGHT_PAREN` | 缺 `)` |
| 309 | （保留未使用） | 历史 `EXPECTED_LEFT_BRACKET` 编号，`$[` 合并为单记号后不再触发 |
| 310 | `EXPECTED_RIGHT_BRACKET` | 缺 `]` |
| 311 | `EXPECTED_LEFT_BRACE` | 缺 `{` |
| 312 | `EXPECTED_RIGHT_BRACE` | 缺 `}` |
| 313 | `EXPECTED_DOUBLE_COLON` | 缺 `::` |
| 400 | `EXPECTED_DECLARATION` | 顶层缺声明或注解后缺声明 |
| 401 | `EXPECTED_GENERIC_PARAMETER` | 泛型形参列表缺形参 |
| 402 | `EXPECTED_GENERIC_ARGUMENT` | 名称泛型实参列表缺实参 |
| 500 | `EXPECTED_TYPE` | 类型位置无合法类型起点 |
| 501 | `EXPECTED_TYPE_OR_EXPR` | 注解或内建表达式的实参位置缺 `TypeOrExpr` |
| 600 | `EXPECTED_EXPRESSION` | 表达式位置缺表达式 |
| 601 | `CHAINED_COMPARISON` | 同一比较层出现第二个比较符 |
| 602 | `MIXED_COMPOSITE_ELEMENTS` | 同一复合字面量混用具名与位置元素 |
| 603 | `TRAILING_COMMA` | 不允许尾逗号的列表以逗号闭合 |
| 700 | `EXPECTED_STATEMENT` | 语句位置无合法语句起点 |
| 800 | `NESTING_TOO_DEEP` | 递归语法嵌套超出保护性深度上限 |

### 首个可确定错误

按语法规范的记号消费顺序，取最早使当前合法前缀无法继续的输入位置。存在公共前缀时只要仍可匹配合法分支则不得提前报错；后文词法/编码错误不得覆盖此前已确定的语法错误。

同一位置出现多个候选错误时，依次优先报告非法 UTF-8、原始 NUL、非法字面量或字符、`@` 间隔、禁止的语法组合、缺失标点或标识符、缺失语法类别，最后才使用通用错误 `300` 或 `301`。字面量中先确定的非法转义优先于随后发现的未闭合引号。

- `let x:T=; let y:T=0xZZ;` 在首个分号前报告 `600`。后面的非法数字不参与选择。
- `func f$[T]();` 在读到 `]` 时仍可构成普通泛型函数。不能因试探关联前缀缺少 `::` 而报告 `313`。
- `let x:T=@f;` 中表达式已选定内建形式，分号前报告 `307`。只有注解位置允许省略括号。

### 字节、数字与字面量定位

- **UTF-8 编码错误（`1`）**：取从首个无法解码字节起，仍可能补全为合法 UTF-8 标量的最长已有非空前缀（首字节本身非法时仅取 1 字节），不得吞入下一独立字符：

| 合法首字节（十六进制） | 第二字节 | 后续字节 |
| --- | --- | --- |
| `00`–`7F` | 无 | 无（`00` 单独报 `2`） |
| `C2`–`DF` | `80`–`BF` | 无 |
| `E0` / `ED` | `A0`–`BF` / `80`–`9F` | 1 个 `80`–`BF` |
| `E1`–`EC`、`EE`–`EF` | `80`–`BF` | 1 个 `80`–`BF` |
| `F0` / `F4` | `90`–`BF` / `80`–`8F` | 2 个 `80`–`BF` |
| `F1`–`F3` | `80`–`BF` | 2 个 `80`–`BF` |

- 编号 `2` 覆盖单个 NUL，`3` 覆盖完整非法字符，`4` 仅覆盖 `@` 末尾至后续标识符起点之间的空白与注释（缺少名称本身用 `302`）。
- **非法数字（`100`～`108`）**：覆盖从首位十进制数字起的整个非法拼写（含紧邻 ASCII 字母、`_` 与数字；仅十进制整数后且紧跟十进制数字的 `.` 及十进制指数后紧邻的单个 `+`/`-` 并入）。分类顺序：大写进制前缀 → `101`；合法前缀后直接结束 → `102`；越界进制数字或非法主体字符 → `103`；前导零 → `104`；非法下划线 → `105`；十进制 `e` 缺指数或使用 `E` → `106`；重复指数 → `100`；不支持的位宽或不匹配的 `i`/`u`/`f` 后缀 → `107`（注意：十六进制中 `f` 属于十六进制数字，`0x1_f32` 为合法十六进制整数而非浮点后缀）；完整合法后缀后紧邻标识符字符 → `108`；其余紧邻标识符 → `108`；其余未分类 → `100`。
- **字节、字符与字符串（`200`～`211`）**：未闭合（`200`/`203`/`208`）从起始引号（`b'` 从 `b`）覆盖至 CR/LF 之前或 EOF；空/多值字符或字节（`201`/`202`/`209`/`210`）覆盖整个闭合字面量；字节字面量中出现非 ASCII 标量（`211`）覆盖该完整 UTF-8 字符；非法转义从 `\` 起算（简单转义至下一字符，`\x` 至多取随后两位遇首个非法位即止，`\u` 缺 `{` 取至首个不符字符，有 `{` 取至首个 `}`，字节字面量遇 `\u` 报 `204`，缺字符均截至结束引号/换行/EOF 之前）。格式不合法用 `206`，格式合法值非法用 `207`。

### 语法错误与位置

| 编号类别 | 选择与定位 |
| --- | --- |
| `601` | 同一比较层的第二个比较运算符，覆盖完整运算符 |
| `602` | 复合字面量中首个与已有形式不同的元素，定位其首记号 |
| `603` | 不允许尾逗号的列表在 `,` 后直接闭合，覆盖该 `,` |
| `302`～`313` | 已进入结构缺少必需名称或标点，定位下一有效记号起点的零宽区间（EOF 时为 `[length, length)`） |
| `400`～`402`、`500`～`501`、`600`、`700` | 对应位置缺起始成分，定位下一记号起点或 EOF 的零宽区间 |
| `300` | 多分支均不匹配，覆盖完整意外记号 |
| `301` | 上述情形发生于 EOF，取 `[length, length)` |
| `800` | 递归语法嵌套触发保护性深度上限，覆盖触发超限的当前记号 |

### 确定性与资源边界

- 相同源码字节产生相同的状态、诊断编号与范围、节点种类、父子关系、序列顺序和拼写。比较时忽略分配地址，分别核对各结果引用的输入身份。路径不影响逻辑树。
- 不额外限制标识符、数字或字符串长度、参数/声明数量或块内并列语句数量。
- **递归嵌套保护**　为避免宿主线程栈溢出，递归语法结构须有深度保护，上限不低于 **1024** 层。按语法嵌套计数，同一表达式经过多个优先级层不重复计数。并列元素和循环处理的左结合链不累计深度。超限时返回 `SYNTAX_ERROR_NESTING_TOO_DEEP`（`800`）并停止解析。OOM 与尺寸溢出遵循 `common` 的 `abort()` 契约，不得伪装为语法错误。


## 6. 黑盒验收

以下黑盒用例通过公开接口检查。引号内输入按 JSON 字符串解码一次后编码为 UTF-8，不补换行。Markdown 表格中的竖线先去除表格转义。`hex` 直接指定 `Source.content` 字节，标注“原文件”的用例先经 `SourceManager` 登记。

成功用例均检查完整根节点、空诊断、节点不变量和源码范围。错误用例给出十进制编号及字节范围，并检查唯一诊断、输入身份和空根指针。`abort` 用例在独立进程执行。表中节点和运算符省略公共前缀。

### 接口与生命周期（12）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-API-001` | 在独立翻译单元开头连续两次包含模块公开头文件 | C17 编译通过，无须先包含其他头文件 |
| `SYNTAX-API-002` | 将 `ae_syntax_parse` 赋给 `SyntaxParseResult (*)(const Source *, Arena *)` | 无转换、无类型诊断 |
| `SYNTAX-API-003` | `Source` 为 `NULL` | `abort` |
| `SYNTAX-API-004` | 结果 `Arena` 为 `NULL` | `abort` |
| `SYNTAX-API-005` | `Source.content.data` 为 `NULL`，长度 0 | `abort` |
| `SYNTAX-API-006` | `Source.line_starts` 为 `NULL` | `abort` |
| `SYNTAX-API-007` | `Source.line_count` 为 0 | `abort` |
| `SYNTAX-API-008` | 自建符合 `common` 全部不变量的空 `Source` | 成功 · `Program [0,0)`，空声明序列 |
| `SYNTAX-API-009` | 结果 `Arena` 已有可读对象，解析 `struct S;` | 成功 · 原对象的内容和地址不变 |
| `SYNTAX-API-010` | 解析 `let x:T;`，保存结果，再同域解析 `let y:T;` | 两树名称分别为 `x`、`y`，旧树地址和内容保持 |
| `SYNTAX-API-011` | 解析 `let x:;` 后检查输出与原 `Source` | 错误 `500 [6,6)`，`source` 身份和输入字节不变，无部分树 |
| `SYNTAX-API-012` | 在同一已用 `Arena` 中先解析 `return;` 再解析空文件 | 首个结果仍为错误 `400 [0,0)`，第二个成功，根为空 `Program` |

### 源码字节与编码（13）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-SOURCE-001` | `""` | 成功 · `Program [0,0)`，零声明 |
| `SYNTAX-SOURCE-002` | `" \t\r\n"` | 成功 · `Program [0,4)`，零声明 |
| `SYNTAX-SOURCE-003` | `"///中"` | 成功 · `Program [0,6)`，零声明 |
| `SYNTAX-SOURCE-004` | `hex FF 41` | 错误 `1 [0,1)` |
| `SYNTAX-SOURCE-005` | `hex C0 AF` | 错误 `1 [0,1)` |
| `SYNTAX-SOURCE-006` | `hex ED A0 80` | 错误 `1 [0,1)` |
| `SYNTAX-SOURCE-007` | `hex E2 82` | 错误 `1 [0,2)` |
| `SYNTAX-SOURCE-008` | `hex F0 90 80 41` | 错误 `1 [0,3)` |
| `SYNTAX-SOURCE-009` | `hex 2F 2F 00` | 错误 `2 [2,3)` |
| `SYNTAX-SOURCE-010` | `hex 2F 2F FF` | 错误 `1 [2,3)` |
| `SYNTAX-SOURCE-011` | `hex EF BB BF` | 错误 `3 [0,3)` |
| `SYNTAX-SOURCE-012` | `hex 6C 65 74 20 78 3A 54 3D 22 00 22 3B` | 错误 `2 [9,10)` |
| `SYNTAX-SOURCE-013` | 原文件 `hex EF BB BF 6C 65 74 20 78 3A 54 3B`，经 `common` 登记 | 成功 · `Program` 与 `LetDecl` 均为 `[0,8)` |

### 词法边界（24）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-LEX-001` | `"let x:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-002` | `"let\tx:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-003` | `"let\u000bx:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-004` | `"let\fx:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-005` | `"let\rx:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-006` | `"let\nx:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-007` | `"let\r\nx:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-008` | `"let//ok\nx:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-009` | `"let///ok\r\nx:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T` |
| `SYNTAX-LEX-010` | `"let _:T;"` | 成功 · 名称原文为 `_` |
| `SYNTAX-LEX-011` | `"let a0:T;"` | 成功 · 名称原文为 `a0` |
| `SYNTAX-LEX-012` | `"let _0:T;"` | 成功 · 名称原文为 `_0` |
| `SYNTAX-LEX-013` | `"let letx:T;"` | 成功 · 名称原文为 `letx` |
| `SYNTAX-LEX-014` | `"let Let:T;"` | 成功 · 名称原文为 `Let` |
| `SYNTAX-LEX-015` | `"let func9:T;"` | 成功 · 名称原文为 `func9` |
| `SYNTAX-LEX-016` | `"let true:T;"` | 成功 · 名称原文为 `true` |
| `SYNTAX-LEX-017` | `"let false:T;"` | 成功 · 名称原文为 `false` |
| `SYNTAX-LEX-018` | `"let if:T;"` | 错误 `302 [4,4)` |
| `SYNTAX-LEX-019` | `"let 中:T;"` | 错误 `3 [4,7)` |
| `SYNTAX-LEX-020` | `"let x:T\n"` | 错误 `303 [8,8)` |
| `SYNTAX-LEX-021` | `"/*a*/"` | 错误 `400 [0,0)` |
| `SYNTAX-LEX-022` | `"let never:T;"` | 错误 `302 [4,4)` |
| `SYNTAX-LEX-023` | `"let nevermore:T;"` | 成功 · 名称 nevermore |
| `SYNTAX-LEX-024` | `"////doc\nlet x:T;"` | 成功 · 仅有 `LetDecl`，名称 `x`，类型 `T`（`////` 归入文档注释） |

### 数字（31）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-NUMBER-001` | `"let x: T = 0;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-002` | `"let x: T = 123;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-003` | `"let x: T = 0b_1_0;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-004` | `"let x: T = 0o77;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-005` | `"let x: T = 0x_FF_u8;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-006` | `"let x: T = 0x1E3;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-007` | `"let x: T = 123_u32;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-008` | `"let x: T = 42i;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-009` | `"let x: T = 99u;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-010` | `"let x: T = 9999999999999999999999999999999999;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-011` | `"let x: T = 1i8;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-012` | `"let x: T = 1i16;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-013` | `"let x: T = 1i32;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-014` | `"let x: T = 1i64;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-015` | `"let x: T = 1u16;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-016` | `"let x: T = 1u64;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-017` | `"let x: T = 1f32;"` | 成功 · `FloatLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-018` | `"let x: T = 2_f64;"` | 成功 · `FloatLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-019` | `"let x: T = 1.0;"` | 成功 · `FloatLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-020` | `"let x: T = 1.25e-2;"` | 成功 · `FloatLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-021` | `"let x: T = 1e+2;"` | 成功 · `FloatLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-022` | `"let x: T = 1e1_0;"` | 成功 · `FloatLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-023` | `"let x: T = 1.2_3_f32;"` | 成功 · `FloatLiteralExpr`，`raw_value` 全拼写 |
| `SYNTAX-NUMBER-024` | `"let x:T=01;"` | 错误 `104 [8,10)` |
| `SYNTAX-NUMBER-025` | `"let x:T=0x;"` | 错误 `102 [8,10)` |
| `SYNTAX-NUMBER-026` | `"let x:T=0o8;"` | 错误 `103 [8,11)` |
| `SYNTAX-NUMBER-027` | `"let x:T=1E3;"` | 错误 `106 [8,11)` |
| `SYNTAX-NUMBER-028` | `"let x:T=1__2;"` | 错误 `105 [8,12)` |
| `SYNTAX-NUMBER-029` | `"let x:T=1u8z;"` | 错误 `108 [8,12)` |
| `SYNTAX-NUMBER-030` | `"let x:T=0xZZ;"` | 错误 `103 [8,12)` |
| `SYNTAX-NUMBER-031` | `"let x: T = 0x1_f32;"` | 成功 · `IntegerLiteralExpr`，`raw_value` 全拼写 |

### 字符与字符串（26）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-LITERAL-001` | `"let x: T = 'a';"` | 成功 · `RuneLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-002` | `"let x: T = '中';"` | 成功 · `RuneLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-003` | `"let x: T = '😀';"` | 成功 · `RuneLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-004` | `"let x: T = '\\0';"` | 成功 · `RuneLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-005` | `"let x: T = '\\x7F';"` | 成功 · `RuneLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-006` | `"let x: T = '\\u{10FFFF}';"` | 成功 · `RuneLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-007` | `"let x: T = '\\n';"` | 成功 · `RuneLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-008` | `"let x: T = '\\'';"` | 成功 · `RuneLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-009` | `"let x: T = \"\";"` | 成功 · `StringLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-010` | `"let x: T = \"//\";"` | 成功 · `StringLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-011` | `"let x: T = \"a\\tb\";"` | 成功 · `StringLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-012` | `"let x: T = \"中\";"` | 成功 · `StringLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-013` | `"let x: T = \"\\\\\";"` | 成功 · `StringLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-014` | `"let x: T = \"\\u{0}\";"` | 成功 · `StringLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-015` | `"let x: T = \"\\\"\";"` | 成功 · `StringLiteralExpr`，原样含引号 |
| `SYNTAX-LITERAL-016` | `"let x:T='ab';"` | 错误 `202 [8,12)` |
| `SYNTAX-LITERAL-017` | `"let x:T='';"` | 错误 `201 [8,10)` |
| `SYNTAX-LITERAL-018` | `"let x:T='\\xFF';"` | 错误 `205 [9,13)` |
| `SYNTAX-LITERAL-019` | `"let x:T=\"\\u{110000}\";"` | 错误 `207 [9,19)` |
| `SYNTAX-LITERAL-020` | `"let x:T=\"\\u{0000000}\";"` | 错误 `206 [9,20)` |
| `SYNTAX-LITERAL-021` | `"let x:T=\"a\nb\";"` | 错误 `203 [8,10)` |
| `SYNTAX-LITERAL-022` | `"let x:T=\"\\z\";"` | 错误 `204 [9,11)` |
| `SYNTAX-LITERAL-023` | `"let x:T='\\a';"` | 错误 `204 [9,11)` |
| `SYNTAX-LITERAL-024` | `"let x:T=\"\\b\";"` | 错误 `204 [9,11)` |
| `SYNTAX-LITERAL-025` | `"let x:T=\"\\f\";"` | 错误 `204 [9,11)` |
| `SYNTAX-LITERAL-026` | `"let x:T=\"\\v\";"` | 错误 `204 [9,11)` |

### 声明（37）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-DECL-001` | `"struct S;"` | 成功 · `StructDecl` `has_body=false`，`fields=[]` |
| `SYNTAX-DECL-002` | `"struct S {}"` | 成功 · `StructDecl` `has_body=true`，`fields=[]` |
| `SYNTAX-DECL-003` | `"struct S {a:T,}"` | 成功 · `StructDecl` `has_body=true`，`fields=[Field(a,T)]` |
| `SYNTAX-DECL-004` | `"union S;"` | 成功 · `UnionDecl` `has_body=false`，`fields=[]` |
| `SYNTAX-DECL-005` | `"union S {}"` | 成功 · `UnionDecl` `has_body=true`，`fields=[]` |
| `SYNTAX-DECL-006` | `"union S {a:T,}"` | 成功 · `UnionDecl` `has_body=true`，`fields=[Field(a,T)]` |
| `SYNTAX-DECL-007` | `"variant S:u8;"` | 成功 · `VariantDecl` `tag_type=u8`，`has_body=false`，`cases=[]` |
| `SYNTAX-DECL-008` | `"variant S:u8 {}"` | 成功 · `VariantDecl` `tag_type=u8`，`has_body=true`，`cases=[]` |
| `SYNTAX-DECL-009` | `"variant S:u8 {A,B:T,}"` | 成功 · `VariantDecl` `tag_type=u8`，`has_body=true`，`cases=[VariantCase(A,NULL), VariantCase(B,T)]` |
| `SYNTAX-DECL-010` | `"enum S:u8;"` | 成功 · `EnumDecl` `underlying_type=u8`，`has_body=false`，`members=[]` |
| `SYNTAX-DECL-011` | `"enum S:u8 {}"` | 成功 · `EnumDecl` `underlying_type=u8`，`has_body=true`，`members=[]` |
| `SYNTAX-DECL-012` | `"enum S:u8 {A,B=2,}"` | 成功 · `EnumDecl` `underlying_type=u8`，`has_body=true`，`members=[EnumMember(A,NULL), EnumMember(B,2)]` |
| `SYNTAX-DECL-013` | `"let x:T;"` | 成功 · `LetDecl`，`associated` 与 `initializer` 均为 `NULL` |
| `SYNTAX-DECL-014` | `"let A::x:T=0;"` | 成功 · `LetDecl`，`associated=A`，`initializer=0` |
| `SYNTAX-DECL-015` | `"func f();"` | 成功 · `FuncDecl`，`body`、`associated`、`return_type`、`calling_convention` 均为 `NULL`，`return_kind=SYNTAX_RETURN_NONE` |
| `SYNTAX-DECL-016` | `"func f() {}"` | 成功 · `body=BlockStmt`，`statements=[]` |
| `SYNTAX-DECL-017` | `"func A::f();"` | 成功 · `associated.type_name=A`，`generic_names=[]` |
| `SYNTAX-DECL-018` | `"func A$[T]::f$[U]();"` | 成功 · 关联名 `A` 的 `generic_names=[T]`，函数 `generic_parameters=[U]` |
| `SYNTAX-DECL-019` | `"func f(@a x:T,y:U) c:T;"` | 成功 · 两个 `CallParameter`，首项有注解 `a`，调用约定 `c`，返回 `T` |
| `SYNTAX-DECL-020` | `"func f() require T::f() require U::g(T):U;"` | 成功 · 两个 `CapabilityRequire`，前者无参数、调用约定与返回类型，后者参数 `[T]`、无调用约定、返回 `U` |
| `SYNTAX-DECL-021` | `"@a @b(1) struct S$[T,N:usize]{@x v:T}"` | 成功 · 注解顺序 `a`、`b`，泛型形参 `T` 无类型、`N` 为 `usize`，字段 `v` 有注解 `x` |
| `SYNTAX-DECL-022` | `"union U$[T]{x:T} variant V$[T]:u8{@a A:T} enum E:u8{@b X}"` | 成功 · 依次为 `UnionDecl`、`VariantDecl`、`EnumDecl`，后两者首成员各有一个注解 |
| `SYNTAX-DECL-023` | `"let x:Unknown=999999999999999999999999999;"` | 成功 · `LetDecl` 保留未知类型名及完整整数拼写 |
| `SYNTAX-DECL-024` | `"func f() require T::f(i32) cdecl: i32 require U::g() system;"` | 成功 · 两个 `CapabilityRequire`，前者 `calling_convention=cdecl` 且返回 `i32`，后者 `calling_convention=system` 且 `return_kind=SYNTAX_RETURN_NONE` |
| `SYNTAX-DECL-025` | `"func f$[T](x: T): T;"` | 成功 · `associated=NULL`，`name=f`，`generic_parameters=[T]`，`parameters=[CallParameter(x,T)]`，`return_type=T` |
| `SYNTAX-DECL-026` | `"func A $[ T ] :: f $[ U ] ();"` | 成功 · 关联形参名 T，函数形参 U |
| `SYNTAX-DECL-027` | `"func f![T]();"` | 错误 `307 [6,6)` |
| `SYNTAX-DECL-028` | `"variant V { A }"` | 错误 `304 [10,10)` |
| `SYNTAX-DECL-029` | `"variant V$[T]:u8 require (true) {A,B:T,}"` | 成功 · tag_type=u8，静态约束一条，两个分支 |
| `SYNTAX-DECL-030` | `"struct S$[N:usize] require (N>0u) {v:Array$[u8, N]}"` | 成功 · StaticRequire.condition=GREATER(N,0u) |
| `SYNTAX-DECL-031` | `"union U$[T] require (@is_type(T,u8)) {x:T}"` | 成功 · 静态条件为 BuiltinExpr |
| `SYNTAX-DECL-032` | `"func f$[T]() require (true) require T::g() system:never require (false);"` | 成功 · 依次为 StaticRequire、CapabilityRequire、StaticRequire，中间项 `return_kind=SYNTAX_RETURN_NEVER` |
| `SYNTAX-DECL-033` | `"func f() require ();"` | 错误 `600 [18,18)` |
| `SYNTAX-DECL-034` | `"func f():never;"` | 成功 · `return_type=NULL`，`return_kind=SYNTAX_RETURN_NEVER` |
| `SYNTAX-DECL-035` | `"@a @b() func f();"` | 成功 · 两个注解的 has_argument_list 依次为假和真 |
| `SYNTAX-DECL-036` | `"func f() require (a < b < c);"` | 错误 `601 [24,25)` |
| `SYNTAX-DECL-037` | `"func f():never {trap(@location());}"` | 成功 · 返回标记与内建表达式均完整保留 |

### 名称与泛型（20）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-NAME-001` | `"let x: T = x;"` | 成功 · `Named`，1 段 `x` |
| `SYNTAX-NAME-002` | `"let x: T = A::B;"` | 成功 · `Named`，2 段 `A`、`B` |
| `SYNTAX-NAME-003` | `"let x: T = A::B::C;"` | 成功 · `Named`，3 段 `A`、`B`、`C` |
| `SYNTAX-NAME-004` | `"let x: T = A$[T]::B$[U];"` | 成功 · 两段分别有实参 `T`、`U` |
| `SYNTAX-NAME-005` | `"let x: T = A.x;"` | 成功 · `DotExpr(A,x)` |
| `SYNTAX-NAME-006` | `"let x: T = A::x;"` | 成功 · `Named`，2 段 `A`、`x` |
| `SYNTAX-NAME-007` | `"let x: T = @foo;"` | 错误 `307 [15,15)` |
| `SYNTAX-NAME-008` | `"let x: T = @foo();"` | 成功 · `BuiltinExpr`，`arguments` 为空 |
| `SYNTAX-NAME-009` | `"let x: T = @foo(x);"` | 成功 · `BuiltinExpr`，实参 `Named(x)` |
| `SYNTAX-NAME-010` | `"let x: T = @foo(x)(y);"` | 成功 · `CallExpr(BuiltinExpr(foo,[x]),[y])` |
| `SYNTAX-NAME-011` | `"let x: T = @foo(A::B);"` | 成功 · 首参 `Named`，2 段 |
| `SYNTAX-NAME-012` | `"let x: T = @foo(&T);"` | 成功 · 首参 `ReferenceType` |
| `SYNTAX-NAME-013` | `"let x: T = @foo(Array$[T, 4u]);"` | 成功 · 首参 `Named` |
| `SYNTAX-NAME-014` | `"let x: T = @foo(Array$[T, 4u]{});"` | 成功 · 首参 `CompositeLiteralExpr`，类型 `Named` |
| `SYNTAX-NAME-015` | `"let x: T = @foo(&func());"` | 成功 · 首参 `FuncType` |
| `SYNTAX-NAME-016` | `"let x: T = A$[T,1+2,&U];"` | 成功 · 一段，实参依次 `Named`、`BinaryExpr`、`ReferenceType` |
| `SYNTAX-NAME-017` | `"let x: T = @unknown(1,2);"` | 成功 · `BuiltinExpr`，保留未知名称与两个实参 |
| `SYNTAX-NAME-018` | `"let x: T = @foo(Array$[T, 4u]{}[0]);"` | 成功 · 首参 `IndexExpr(CompositeLiteralExpr(Named(Array$[T, 4u]),[]),0)` |
| `SYNTAX-NAME-019` | `"let x: T = @foo(Array$[T, 4u]{} == a);"` | 成功 · 首参 `BinaryExpr EQUAL(CompositeLiteralExpr(Named(Array$[T, 4u]),[]),a)` |
| `SYNTAX-NAME-020` | `"let x:T=A$[U,];"` | 错误 `603 [12,13)` |

### 类型（20）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-TYPE-001` | `"let x:T;"` | 成功 · `Named(T)` |
| `SYNTAX-TYPE-002` | `"let x:A::B;"` | 成功 · `Named(A,B)` |
| `SYNTAX-TYPE-003` | `"let x:&T;"` | 成功 · `ReferenceType READWRITE` |
| `SYNTAX-TYPE-004` | `"let x:&readonly T;"` | 成功 · `ReferenceType READONLY` |
| `SYNTAX-TYPE-005` | `"let x:&writeonly T;"` | 成功 · `ReferenceType WRITEONLY` |
| `SYNTAX-TYPE-006` | `"let x:&noaccess T;"` | 成功 · `ReferenceType NOACCESS` |
| `SYNTAX-TYPE-007` | `"let x:& &T;"` | 成功 · 两层 `ReferenceType` |
| `SYNTAX-TYPE-008` | `"let x:Array$[T, 4u];"` | 成功 · `Named(Array$[T, 4u])` |
| `SYNTAX-TYPE-009` | `"let x:Array$[T, N+1];"` | 成功 · `Named`，第二实参 `ADD(N,1)` |
| `SYNTAX-TYPE-010` | `"let x:Array$[Array$[T, 3u], 2u];"` | 成功 · 嵌套泛型 `Named` |
| `SYNTAX-TYPE-011` | `"let x:[4]T;"` | 错误 `500 [6,6)`（无 `[N]T` 类型语法） |
| `SYNTAX-TYPE-012` | `"let x:&func();"` | 成功 · `FuncType`，空参数、无约定、无返回类型 |
| `SYNTAX-TYPE-013` | `"let x:&func(T,U)c:V;"` | 成功 · `FuncType`，参数 `T`、`U`，约定 `c`，返回 `V` |
| `SYNTAX-TYPE-014` | `"let x:& &func();"` | 成功 · `ReferenceType(FuncType)` |
| `SYNTAX-TYPE-015` | `"let x:&func():&T;"` | 成功 · `FuncType`，返回 `ReferenceType` |
| `SYNTAX-TYPE-016` | `"let x:&readonly Array$[T, 4u];"` | 成功 · `READONLY` 引用的目标为 `Named` |
| `SYNTAX-TYPE-017` | `"let x:&&T;"` | 成功 · 两层 `ReferenceType`，范围 `[6,9)` 与 `[7,9)` |
| `SYNTAX-TYPE-018` | `"let f:&func() cdecl:never;"` | 成功 · FuncType，calling_convention=cdecl，`return_kind=SYNTAX_RETURN_NEVER` |
| `SYNTAX-TYPE-019` | `"func f():&func():never;"` | 成功 · 外层返回 FuncType，内层 `return_kind=SYNTAX_RETURN_NEVER` |
| `SYNTAX-TYPE-020` | `"let x:never;"` | 错误 `500 [6,6)` |
| `SYNTAX-TYPE-021` | `"let x:&&;"` | 错误 `500 [8,8)` |

### 表达式（50）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-EXPR-001` | `"let x: T = +b;"` | 错误 `600 [11,11)`（无一元 `+` 运算符） |
| `SYNTAX-EXPR-002` | `"let x: T = -b;"` | 成功 · `UnaryExpr NEGATIVE(b)` |
| `SYNTAX-EXPR-003` | `"let x: T = !b;"` | 成功 · `UnaryExpr LOGICAL_NOT(b)` |
| `SYNTAX-EXPR-004` | `"let x: T = ~b;"` | 成功 · `UnaryExpr BITWISE_NOT(b)` |
| `SYNTAX-EXPR-005` | `"let x: T = *b;"` | 成功 · `UnaryExpr DEREFERENCE(b)` |
| `SYNTAX-EXPR-006` | `"let x: T = a+b;"` | 成功 · `BinaryExpr ADD(a,b)` |
| `SYNTAX-EXPR-007` | `"let x: T = a-b;"` | 成功 · `BinaryExpr SUBTRACT(a,b)` |
| `SYNTAX-EXPR-008` | `"let x: T = a*b;"` | 成功 · `BinaryExpr MULTIPLY(a,b)` |
| `SYNTAX-EXPR-009` | `"let x: T = a/b;"` | 成功 · `BinaryExpr DIVIDE(a,b)` |
| `SYNTAX-EXPR-010` | `"let x: T = a%b;"` | 成功 · `BinaryExpr REMAINDER(a,b)` |
| `SYNTAX-EXPR-011` | `"let x: T = a&b;"` | 成功 · `BinaryExpr BITWISE_AND(a,b)` |
| `SYNTAX-EXPR-012` | `"let x: T = a\|b;"` | 成功 · `BinaryExpr BITWISE_OR(a,b)` |
| `SYNTAX-EXPR-013` | `"let x: T = a^b;"` | 成功 · `BinaryExpr BITWISE_XOR(a,b)` |
| `SYNTAX-EXPR-014` | `"let x: T = a<<b;"` | 成功 · `BinaryExpr SHIFT_LEFT(a,b)` |
| `SYNTAX-EXPR-015` | `"let x: T = a>>b;"` | 成功 · `BinaryExpr SHIFT_RIGHT(a,b)` |
| `SYNTAX-EXPR-016` | `"let x: T = a==b;"` | 成功 · `BinaryExpr EQUAL(a,b)` |
| `SYNTAX-EXPR-017` | `"let x: T = a!=b;"` | 成功 · `BinaryExpr NOT_EQUAL(a,b)` |
| `SYNTAX-EXPR-018` | `"let x: T = a<b;"` | 成功 · `BinaryExpr LESS(a,b)` |
| `SYNTAX-EXPR-019` | `"let x: T = a>b;"` | 成功 · `BinaryExpr GREATER(a,b)` |
| `SYNTAX-EXPR-020` | `"let x: T = a<=b;"` | 成功 · `BinaryExpr LESS_EQUAL(a,b)` |
| `SYNTAX-EXPR-021` | `"let x: T = a>=b;"` | 成功 · `BinaryExpr GREATER_EQUAL(a,b)` |
| `SYNTAX-EXPR-022` | `"let x: T = a&&b;"` | 成功 · `BinaryExpr LOGICAL_AND(a,b)` |
| `SYNTAX-EXPR-023` | `"let x: T = a\|\|b;"` | 成功 · `BinaryExpr LOGICAL_OR(a,b)` |
| `SYNTAX-EXPR-024` | `"let x: T = -42;"` | 成功 · `NEGATIVE(IntegerLiteralExpr(42))` |
| `SYNTAX-EXPR-025` | `"let x: T = +42;"` | 错误 `600 [11,11)`（无一元 `+` 运算符） |
| `SYNTAX-EXPR-026` | `"let x: T = ((x));"` | 成功 · `ParenthesizedExpr(ParenthesizedExpr(x))` |
| `SYNTAX-EXPR-027` | `"let x: T = a-b-c;"` | 成功 · `SUBTRACT(SUBTRACT(a,b),c)` |
| `SYNTAX-EXPR-028` | `"let x: T = a+b*c;"` | 成功 · `ADD(a,MULTIPLY(b,c))` |
| `SYNTAX-EXPR-029` | `"let x: T = a as ::A is ::B;"` | 成功 · `IsExpr(AsExpr(a, A), B)` |
| `SYNTAX-EXPR-030` | `"let x: T = foo.bar(42)[0];"` | 成功 · `IndexExpr(CallExpr(DotExpr(foo,bar),[42]),0)` |
| `SYNTAX-EXPR-031` | `"let x: T = true;"` | 成功 · `Named(true)` |
| `SYNTAX-EXPR-032` | `"let x: T = false;"` | 成功 · `Named(false)` |
| `SYNTAX-EXPR-033` | `"let x: T = T{};"` | 成功 · `CompositeLiteralExpr`，空序列 |
| `SYNTAX-EXPR-034` | `"let x: T = T{1,2,};"` | 成功 · 两个位置元素 `1`、`2` |
| `SYNTAX-EXPR-035` | `"let x: T = T{x=1,y=2,};"` | 成功 · 两个 `NamedElement`，顺序 `x`、`y` |
| `SYNTAX-EXPR-036` | `"let x: T = Array$[T, 2u]{1,2};"` | 成功 · `CompositeLiteralExpr`，类型 `Named`，两个位置元素 |
| `SYNTAX-EXPR-037` | `"let x: T = a+a;"` | 成功 · 两个独立 `Named`，两个 `Identifier` 的 `Span` 不同 |
| `SYNTAX-EXPR-038` | `"let x: T = f();"` | 成功 · `CallExpr`，空 `arguments` |
| `SYNTAX-EXPR-039` | `"let x: T = !-a;"` | 成功 · `LOGICAL_NOT(NEGATIVE(a))` |
| `SYNTAX-EXPR-040` | `"let x: T = a\|b&c;"` | 成功 · `BITWISE_OR(a,BITWISE_AND(b,c))` |
| `SYNTAX-EXPR-041` | `"let x: T = a<<b+c;"` | 成功 · `SHIFT_LEFT(a,ADD(b,c))` |
| `SYNTAX-EXPR-042` | `"let x: T = a\|\|b&&c;"` | 成功 · `LOGICAL_OR(a,LOGICAL_AND(b,c))` |
| `SYNTAX-EXPR-043` | `"let x: T = 0x1.fp2;"` | 成功 · `DotExpr(IntegerLiteralExpr(0x1),fp2)` |
| `SYNTAX-EXPR-044` | `"let x:T=!a;"` | 成功 · UnaryExpr LOGICAL_NOT(a) |
| `SYNTAX-EXPR-045` | `"func f(){@line();@column();@function();@location();}"` | 成功 · 四个空实参的内建表达式 |
| `SYNTAX-EXPR-046` | `"func f(){@location(x);}"` | 成功 · 字面量限制由语义阶段检查 |
| `SYNTAX-EXPR-047` | `"let x:T=(v as ::X).a;"` | 成功 · DotExpr 的左侧为 ParenthesizedExpr |
| `SYNTAX-EXPR-048` | `"let x:T=v as ::X.a;"` | 错误 `303 [16,16)` |
| `SYNTAX-EXPR-049` | `"let x:T=T{a==b,};"` | 成功 · 位置元素为 EQUAL(a,b) |
| `SYNTAX-EXPR-050` | `"let x:T=$;"` | 错误 `3 [8,9)`（孤立 `$` 非法，须为 `$[`） |
| `SYNTAX-EXPR-051` | `"let x:T=var a+b;"` | 成功 · `VarExpr(ADD(a,b))` |
| `SYNTAX-EXPR-052` | `"let x:T=a->m$[U](1);"` | 成功 · `MethodCallExpr(a, m$[U], [1])` |
| `SYNTAX-EXPR-053` | `"let x:u8=b'A';"` | 成功 · `ByteLiteralExpr`，`raw_value="b'A'"` |

### 语句（25）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-STMT-001` | `"func f(){}"` | 成功 · 空函数体 |
| `SYNTAX-STMT-002` | `"func f(){{}}"` | 成功 · `BlockStmt`，空序列 |
| `SYNTAX-STMT-003` | `"func f(){let x:T=1;}"` | 成功 · `LetStmt(x,T,1)` |
| `SYNTAX-STMT-024` | `"func f(){let x=1;}"` | 成功 · `LetStmt(x,NULL,1)` |
| `SYNTAX-STMT-025` | `"func f(){let x:=1;}"` | 错误 `500 [15,15)`（出现 `:` 后仍须提供类型） |
| `SYNTAX-STMT-004` | `"func f(){set x=y;}"` | 成功 · `SetStmt(x,y)` |
| `SYNTAX-STMT-005` | `"func f(){set a[i]=f();}"` | 成功 · `SetStmt(IndexExpr,CallExpr)` |
| `SYNTAX-STMT-006` | `"func f(){set 1=2;}"` | 成功 · `SetStmt`，保留两个数字 |
| `SYNTAX-STMT-007` | `"func f(){if(x){}}"` | 成功 · `IfStmt`，`condition=Named`，`else_branch=NULL` |
| `SYNTAX-STMT-008` | `"func f(){if((x)){}}"` | 成功 · `condition=` 一层 `ParenthesizedExpr` |
| `SYNTAX-STMT-009` | `"func f(){if(x){}else{}}"` | 成功 · `else_branch=BlockStmt` |
| `SYNTAX-STMT-010` | `"func f(){if(x){}else if(y){}}"` | 成功 · `else_branch=IfStmt` |
| `SYNTAX-STMT-011` | `"func f(){while(x){}}"` | 成功 · `WhileStmt`，空 `BlockStmt` |
| `SYNTAX-STMT-012` | `"func f(){while((x)){break;}}"` | 成功 · 一层 `ParenthesizedExpr`，体内 `BreakStmt` |
| `SYNTAX-STMT-013` | `"func f(){break;}"` | 成功 · `BreakStmt` |
| `SYNTAX-STMT-014` | `"func f(){continue;}"` | 成功 · `ContinueStmt` |
| `SYNTAX-STMT-015` | `"func f(){return;}"` | 成功 · `ReturnStmt`，`value=NULL` |
| `SYNTAX-STMT-016` | `"func f(){return unknown;}"` | 成功 · `ReturnStmt`，`value=Named(unknown)` |
| `SYNTAX-STMT-017` | `"func f(){defer f();}"` | 成功 · `DeferStmt(ExprStmt(CallExpr))` |
| `SYNTAX-STMT-018` | `"func f(){defer {}}"` | 成功 · `DeferStmt(BlockStmt)` |
| `SYNTAX-STMT-019` | `"func f(){defer return;}"` | 成功 · `DeferStmt(ReturnStmt)` |
| `SYNTAX-STMT-020` | `"func f(){1;}"` | 成功 · `ExprStmt(IntegerLiteralExpr)` |
| `SYNTAX-STMT-021` | `"func f(){break;continue;return unknown;}"` | 成功 · 顺序为 `BreakStmt`、`ContinueStmt`、`ReturnStmt` |
| `SYNTAX-STMT-022` | `"func f(){return;return;}"` | 成功 · 两个 `ReturnStmt`，无不可达诊断 |
| `SYNTAX-STMT-023` | `"func f(){trap \"bad\";}"` | 错误 `303 [14,14)` |

### 源码范围（23）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-SPAN-001` | `"  let x:T; //a"` | 成功 · `Program [0,14)` |
| `SYNTAX-SPAN-002` | `"  let x:T; //a"` | 成功 · `LetDecl [2,10)` |
| `SYNTAX-SPAN-003` | `"let x: i32 = 42;"` | 成功 · `Identifier(x) [4,5)` |
| `SYNTAX-SPAN-004` | `"let x: i32 = 42;"` | 成功 · `Named(i32) [7,10)` |
| `SYNTAX-SPAN-005` | `"let x: i32 = 42;"` | 成功 · `IntegerLiteralExpr [13,15)` |
| `SYNTAX-SPAN-006` | `"@a let x:T;"` | 成功 · `LetDecl [0,11)` |
| `SYNTAX-SPAN-007` | `"func A$[T]::f();"` | 成功 · `Associated [5,10)` |
| `SYNTAX-SPAN-008` | `"struct S{@a x:T,}"` | 成功 · `Field [9,15)` |
| `SYNTAX-SPAN-009` | `"func f(@z a:T);"` | 成功 · `CallParameter [7,13)` |
| `SYNTAX-SPAN-010` | `"func f() require A::g(T):U;"` | 成功 · `CapabilityRequire [9,26)` |
| `SYNTAX-SPAN-011` | `"let x:T=A$[B]::C;"` | 成功 · 首个 `NameSegment`（初始化式）`[8,13)` |
| `SYNTAX-SPAN-012` | `"let x:T=@f(x)(y);"` | 成功 · `BuiltinExpr [8,13)` |
| `SYNTAX-SPAN-013` | `"let x:T=a + // c\n b;"` | 成功 · `BinaryExpr [8,19)` |
| `SYNTAX-SPAN-014` | `"let x:T=T{x=1,};"` | 成功 · `NamedElement [10,13)` |
| `SYNTAX-SPAN-015` | `"func f(){return;}"` | 成功 · `ReturnStmt [9,16)` |
| `SYNTAX-SPAN-016` | `"let x:T=\"中\";"` | 成功 · `StringLiteralExpr [8,13)` |
| `SYNTAX-SPAN-017` | `"let x:T=0x_FF_u8;"` | 成功 · `IntegerLiteralExpr [8,16)` |
| `SYNTAX-SPAN-018` | `"func f(){if(x){}else{}}"` | 成功 · `IfStmt [9,22)` |
| `SYNTAX-SPAN-019` | `"let x:T=f(1)[2];"` | 成功 · `IndexExpr [8,15)` |
| `SYNTAX-SPAN-020` | `"let x:T=((a));"` | 成功 · 内层 `ParenthesizedExpr [9,12)` |
| `SYNTAX-SPAN-021` | `"func f() require A::g() cdecl;"` | 成功 · `CapabilityRequire [9,29)`，`calling_convention [24,29)` |
| `SYNTAX-SPAN-022` | `"func f(){trap(@location(\"bad\"));}"` | 成功 · ExprStmt(CallExpr)，内建表达式范围 [14,30) |
| `SYNTAX-SPAN-023` | `"let x:T=f // comment\n (a) [i] as ::A is ::B != b;"` | 成功 · `(`、`[`、`as`、`is`、`!=` 的 `op_span` 均精确记录 |

### 错误优先级（20）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-ERROR-001` | `"let x: i32 = ;\nlet y:T=0xZZ;"` | 错误 `600 [13,13)` |
| `SYNTAX-ERROR-002` | `"let x:T=0b2; let y i32;"` | 错误 `103 [8,11)` |
| `SYNTAX-ERROR-003` | `"let x:T=1   "` | 错误 `303 [12,12)` |
| `SYNTAX-ERROR-004` | `"let x:T=1 // end"` | 错误 `303 [16,16)` |
| `SYNTAX-ERROR-005` | `"let x:T=;"` | 错误 `600 [8,8)` |
| `SYNTAX-ERROR-006` | `"let x:T=1+;"` | 错误 `600 [10,10)` |
| `SYNTAX-ERROR-007` | `"let x:T=@ f();"` | 错误 `4 [9,10)` |
| `SYNTAX-ERROR-008` | `"let x:T=1 < 2 <= 3;"` | 错误 `601 [14,16)` |
| `SYNTAX-ERROR-009` | `"let x:T=T{1,x=2};"` | 错误 `602 [12,13)` |
| `SYNTAX-ERROR-010` | `"let x:T=f(x,);"` | 错误 `603 [11,12)` |
| `SYNTAX-ERROR-011` | `"let x:T=\"\\q"` | 错误 `204 [9,11)` |
| `SYNTAX-ERROR-012` | `"let x:T=0xFF_;"` | 错误 `105 [8,13)` |
| `SYNTAX-ERROR-013` | `"func f(){return 1"` | 错误 `303 [17,17)` |
| `SYNTAX-ERROR-014` | `"func f(){return 1;"` | 错误 `312 [18,18)` |
| `SYNTAX-ERROR-015` | `"let x:T=@f(1,);"` | 错误 `603 [12,13)` |
| `SYNTAX-ERROR-016` | `"let x:T=1e+; #"` | 错误 `106 [8,11)` |
| `SYNTAX-ERROR-017` | `"let x:T=0b12+4;"` | 错误 `103 [8,12)` |
| `SYNTAX-ERROR-018` | `"let x:T=1; let y:T=; #"` | 错误 `600 [19,19)` |
| `SYNTAX-ERROR-019` | `"let x:T=@//c\nfoo;"` | 错误 `4 [9,13)` |
| `SYNTAX-ERROR-020` | `"let x:T=@ 123;"` | 错误 `302 [10,10)` |

### 诊断编号逐项覆盖（49）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-DIAG-001` | `hex FF` | 错误 `1 [0,1)` |
| `SYNTAX-DIAG-002` | `hex 00` | 错误 `2 [0,1)` |
| `SYNTAX-DIAG-003` | `"#"` / `"struct S$T;"` | 错误 `3`（非法字符 / 孤立 `$`） |
| `SYNTAX-DIAG-004` | `"let x: T = @ foo;"` | 错误 `4 [12,13)` |
| `SYNTAX-DIAG-005` | `"let x: T = 1e2e3;"` | 错误 `100 [11,16)` |
| `SYNTAX-DIAG-006` | `"let x: T = 0XFF;"` | 错误 `101 [11,15)` |
| `SYNTAX-DIAG-007` | `"let x: T = 0b;"` | 错误 `102 [11,13)` |
| `SYNTAX-DIAG-008` | `"let x: T = 0b102;"` | 错误 `103 [11,16)` |
| `SYNTAX-DIAG-009` | `"let x: T = 012;"` | 错误 `104 [11,14)` |
| `SYNTAX-DIAG-010` | `"let x: T = 1__0;"` | 错误 `105 [11,15)` |
| `SYNTAX-DIAG-011` | `"let x: T = 1e+;"` | 错误 `106 [11,14)` |
| `SYNTAX-DIAG-012` | `"let x: T = 123_u128;"` | 错误 `107 [11,19)` |
| `SYNTAX-DIAG-013` | `"let x: T = 123abc;"` | 错误 `108 [11,17)` |
| `SYNTAX-DIAG-014` | `"let x: T = 'a"` | 错误 `200 [11,13)` |
| `SYNTAX-DIAG-015` | `"let x: T = ''"` | 错误 `201 [11,13)` |
| `SYNTAX-DIAG-016` | `"let x: T = 'ab'"` | 错误 `202 [11,15)` |
| `SYNTAX-DIAG-017` | `"let x: T = \"abc"` | 错误 `203 [11,15)` |
| `SYNTAX-DIAG-018` | `"let x: T = \"\\q\";"` | 错误 `204 [12,14)` |
| `SYNTAX-DIAG-019` | `"let x: T = \"\\x80\";"` | 错误 `205 [12,16)` |
| `SYNTAX-DIAG-020` | `"let x: T = \"\\u{}\";"` | 错误 `206 [12,16)` |
| `SYNTAX-DIAG-021` | `"let x: T = \"\\u{D800}\";"` | 错误 `207 [12,20)` |
| `SYNTAX-DIAG-021a` | `"let x: T = b'a"` | 错误 `208 [11,14)` |
| `SYNTAX-DIAG-021b` | `"let x: T = b''"` | 错误 `209 [11,14)` |
| `SYNTAX-DIAG-021c` | `"let x: T = b'ab'"` | 错误 `210 [11,16)` |
| `SYNTAX-DIAG-021d` | `"let x: T = b'中'"` | 错误 `211 [13,16)` |
| `SYNTAX-DIAG-022` | `"struct S ="` | 错误 `300 [9,10)` |
| `SYNTAX-DIAG-023` | `"struct S"` | 错误 `301 [8,8)` |
| `SYNTAX-DIAG-024` | `"let : T;"` | 错误 `302 [4,4)` |
| `SYNTAX-DIAG-025` | `"let x:T"` | 错误 `303 [7,7)` |
| `SYNTAX-DIAG-026` | `"let x i32;"` | 错误 `304 [6,6)` |
| `SYNTAX-DIAG-027` | `"func f(a:T b:U);"` | 错误 `305 [11,11)` |
| `SYNTAX-DIAG-028` | `"func f(){let x:T;}"` | 错误 `306 [16,16)` |
| `SYNTAX-DIAG-029` | `"func f;"` | 错误 `307 [6,6)` |
| `SYNTAX-DIAG-030` | `"func f(a:T;"` | 错误 `308 [10,10)` |
| `SYNTAX-DIAG-032` | `"let x:T=a[1;"` | 错误 `310 [11,11)` |
| `SYNTAX-DIAG-033` | `"func f(){if(x) return;}"` | 错误 `311 [15,15)` |
| `SYNTAX-DIAG-034` | `"func f(){"` | 错误 `312 [9,9)` |
| `SYNTAX-DIAG-035` | `"func f() require A b();"` | 错误 `313 [19,19)` |
| `SYNTAX-DIAG-036` | `"return;"` | 错误 `400 [0,0)` |
| `SYNTAX-DIAG-037` | `"struct S$[];"` | 错误 `401 [10,10)` |
| `SYNTAX-DIAG-038` | `"let x:T$[];"` | 错误 `402 [9,9)` |
| `SYNTAX-DIAG-039` | `"let x: ;"` | 错误 `500 [7,7)` |
| `SYNTAX-DIAG-040` | `"let x:T=@f(,);"` | 错误 `501 [11,11)` |
| `SYNTAX-DIAG-041` | `"let x: i32 = ;"` | 错误 `600 [13,13)` |
| `SYNTAX-DIAG-042` | `"let x: T = a < b < c;"` | 错误 `601 [17,18)` |
| `SYNTAX-DIAG-043` | `"let x: T = T{x=1,2};"` | 错误 `602 [17,18)` |
| `SYNTAX-DIAG-044` | `"let x: T = f(a,);"` | 错误 `603 [14,15)` |
| `SYNTAX-DIAG-045` | `"func f(){defer }"` | 错误 `700 [15,15)` |
| `SYNTAX-DIAG-046` | 构造超过实现递归保护上限的深层嵌套表达式（如足够多层 `"let x:T=(((...0...)));"`） | 错误 `800`，进程不发生栈溢出，Span 指向触发超限的当前记号 |

### 确定性与独立性（7）

| 用例 | 输入或操作 | 预期输出 |
| --- | --- | --- |
| `SYNTAX-STABILITY-001` | 同一 `let x:T=1;` 使用不同 `Arena` 解析两次 | 两次成功，树按确定性要求逐字段相等 |
| `SYNTAX-STABILITY-002` | 同一 `let x:T=;` 重复解析 | 均为错误 `600 [8,8)`，引用同一 `Source` |
| `SYNTAX-STABILITY-003` | 两条路径登记相同的 `let x:T=;` | 均为错误 `600 [8,8)`，各自指向对应 `Source` |
| `SYNTAX-STABILITY-004` | 同一只读 `Source` `let x:T;` 在两个线程各用独立 `Arena` 解析 | 两次成功，声明相同，`Source` 内容与索引不变 |
| `SYNTAX-STABILITY-005` | 同域按顺序解析空文件、`return;`、空文件 | 成功、错误 `400 [0,0)`、成功，三份结果仍可读 |
| `SYNTAX-STABILITY-006` | 不同路径均为 `let x:T=a+a;`，分别解析 | 逻辑树相同；各树的两个 `a` 独立，各视图只引用各自输入 |
| `SYNTAX-STABILITY-007` | 同一管理器两份 `struct S;`，分别解析到 `A`、`B`，销毁 `A` | `B` 的树仍有效，两个 `Source` 均保持可读 |

### 核心库与构建验收

将核心库的全部 aelang 源文件作为集成验收语料。测试驱动负责枚举文件并经 `SourceManager` 登记，逐文件调用解析入口。语料集合不得为空。每份结果均须有根节点，根范围覆盖全部输入，诊断序列为空。文件集合由测试环境提供，解析器不依赖目录布局、文件名或文件数量。

在 `debug`、`release` 与 `asan` 预设下以 C17、Clang `-Werror` 构建模块及测试目标。通过 CTest 执行接口、词法、语法树、诊断、资源边界和核心库语料测试。
