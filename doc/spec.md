# The aelang Language Specification

This document is the authoritative language specification for **aelang** (*The Aequus Programming Language*). It defines the lexical and grammatical structure of a single source file, compile-time static semantics, compile-time evaluation, the memory and concurrency models, link-time and runtime semantics, the foreign function interface (FFI), and the trusted contracts of the `core` library.

For onboarding and toolchain documentation, see:

- [Getting Started](getting-started.md) — installing the toolchain, project scaffolding, cross-compilation, and `ae` CLI usage.
- [A 10-Minute Tour](tour.md) — a concise walkthrough of idiomatic aelang.
- [Building from Source](building-from-source.md) — building, testing, and packaging the compiler.

All rules in this specification apply to the set of source files selected for the current build and the semantic inputs of their enclosing projects. Unless noted otherwise, code examples are self-contained illustrations of the clause in which they appear, and any omitted declarations are assumed to be well-formed and visible at the point of use.

## Table of Contents

1. [Notation and Normative Conventions](#1-notation-and-normative-conventions)
2. [Lexical Elements](#2-lexical-elements)
3. [Common Syntactic Constructs](#3-common-syntactic-constructs)
4. [Core Concepts and Storage Model](#4-core-concepts-and-storage-model)
5. [Type System and Memory Layout](#5-type-system-and-memory-layout)
6. [Projects, Namespaces, and Scopes](#6-projects-namespaces-and-scopes)
7. [Declarations and Generics](#7-declarations-and-generics)
8. [Expressions](#8-expressions)
9. [Statements and Control Flow](#9-statements-and-control-flow)
10. [Declaration Annotations and Builtin Operators](#10-declaration-annotations-and-builtin-operators)
11. [Compile-Time Evaluation](#11-compile-time-evaluation)
12. [Concurrency Model](#12-concurrency-model)
13. [Program Execution and FFI](#13-program-execution-and-ffi)
14. [Core Library Trusted Contracts](#14-core-library-trusted-contracts)

---

## 1. Notation and Normative Conventions

### Grammar Notation and Parsing Conventions

This specification defines the lexical and syntactic structure of a single source file (`.ae`) using Extended Backus-Naur Form (EBNF) together with normative prose constraints.

Names starting with a lowercase letter denote **lexical rules** operating on source characters; names starting with an uppercase letter denote **syntactic rules** operating on lexical tokens. A lexical rule referenced inside a syntactic production matches a single token of that kind.

In EBNF, double-quoted strings `"..."` denote terminals, juxtaposition denotes concatenation, `|` denotes alternation, `( )` denotes grouping, `[ ]` denotes optionality, `{ }` denotes zero or more repetitions, and `…` denotes a closed range ordered by Unicode scalar value. Every production terminates with `.`. Inside terminals, `\"`, `\\`, `\f`, `\n`, `\r`, `\t`, and `\v` represent standard escape sequences.

Terminals are case-sensitive. Lexical restrictions, adjacency requirements, and disambiguation rules stated in prose carry the same normative force as grammar productions:

- **Token adjacency** means no intervening tokens occur between two tokens. Unless source adjacency is explicitly required, whitespace and comments may appear between adjacent tokens.
- **Source adjacency** means no characters of any kind — including whitespace or comments — occur between the two elements.
- Trailing commas are permitted only in `struct` and `union` field lists, `variant` case lists, `enum` member lists, and composite literal element lists.

**Single-File Independent Parsing Boundary**: Syntax analysis begins at `Program`, permits empty files, and must consume the entire input through end-of-file (EOF). The lexical rules, grammar productions, and prose constraints of this specification uniquely determine the syntax tree of any source file in isolation, without consulting symbol tables, type information, or other source files. Syntactic validity governs source structure only; every parsed construct must still satisfy all static semantic requirements governing names, types, declaration completeness, annotation placement, compile-time evaluation, and control flow.

### Determinism and Phase Diagnostics

aelang is deterministic by default. Unspecified behavior and undefined behavior are restricted exclusively to the cases explicitly enumerated in this specification; an implementation must not widen their scope.

- **Deterministic behavior**: An implementation must preserve the specified values, observable side effects, and their defined order.
- **Target-dependent behavior**: Determined by the target platform and its ABI — for example, pointer width, endianness, and the natural alignment of primitive types.
- **Unspecified behavior**: The specification allows a concrete value, bit pattern, or address relationship to vary within stated bounds while all remaining semantic guarantees continue to hold (for example, padding bytes produced by copying a `struct`).

Diagnostics and execution outcomes across phases are defined as follows:

- **Compile time**
  - **Error**: Reported whenever a program violates a static semantic rule; the compiler must reject the program.
  - **Warning**: The program is statically valid, but exhibits a potential runtime hazard explicitly designated for warning by this specification.
  - **Info**: The program is statically valid; the compiler emits supplementary information explicitly required by this specification.
- **Link time**
  - **Error**: Reported whenever a required external symbol cannot be resolved, symbol definitions conflict, or another linking requirement fails; the linker must reject artifact generation.
- **Runtime**
  - **`trap`**: Triggered by calling the builtin `trap`, failing a runtime safety check, or violating a `: never` return contract. Execution terminates immediately and uncatchably without running pending `defer` blocks or unwinding the call stack.
  - **Undefined behavior (UB)**: Violating an explicit runtime precondition specified in this document. The specification imposes no requirements on the result of such an execution, and implementations are not required to check for or trap on it.

Warnings and informational diagnostics do not affect program validity. The trigger conditions for each diagnostic are specified in the corresponding clauses.

The outcome of an operation may depend on the evaluation phase. For example, integer division by zero is a compile-time error during required compile-time evaluation, whereas executing it at runtime triggers a `trap`.

### Target Platform and Build Modes

`debug` and `release` modes enforce identical static semantic and linking rules. The build mode may affect project configuration selection, compile-time build queries, and runtime checks explicitly governed by this specification. For instance, dereferencing a null data reference triggers a `trap` in `debug` mode and constitutes undefined behavior in `release` mode.

Given identical semantic inputs, optimization level must not alter program validity, required static diagnostics, or any observable behavior guaranteed by this specification, nor may it expand the permitted bounds of unspecified behavior.

---

## 2. Lexical Elements

### Source Encoding, Whitespace, and Comments

Source files are encoded in UTF-8. Only a single leading BOM (`U+FEFF`, byte sequence `EF BB BF`) at the start of a file is ignored. An invalid UTF-8 sequence or a raw NUL byte (`U+0000`) anywhere in a source file — including inside comments and literals — is a lexical error. Representing `U+0000` via an escape sequence is valid.

Tokenization follows maximal munch. Whitespace, line comments, and documentation comments separate tokens and do not participate in syntactic matching. Newlines do not insert semicolons.

```ebnf
white_space           = " " | "\t" | "\v" | "\f" | "\n" | "\r" .
comment               = line_comment | documentation_comment .
line_comment          = "//" { comment_char } .
documentation_comment = "///" { comment_char } .
```

`comment_char` matches any Unicode scalar value other than NUL, CR, and LF. Comments are recognized only outside character and string literals. `///` takes precedence over `//` (four or more consecutive slashes `////` also form a documentation comment). Both forms terminate at CR, LF, or EOF. Block comments are not supported.

### Identifiers and Reserved Words

```ebnf
letter        = "A" … "Z" | "a" … "z" | "_" .
decimal_digit = "0" … "9" .
binary_digit  = "0" | "1" .
octal_digit   = "0" … "7" .
hex_digit     = "0" … "9" | "A" … "F" | "a" … "f" .
identifier    = letter { letter | decimal_digit } .
```

Identifiers are compared verbatim by character sequence and are case-sensitive. `_` is an ordinary identifier; it does not act as a discard or wildcard.

An identifier matching any of the following spellings is a reserved word and must not appear where an `identifier` is expected. All other names matching the `identifier` lexical rule are ordinary identifiers.

```text
func        struct      union       variant     enum
let         var         set         require
if          else        match       while       defer
break       continue    return      never
readonly    writeonly   noaccess
is          as
```

### Operators and Punctuation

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

`@` and its immediately following identifier must be source-adjacent. Multi-character operators and punctuation tokens (including `::`, `->`, `$[`, `&&`, etc.) are each a single token and must not contain embedded whitespace or comments.

In expressions, `&&` is the logical AND operator. At the start of a type or `TypeOrExpr`, the parser splits consecutive `&&` tokens in place into nested read-write reference prefixes (see [Type Syntax](#type-syntax)), so `&&T`, `&&readonly T`, and `&&func()` are equivalent to `& &T`, `& &readonly T`, and `& &func()`, respectively.

### Literals

#### Integer Literals

```ebnf
int_lit        = int_lit_body [ [ "_" ] int_lit_suffix ] .
int_lit_body   = decimal_lit | binary_lit | octal_lit | hex_lit .

decimal_lit    = "0"
                 | nonzero_digit { [ "_" ] decimal_digit } .
binary_lit     = "0b" [ "_" ] binary_digits .
octal_lit      = "0o" [ "_" ] octal_digits .
hex_lit        = "0x" [ "_" ] hex_digits .

decimal_digits = decimal_digit { [ "_" ] decimal_digit } .
binary_digits  = binary_digit { [ "_" ] binary_digit } .
octal_digits   = octal_digit { [ "_" ] octal_digit } .
hex_digits     = hex_digit { [ "_" ] hex_digit } .

int_lit_suffix = "i8" | "i16" | "i32" | "i64"
                 | "u8" | "u16" | "u32" | "u64"
                 | "i" | "u" .
nonzero_digit  = "1" … "9" .
```

Decimal integer literals must not have leading zeros other than the single digit `0`. Non-decimal literals permit leading zeros. Radix prefixes are restricted to lowercase `0b`, `0o`, and `0x`; a single `_` may immediately follow the prefix (for example, `0x_FF_u8`). A numeric literal must not be immediately followed by a `letter` or `decimal_digit`. Any malformed radix prefix, digit separator, or suffix is reported as a single invalid numeric token rather than falling back to a shorter valid prefix.

An unsuffixed integer literal has type `i32` and never widens implicitly. An explicit suffix specifies the integer type, where `i` and `u` denote `isize` and `usize`, respectively. Range checking across all radices uses the exact mathematical value; out-of-range literals are compile-time errors.

When unary `-` directly precedes a signed integer literal, the sign is folded into the numeric value before range checking. Intervening whitespace and comments do not affect this rule. Folding does not cross grouping parentheses and does not apply to binary subtraction. In chained unary negations, only the innermost `-` folds into the literal.

```ae
let LOW: i8 = -128i8;
let MINIMUM: i32 = -2147483648;
let WRAPPED: u8 = 0u8 - 1u8;  // 255
// let BAD: i8 = -(128i8);    // Compile error: 128i8 itself is out of range for i8
// let NEG: u8 = -1u8;        // Compile error: unary '-' is not allowed on unsigned integers
```

#### Floating-Point Literals

```ebnf
float_lit        = decimal_float [ [ "_" ] float_lit_suffix ]
                   | decimal_lit [ "_" ] float_lit_suffix .

decimal_float    = decimal_lit "." decimal_digits [ decimal_exponent ]
                   | decimal_lit decimal_exponent .

decimal_exponent = "e" [ "+" | "-" ] decimal_digits .
float_lit_suffix = "f32" | "f64" .
```

Floating-point literals are decimal only; leading zeros are permitted in fractional digits and exponents. The exponent marker is restricted to lowercase `e`, and exponent digits are decimal with optional single `_` separators. Hexadecimal literals do not accept floating-point suffixes (`E` in `0x1E3` and `f` in `0x1_f32` are hexadecimal digits).

A `.` is absorbed as a decimal point only while scanning a decimal integer body when immediately followed by a decimal digit. Thus `1.5` is a single floating-point literal, whereas `0x1.fp2` tokenizes as `0x1`, `.`, and `fp2`. As with integer literals, a floating-point literal must not be immediately followed by a `letter` or `decimal_digit`, and malformed exponents, separators, or suffixes produce a single invalid numeric token without prefix fallback.

An unsuffixed floating-point literal has type `f64`; explicit suffixes `f32` and `f64` select the corresponding format. The exact decimal value is rounded directly to the target IEEE 754 format using round-to-nearest, ties-to-even. Precision loss from rounding is permitted and subnormal numbers are preserved. Rounding to infinity, or rounding a non-zero exact value to zero, is a compile-time error. Unary `-` is applied to the rounded floating-point value.

```ae
let A: f64 = 0.1;
let B: f32 = 1f32;
let C: f32 = 1e-45f32;  // Smallest positive subnormal f32
let D: f32 = -0.0f32;   // Negative zero
// let E: f32 = 1e39f32;   // Compile error: overflows to infinity
// let F: f32 = 1e-50f32;  // Compile error: non-zero value underflows to zero
```

#### Byte, Rune, and String Literals and Escapes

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

| Simple Escape | Unicode Scalar Value | Meaning |
| --- | --- | --- |
| `\'` | `U+0027` | Single quote |
| `\"` | `U+0022` | Double quote |
| `\\` | `U+005C` | Backslash |
| `\0` | `U+0000` | Null (NUL) |
| `\n` | `U+000A` | Line feed (LF) |
| `\r` | `U+000D` | Carriage return (CR) |
| `\t` | `U+0009` | Horizontal tab (HT) |

- **Byte literals**: The prefix `b` and opening `'` must be source-adjacent. `byte_char` is a single ASCII character (`0x01`–`0x7F`), excluding NUL, `'`, `\`, CR, and LF. Only `simple_escape` and `hex_escape` (`\x00`–`\x7F`) are accepted; `unicode_escape` (`\u{...}`) and non-ASCII characters are rejected, and byte-string literals `b"..."` do not exist. A byte literal has type `u8` and yields an ASCII byte value (`0x00`–`0x7F`); for example, `b'A'` is `65u8` and `b'\n'` is `10u8`.
- **Rune literals**: `rune_char` is any single Unicode scalar value other than NUL, `'`, `\`, CR, and LF. `unicode_escape` accepts 1 to 6 hexadecimal digits encoding a Unicode scalar value in `U+0000`–`U+D7FF` or `U+E000`–`U+10FFFF`. A rune literal has type `u32`; for example, `'A'` is `65u32`.
- **String literals**: `string_char` is any single Unicode scalar value other than NUL, `"`, `\`, CR, and LF, sharing the escape grammar of rune literals (`\xNN` spans `\x00`–`\x7F`). Adjacent string literals are not implicitly concatenated. A string literal has type `String`: ordinary characters and Unicode escapes are UTF-8 encoded, `\x00`–`\x7F` each emit one byte, `\0` emits a zero byte, and no implicit NUL terminator is appended. For example, `"A\0€"` produces the bytes `41 00 E2 82 AC` with length `5u`.

Non-empty string literals reference static read-only storage that remains valid for the entire lifetime of the program. Identical literals or shared suffixes may share backing storage; whether two evaluations of the same string literal or ordinary `let` string constant yield identical `data` addresses is unspecified (for instance, separately compiled modules may hold private read-only copies). Copying an already-bound `String` value preserves its `data` address.

The empty literal `""` is the all-zero `String` value. A `String` obtained from other sources is not guaranteed to contain valid UTF-8, nor may a zero-length `String` be assumed to hold a null `data` reference.

---

## 3. Common Syntactic Constructs

### Name Paths and Generic Arguments

```ebnf
NameSegment = identifier [ "$[" TypeOrExpr { "," TypeOrExpr } "]" ] .
Named       = NameSegment { "::" NameSegment } .
```

A name path consists of one or more `::`-separated segments. Any segment may carry a non-empty generic argument list, such as `math::Vector$[T, 4u]`. `$[` is a single multi-character token (no whitespace or comments may appear between `$` and `[`); whitespace may appear between the identifier and `$[`, making `Vector $[T]` and `Vector$[T]` syntactically equivalent.

### Annotations and Builtin Expression Syntax

```ebnf
Annotations = Annotation { Annotation } .
Annotation  = "@" identifier [ AtArguments ] .
BuiltinExpr = "@" identifier AtArguments .
AtArguments = "(" [ TypeOrExpr { "," TypeOrExpr } ] ")" .
```

Declaration annotations may omit argument parentheses when taking no arguments; builtin expressions must always include parentheses. In `@f(x)(y)`, `@f(x)` forms a `BuiltinExpr` and `(y)` forms a subsequent ordinary call.

### Type and Expression Disambiguation

```ebnf
TypeOrExpr = ReferenceType | FuncType | Expr .
```

Generic arguments and `AtArguments` share the `TypeOrExpr` production. Standalone name paths parse as `Named` via `Expr` (including generic types such as `Array$[T, N]` and composite literals such as `Array$[T, N]{ ... }`); semantic analysis determines whether each argument denotes a type or a value.

| Argument | Syntactic Form |
| --- | --- |
| `T` | Name path |
| `&T` | Data reference type |
| `&func(T): T` | Function reference type |
| `Array$[T, 4u]` | Name path (generic fixed-size array type) |
| `Array$[T, 1u]{ x }` | Composite literal |
| `Array$[T, 1u]{ x }[0u]` | Index expression |

---

## 4. Core Concepts and Storage Model

### Values, Objects, References, and Bindings

- **Value**: Data of a definite static type.
- **Object**: An entity occupying a contiguous region of memory for its lifetime, capable of storing a value.
- **Reference**: A value whose content is an address. Data references access storage; function references invoke functions.
- **Binding**: An immutable association between a name and a typed value.

In the example below, `p` and `q` point to the same object, while `x` holds the value read before mutation:

```ae
func main() {
    let p: &i32 = var 42;
    let q: &readonly i32 = p;
    let x: i32 = *p;

    set p = 100;

    // x is still 42
    // *p and *q are both 100
}
```

For the declaration of `p`, the four concepts correspond as follows:

| Concept | Meaning in the Example |
| --- | --- |
| Name | `p` |
| Binding | The immutable association between `p` and the `&i32` address value |
| Reference | The address value returned by `var 42` |
| Object | A region of memory storing an `i32` |
| Value | Initially `42`; becomes `100` after `set` |

An ordinary value binding does not create an addressable object, and one cannot take the address of a binding itself.

A reference value carries no guarantee that its address is valid. Null, dangling, and unaligned addresses may exist as reference values; validity preconditions apply when storage is accessed or a function is invoked. Copying a reference copies only the address — it neither duplicates the referent nor extends its lifetime.

A writable object may hold different values over its lifetime. Mutating an object never alters existing bindings. An object need not hold a valid value representation at every point in its lifetime; for example, `let p = var @uninit(bool);` creates an object with unspecified initial bytes that may not form a valid `bool`.

### Storage Duration and Lifetime

Storage duration governs an object's lifetime. Subobjects share the lifetime of their enclosing object. Copying or passing a reference does not extend the referent's lifetime.

| Storage Duration | Lifetime |
| --- | --- |
| Local storage | From object creation until exit of the enclosing lexical block |
| Static storage | Entire duration of program execution |
| Thread-local storage | Lifetime of the owning thread |
| Dynamic storage | From successful allocation until explicit deallocation |

Storage supplied by external APIs, the host environment, or memory-mapped devices has its lifetime, valid bounds, and access permissions governed by the corresponding external contract. Exiting a lexical block never implicitly frees dynamic memory or closes external resources; cleanup is scheduled explicitly with `defer`.

### Explicit Storage Creation (`var` and Storage-Duration Annotations)

Explicit storage is created via `= var expr;` inside a `let` declaration, which allocates an object and yields a data reference to it.

| Form | Allowed Binding | Created Object | Type of `var expr` |
| --- | --- | --- | --- |
| `let x [: &[mod] T] = var init;` | Local | Writable local object | `&T` |
| `@static let X: &[mod] T = var init;` | Top-level or associated | Writable static object | `&T` |
| `@const let X: &[mod] T = var init;` | Top-level or associated | Read-only static object | `&readonly T` |
| `@thread_local let X: &[mod] T = var init;` | Top-level or associated | Writable thread-local object | `&T` |

The object type `T` is determined solely by `init` and must be a complete value type. Any type annotation on the binding does not participate in typing `init`, though it may narrow the outermost permission of the resulting reference (for example, `&readonly T` from `@const` may narrow to `&noaccess T`; `&T` from local `var` or `@static` may narrow to `&readonly T`, `&writeonly T`, or `&noaccess T`).

Syntactically, `var expr` is a lowest-precedence prefix expression, but semantically it is **permitted only as the direct initializer of a `let` declaration or statement** (without outer grouping parentheses and never nested inside other expressions, arguments, `set`, `return`, conditions, or expression statements). Any other placement is a compile-time error. On top-level and associated `let` declarations, `@static`, `@const`, and `@thread_local` are mutually exclusive and must be paired with `= var expr;`: writing `= var expr;` without a storage-duration annotation, or attaching one without `= var expr;` (including omitting the initializer), is a compile-time error. Local `let` statements accept no declaration annotations and always create local storage via `= var expr;`.

#### Local Storage

Each execution of a local `let x = var init;` creates a fresh object, evaluates `init` once, and initializes the object. When `init` is `@uninit(T)`, no initial write is performed and the memory is not implicitly zeroed.

Upon leaving a lexical block normally or via `break`, `continue`, or `return`, all `defer` statements registered in that block execute first, and only then do the lifetimes of that block's local objects end. Multi-level exits apply this rule layer by layer from inner to outer. Local objects inside a loop body end their lifetime at the end of each iteration, and subsequent iterations may reuse the same address.

```ae
func example() {
    let p = var 42;                          // Omitted type; binding has type &i32
    let q: &readonly u8 = var 0u8;           // Explicit type narrows permission
    let buf = var @uninit(Array$[u8, 64u]);  // Uninitialized local array; type &Array$[u8, 64u]

    // let bad: &u8 = var 0;                 // Compile error: initializer has type i32
    // let bad: &i32 = (var 42);             // Compile error: var cannot be parenthesized

    defer {
        set p = 0;  // Valid: the object referenced by p is still alive here
    }
}
```

#### Static Storage

The initializer of `@static` or `@const` `= var init;` must be a compile-time constant or a relocatable static initializer (and must not contain `@uninit`). Static objects are initialized before any user code runs, independent of source file order and without running user-defined runtime initializers.

Static initializers may reference each other's addresses, provided value computation does not form a cycle:

```ae
struct Node {
    next: &Node,
}

@static
let a: &Node = var Node{ next = b };
@static
let b: &Node = var Node{ next = a };
```

`@const` protects the entire storage of the object, including padding bytes. If a `@const` object stores a writable reference, that reference may still be used to mutate the separate writable object it points to.

#### Thread-Local Storage

`@thread_local` `= var init;` follows the initializer rules for static objects. Each thread instantiates an independent object from the same static template before executing user code.

Evaluating a thread-local binding yields a reference to the current thread's instance. Copying or passing that reference preserves its original address and does not redirect to the receiving thread's instance. The object's lifetime ends when its owning thread exits. The address of a thread-local object must not appear in a static or thread-local initializer.

### Object Identity and Addresses

Distinct writable objects with overlapping lifetimes must not share storage. Subobjects overlap their enclosing object, and fields of a `union` share storage.

Each `@static` declaration defines a distinct object; each `@thread_local` declaration defines a distinct object per thread. Associated storage on generic types is distinct per concrete type instantiation.

An implementation may merge `@const` objects that have the same type and identical storage content whenever merging preserves all representation requirements. Whether two mergeable `@const` declarations share an address is unspecified. References obtained from the same `@const` binding and their copies always compare equal.

```ae
@static
let a: &i32 = var 42;
@static
let b: &i32 = var 42;
@const
let c: &readonly i32 = var 42;
@const
let d: &readonly i32 = var 42;
let alias: &readonly i32 = c;

// At runtime:
// a == b      is always false
// c == d      is unspecified
// c == alias  is always true
```

A reference stores only an address. Once an object's lifetime ends, references to that object and its subobjects become dangling. Dangling references may still be stored, copied, and compared by address, but reading or writing through them is undefined behavior.

**Address Reuse**: A new object occupying the same address does not restore the validity of an older reference. Even if a newly allocated reference `q` compares equal to a freed reference `p`, accessing the new object through `p` is undefined behavior.

### Storage Access

#### Access Validity

Reading `*r` or writing `set r = v;` through a data reference `r` requires a complete target type `T` and the corresponding read or write permission; violating either is a compile-time error.

An actual access must additionally satisfy the following runtime preconditions:

1. The reference is not dangling, and the `@sizeof(T)` bytes starting at its address lie entirely within a single live, valid storage region.
2. The address satisfies the alignment requirement `@alignof(T)`.
3. The underlying storage permits the read or write. Reinterpreting a reference does not alter the permissions of the underlying storage.
4. For reads, the bytes read form a valid representation of `T`. Writes neither read the prior value nor require it to be valid.

Except where this specification mandates a runtime check, violating these runtime preconditions is undefined behavior. Unaligned, volatile, and atomic accesses define their own alignment, checking, and synchronization contracts.

A single access may span field or element boundaries within the same storage region, but must never span separately allocated storage regions even if they happen to be adjacent in memory. Computing addresses, comparing addresses, and projecting subobject references do not read or write the referent storage; fixed-array indexing still enforces its specified bounds checks.

#### Null Reference Access

Evaluating `*r` or `set r = v;` through a null data reference, or invoking a null function reference, triggers a `trap` in `debug` mode and is undefined behavior in `release` mode. Projecting a field (`p.field`), projecting an array element (`p[i]`), or matching a variant reference (`match (p)`) on a null data reference likewise triggers a `trap` in `debug` mode; in `release` mode no null check is performed, and projecting or matching through a null or invalid reference is undefined behavior. To compute offset addresses without accessing an object, use `@offsetof` and `@offset`.

Ordinary runtime expressions that can be statically deduced to access a null reference do not trigger compile-time errors; these rules apply only when the access or call actually executes. Required compile-time evaluation remains subject to constant-expression rules.

#### Aliasing and Overlap

Multiple references may point to the same object or overlapping storage regions. An implementation must not assume non-aliasing solely from target types, reference permissions, or address provenance.

```ae
func update(a: &i32, b: &readonly i32): i32 {
    set a = 42;
    return *b;
}

func example(): i32 {
    let p: &i32 = var 0;
    return update(p, p);  // Returns 42
}
```

`set` performs its write only after the right-hand expression has finished evaluating; even when source and destination storage overlap, the write preserves the already-computed right-hand value. Ordinary storage accesses provide no implicit synchronization or atomicity; cross-thread accesses must satisfy the concurrency rules.

#### Uninitialized Storage

Bytes originating from `@uninit(T)`, `struct` padding bytes, unwritten bytes of a `union`, inactive payload bytes of a `variant`, and unwritten bytes of dynamically allocated or external storage are collectively termed **uninitialized bytes**.

Uninitialized bytes may legally reside in objects and values and propagate verbatim through ordinary by-value copies (initialization, binding, parameter passing, return, `set`) as well as `Memory::copy_bytes` and `Memory::move_bytes`; propagation alone is not undefined behavior. Partial writes overwrite only the target byte range and leave all remaining bytes intact.

Performing a consuming operation that requires a definite bit pattern on a value containing uninitialized bytes is undefined behavior. Consuming operations include: arithmetic, bitwise, shift, logical, and numeric conversion operations; comparisons and conditional branches; array indexing; dereferencing, `set`, function calls, `@is_null`, and `@offset`; `variant` `is` and `match` (matching a data reference `match (p)` reads only the tag bytes at offset `0` and does not consume payload bytes); atomic or volatile writes; passing a message to `trap`; and passing logical fields or arguments containing uninitialized bytes by value across an external C ABI. Reading an initialized field or element via a subobject reference accesses only that subobject's byte range and is unaffected by uninitialized bytes elsewhere in the enclosing object.

```ae
struct PathBuf {
    buf: Array$[u8, 64u],
    len: usize,
}

func make_empty_path(): PathBuf {
    // buf contains uninitialized bytes; returning and copying by value is valid
    return PathBuf{ buf = @uninit(Array$[u8, 64u]), len = 0u };
}

func init_first(): u8 {
    let p = var make_empty_path();
    set p.buf[0u] = b'/';
    set p.len = 1u;
    return *p.buf[0u];  // Valid: reads only the initialized byte
    // Reading unwritten *p.buf[1u] and using it in arithmetic or comparison is UB
}
```

### Value Copying

Initialization, `set`, argument passing, and returns all copy by value. What a copy preserves depends on the type:

| Type | Copy Guarantee |
| --- | --- |
| Primitive types, `enum` | Preserves raw bit pattern, including floating-point sign bit and NaN payload |
| `struct` | Recursively preserves the value of every field |
| Fixed array `Array$[T, N]` | Recursively preserves the value of every element |
| `variant` | Preserves the tag and the active payload value |
| `union` | Preserves the entire storage representation without selecting or validating a field |
| Data references, function references | Preserves the address; does not copy the referent |

Ordinary by-value copies do not guarantee preservation of padding bytes or inactive `variant` payload regions. Whole-`union` copies and explicit byte copies must preserve all bytes in the copied range. By-value copying never invokes user code, transfers resource ownership, or triggers automatic cleanup.

---

## 5. Type System and Memory Layout

### Type Syntax

```ebnf
Type          = Named | ReferenceType | FuncType .

ReferenceType = "&" [ "readonly" | "writeonly" | "noaccess" ] Type .
FuncType      = "&" "func" "(" [ Type { "," Type } ] ")" [ CallConv ] [ ":" ( Type | "never" ) ] .
```

`never` may appear only in the return position of a function declaration, function reference type, or capability constraint; it is not a value type (for example, `&func(String): never` is valid, while `&never` is invalid).

Consecutive `&&` tokens at the start of a type (such as `&&T`, `&&readonly T`, `&&func()`, `&&&T`) are split by the parser into nested `&` prefixes with the exact semantics of `& &T`, `& &readonly T`, `& &func()`, and `& & &T`. A permission modifier binds exclusively to the single `&` immediately preceding it.

### Primitive Types

Primitive types are declared in `core` using `@intrinsic`. Type identity is determined by the declaration; unrelated identifiers with the same spelling carry no builtin semantics.

| Type | Domain and Representation |
| --- | --- |
| `u8`, `u16`, `u32`, `u64` | $N$-bit unsigned integers, range $0$ to $2^N - 1$ |
| `i8`, `i16`, `i32`, `i64` | $N$-bit two's-complement signed integers, range $-2^{N-1}$ to $2^{N-1} - 1$ |
| `usize`, `isize` | Pointer-width unsigned and two's-complement signed integers |
| `bool` | Logical values `false` and `true` |
| `f32`, `f64` | IEEE 754 binary32 and binary64 floating-point formats |

The language provides no distinct character type, `void` type, or `Unit` value type.

### Composite Types

#### `struct`

```ebnf
StructDecl = [ Annotations ] "struct" identifier [ GenericParameterList ]
             { StaticRequire } ( ";" | "{" [ Field { "," Field } [ "," ] ] "}" ) .
Field      = [ Annotations ] identifier ":" Type .
```

An ordinary `struct` definition must contain one or more named fields (empty `{}` is forbidden). Field names are unique within the body, and each field occupies independent storage.

```ae
struct ByteView {
    data: &readonly u8,
    length: usize,
}
```

A bodyless declaration `struct Handle;` introduces a permanently incomplete `struct`; any subsequent definition with the same name is a redefinition error. An incomplete `struct` has no value layout and may be used only as the target of a data reference, as the owner type of associated declarations, or as a qualifying prefix for associated members.

```ae
struct Handle;
struct Owner { handle: &Handle }
let WIDTH: usize = @sizeof(&Handle);
// let BAD: usize = @sizeof(Handle);  // Compile error: incomplete type has no value layout
```

Builtin types declared via `@intrinsic struct` in `core` are complete types even though they omit a body.

#### `union`

```ebnf
UnionDecl = [ Annotations ] "union" identifier [ GenericParameterList ]
            { StaticRequire } ( ";" | "{" [ Field { "," Field } [ "," ] ] "}" ) .
```

A `union` consists of one or more named fields and must provide a non-empty `{ ... }` body (empty `{}` and bodyless `;` declarations are disallowed). Field names are unique within the body. All fields share the same storage starting at offset `0`; a `union` does not track an active field. Constructing a `union` writes only the selected field's bytes, leaving remaining bytes uninitialized. Copying a `union` preserves its entire raw representation, and any visible field may be read to reinterpret the shared storage.

```ae
union FloatBits {
    value: f32,
    bits: u32,
}
```

`union` is intended for FFI layouts and low-level storage reinterpretation; `variant` is recommended for ordinary tagged sum types.

#### `variant`

```ebnf
VariantDecl = [ Annotations ] "variant" identifier [ GenericParameterList ] ":" Type
              { StaticRequire } ( ";" | "{" [ VariantCase { "," VariantCase } [ "," ] ] "}" ) .
VariantCase = [ Annotations ] identifier [ ":" Type ] .
```

A `variant` defines a closed set of one or more mutually exclusive named cases and must provide a non-empty `{ ... }` body (empty `{}` and bodyless `;` declarations are disallowed). Case names are unique; each case either carries no payload or carries a single typed value, and distinct cases may share payload types.

The discriminant tag identifies the active case and cannot be read or written directly. Its type must be explicitly declared as `u8`, `u16`, `u32`, or `u64` (and must not depend on the declaration's generic parameters). Cases are numbered sequentially starting from `0` in declaration order; custom discriminants are disallowed, and exceeding the tag type's range is a compile-time error.

```ae
variant Value: u8 {
    Empty,
    Number: i32,
}
```

#### `enum`

```ebnf
EnumDecl   = [ Annotations ] "enum" identifier ":" Type
             ( ";" | "{" [ EnumMember { "," EnumMember } [ "," ] ] "}" ) .
EnumMember = [ Annotations ] identifier [ "=" Expr ] .
```

An `enum` is a nominal type backed by an explicitly specified primitive integer type. Generic parameters are not permitted on `enum`. An `enum` must provide a `{ ... }` body (empty `{}` is allowed; bodyless `;` declarations are disallowed). Member names are unique within the body, though member values may alias. The value domain of an `enum` equals the full range of its underlying integer type, including unnamed values.

```ae
enum UserId: u32 {}

enum Permission: u8 {
    None = 0u8,
    ReadWrite = Permission::Read | Permission::Write,
    Read = 1u8,
    Write = 2u8,
    OnlyRead = Permission::ReadWrite & ~Permission::Write,
}
```

Every member must have an explicit compile-time constant initializer whose type matches either the underlying integer type or the `enum` itself. Member initializers may reference other members regardless of declaration order; missing initializers or direct/indirect cyclic dependencies are compile-time errors.

Values of the same `enum` type support equality (`==`, `!=`) and bitwise operators (`|`, `&`, `^`, `~`). Bitwise operations operate over the full bit width of the underlying integer and preserve the `enum` type. Arithmetic, shifts, ordered comparisons, and implicit mixing with other types are forbidden.

#### Fixed-Size Arrays (`Array$[T, N]`)

Fixed-size arrays are represented by the `core` generic builtin nominal type `Array$[T, N: usize]` (`require (N >= 1u)`), storing `N` contiguous elements of complete type `T`, where `N` is a compile-time `usize` constant strictly greater than zero. As a nominal `core` type, `Array$[T, N]` supports builtin indexing `[]`, positional composite literals `Array$[T, N]{ ... }`, `@filled` construction, and associated constants and functions (`LEN`, `len`, `as_view`, `as_slice`, `equal`, `compare`, `hash`, `format`), and participates directly in receiver calls (`->`) and `require T::...` capability constraints.

```ae
let four_i32: Array$[i32, 4u] = Array$[i32, 4u]{ 1, 2, 3, 4 };
// Array$[i32, 0u]  // Invalid: violates require (N >= 1u)
// Array$[i32, 4]   // Invalid: length has type i32 rather than usize
```

### Reference Types

Both data references and function references are complete value types and do not convert implicitly to one another.

- **Data references**: Address values qualified by a target type and a static access permission:
  - `&T` — read and write access.
  - `&readonly T` — read-only access.
  - `&writeonly T` — write-only access.
  - `&noaccess T` — neither read nor write access.
  Target type and permission are static properties; `&readonly T` does not guarantee that the underlying memory cannot change through another alias, and every access remains governed by the storage model.
- **Function references**: Address values qualified by a function signature and calling convention. Data reference permission modifiers cannot qualify a function reference directly.
  - `&func(i32): i32` — default internal calling convention.
  - `&func(i32, i32) cdecl: i32` — `cdecl` calling convention.
  - `&func(u32) system` — `system` calling convention.
  - `&func(String): never` — takes a `String` and never returns normally.
  - `&readonly &func(i32): i32` — a read-only data reference pointing to an object that stores a `&func(i32): i32` function reference.

### Generic Types and Static Constraints

`struct` (including incomplete `struct`), `union`, and `variant` declarations may take generic parameters; `enum` may not. Generic parameters consist of type parameters (e.g., `T`) and constant parameters (e.g., `N: usize`, restricted to `usize`), which may be freely interleaved.

Within a generic type declaration, generic parameters may appear only in static constraints and in field or payload types (including nested array lengths and generic arguments). Declaration annotations and `variant` tag types must not depend on the declaration's generic parameters. Associated declarations inherit the enclosing type's generic parameters in scope.

Every use of a generic type must supply all generic arguments explicitly in declaration order; arguments are never inferred from context. Type arguments must be complete types, and constant arguments must be compile-time `usize` constants.

```ae
struct Buffer$[T, N: usize]
    require (N >= 1u && N <= 4096u)
{
    data: Array$[T, N],
}

func main() {
    let buffer: Buffer$[i32, 4u] = Buffer$[i32, 4u]{
        data = Array$[i32, 4u]{ 0, 1, 2, 3 },
    };
}
```

#### Static Constraints

Only generic types, generic functions, and associated functions of generic types (even when the associated function declares no additional generic parameters of its own) may attach `require (condition)` clauses; `require` on any other non-generic declaration is a compile-time error. A constraint condition may reference in-scope generic parameters and must evaluate at compile time to the `bool` value `true`. Every constraint must hold; failure to evaluate or evaluating to `false` is a compile-time error.

At definition time, the compiler validates names, types, and constant-expression well-formedness, and evaluates conditions that do not depend on generic parameters. Dependent conditions are evaluated at instantiation time. Even referencing a concrete generic type through a pointer (`&Buffer$[T, N]`) requires its static constraints to be satisfied. Associated declarations inherit their owner type's constraints without restating them.

Static constraints solely validate arguments: they do not refine types, grant operations, or participate in specialization, overload resolution, or conditional compilation. Operations required on type parameters must be declared via capability constraints (see [Capability Constraints](#capability-constraints)).

```ae
variant Number$[T]: u8
    require (@is_type(T, i32, u32, f32))
{
    None,
    Value: T,
}
```

### Type Identity, Completeness, and Compatibility

#### Type Identity and Equality

Primitive types, `Array$[T, N]`, SIMD primitive types (`Simd$[T, N]`, `SimdMask$[T, N]`), `struct`, `union`, `enum`, and `variant` are nominal types. A nominal declaration's identity is determined by its owning project and its full project-internal qualified name; reaching the same declaration through different dependency keys or paths does not alter its identity.

Data references and function references are structural types compared recursively by their components.

Two types are identical if and only if:

- **Nominal types**: They refer to the same declaration in the same project; for generic instantiations (including `Array$[T, N]`, `Simd$[T, N]`, and `SimdMask$[T, N]`), corresponding type arguments are identical and corresponding constant arguments evaluate to equal values.
- **Data references**: Permissions match and target types are identical.
- **Function references**: Calling conventions match, parameter counts and corresponding parameter types are identical, and return forms match (all omitted, all `never`, or identical return types).

Identical memory layouts never imply type equality.

#### Type Completeness and Well-Formed Layouts

Every complete value type has a finite, non-zero size (there are no zero-sized types). Value bindings, fields, payloads, array elements, generic type arguments, function and function-reference parameters and return values, and storage creation all require complete types (checks that depend on concrete generic arguments are deferred to instantiation).

By-value containment across `struct`, `union`, `variant`, and `Array` must be acyclic. Data references do not require a complete target type, so recursive structures are formed through references:

```ae
struct Node { next: &Node }
variant Tree: u8 { Empty, Child: &Tree }
// struct Cycle { next: Cycle }  // Compile error: cyclic by-value containment
```

**Recursive Generic Instantiation**: While expanding field or payload types, if a direct or indirect recursive path re-instantiates the same generic declaration, its arguments must match the earlier instantiation along that path (identical type arguments and equal constant values); otherwise compilation fails. This restriction also applies through references. Finite explicit nesting at a use site is permitted:

```ae
struct Box$[T] { value: T }
struct ListNode$[T] { next: &ListNode$[T] }

struct PairBox { item: Box$[Box$[i32]] }  // Valid: finite nesting at use site
// struct Grow$[T] { next: &Grow$[&T] }   // Compile error: recursive instantiation alters T to &T
```

#### Type Compatibility

Type matching requires exact identity by default. No implicit conversions exist between numeric types, between integers and `bool` or `enum`, or between arrays and slices, and no implicit wrapping occurs.

The sole implicit compatibility rule is **outermost permission narrowing** on data references: when target types are identical and the expected permission is a subset of the source permission, read and/or write permission may be shed (`&T` → `&readonly T`, `&writeonly T`, or `&noaccess T`; `&readonly T` or `&writeonly T` → `&noaccess T`). `&readonly T` and `&writeonly T` do not convert implicitly to one another. Narrowing is resolved statically with zero runtime cost and unchanged address representation.

```ae
func main() {
    let rw: &i32 = var 0;
    let ro: &readonly i32 = rw;
    let wo: &writeonly i32 = rw;
    let na1: &noaccess i32 = ro;
    let na2: &noaccess i32 = wo;
}
```

Outermost permission narrowing applies only to binding initializers, the right-hand side of `set`, function call arguments, `return` values, and composite literal field, element, and payload initializers.

Permissions never narrow recursively beneath an outer reference or inside an existing aggregate value. Generic type arguments, function reference signatures, and `require` signatures require exact identity (for example, `Array$[&i32, 2u]` does not convert to `Array$[&readonly i32, 2u]`, and `& &i32` does not convert to `& &readonly i32`).

### Memory Layout

#### Size, Alignment, and Layout Queries

Every complete type has a deterministic size and alignment, measured in 8-bit bytes:

- **Size**: Total byte count required to store an object of the type, including padding.
- **Alignment**: Power-of-two positive integer that every valid object address must be a multiple of.
- **Offset**: Byte distance from the start of an enclosing object to the start of a subobject.

A type's size is always a multiple of its alignment. No complete type may exceed `isize::MAX` bytes on the target platform; exceeding this limit during layout computation or rounding up is a compile-time error. Below, $\operatorname{up}(x, a)$ denotes the smallest multiple of $a$ greater than or equal to $x$.

Layout is determined by the active build target and its ABI. Multi-byte integers, floats, references, and `variant` tags use target endianness. Compile-time layout parameters are queried via `@sizeof(T)`, `@alignof(T)`, and `@offsetof(T, field)` (see [Type and Layout Queries](#type-and-layout-queries)).

#### Primitive, Reference, and SIMD Layouts

| Type | Size (Bytes) | Alignment |
| --- | --- | --- |
| `bool` | 1 | 1 |
| `u8`, `i8` | 1 | 1 |
| `u16`, `i16` | 2 | Target ABI |
| `u32`, `i32`, `f32` | 4 | Target ABI |
| `u64`, `i64`, `f64` | 8 | Target ABI |
| `usize`, `isize` | Target pointer width | Target ABI |
| Data references, function references | Target pointer width | Target pointer alignment |
| `Simd$[T, N]`, `SimdMask$[T, N]` | `@sizeof(T) * N` (16, 32, or 64) | `@sizeof(T) * N` (natural vector alignment) |

Alignment need not equal size (for example, on some 32-bit targets `u64` has size 8 and alignment 4). Data reference layout is independent of target type and permission; function reference layout is independent of signature and calling convention.

#### Composite Layouts

- **`struct`**: Fields are laid out strictly in declaration order without reordering. Starting at offset `0`, each field aligns the running offset up to its field alignment to obtain its start offset, then advances by its size; after the final field, the total is rounded up to the overall alignment. Natural alignment is the maximum alignment across all fields.

  ```ae
  struct Data { a: u8, b: u32, c: u16 }
  ```

  Assuming target alignments of `1`, `4`, and `2` for `u8`, `u32`, and `u16`: `a` sits at offset `0` (size 1), padding at `1` (size 3), `b` at `4` (size 4), `c` at `8` (size 2), and trailing padding at `10` (size 2), yielding `@sizeof(Data) == 12u`, `@alignof(Data) == 4u`, `@offsetof(Data, b) == 4u`, and `@offsetof(Data, c) == 8u`.

- **`union`**: Every field starts at offset `0`. Natural alignment is the maximum alignment across all fields; overall size is the maximum field size rounded up to the final alignment.

- **`variant`**: The discriminant tag resides unconditionally at offset `0` with the size and alignment of its tag type. Implementations must not omit the tag, narrow it, or exploit invalid payload bit patterns (niches) to encode the tag. All payload-bearing cases share a single payload region whose natural alignment $P$ is the maximum payload alignment and whose capacity $B$ is the maximum payload size ($P = 1, B = 0$ if no case carries a payload). Letting $S$ and $A$ be the tag's size and alignment:
  - Payload region offset: $\operatorname{up}(S, P)$
  - Overall alignment: $\max(A, P)$
  - Overall size: $\operatorname{up}(\operatorname{up}(S, P) + B, \max(A, P))$
  Every case shares the same overall layout regardless of which case is active. For example, for `variant Value: u8 { Empty, Number: i32, Byte: u8 }` with 4-byte `i32` alignment: tag offset `0`, payload offset `4`, payload capacity `4`, overall size `8`, alignment `4`.

- **`enum`**: Size, alignment, and representation match the underlying integer type regardless of member count or values.

- **`Array$[T, N]`**: Elements are stored contiguously in index order with no extra inter-element padding. Alignment is `@alignof(T)`, size is `N * @sizeof(T)`, and element `i` starts at offset `i * @sizeof(T)`. Any trailing padding of `T` is included in `@sizeof(T)`.

#### Explicit Alignment (`@align(N)`)

`@align(N)` sets a minimum overall alignment for a complete `struct` or `union`. `N` must be a compile-time `usize` power of two satisfying $1 \leq N \leq 2^{29}$, evaluated at the declaration site without depending on the declaration's generic parameters.

Final alignment is $\max(\text{natural alignment}, N)$. `@align(N)` never lowers natural alignment and does not alter field alignments or field offsets; overall size is rounded up to the final alignment. All instantiations of a generic type share the same minimum explicit alignment, though their final alignment may still increase with field types.

```ae
@align(16u)
struct Aligned {
    value: u32,
}
// With 4-byte u32 alignment: @sizeof(Aligned) == 16u, @alignof(Aligned) == 16u, @offsetof(Aligned, value) == 0u
```

Object file formats impose distinct maximum alignment ceilings: `4096` on Windows PE, `32768` on macOS Mach-O, and $2^{29}$ on Linux ELF; portable code should stay within `4096`. If the target or object format cannot satisfy the final alignment, the compiler must emit a compile-time error and must not silently downgrade the alignment.

#### Padding Bytes

A layout may include internal padding (between adjacent fields, or between a `variant` tag and its payload region) and trailing padding (following the last field, largest field, or payload region so size is a multiple of alignment). Padding bytes contribute to `@sizeof(T)` but are not part of a type's logical value. Inactive `variant` payload bytes and unselected `union` regions are shared storage rather than layout padding.

### Valid and All-Zero Representations

The object representation of a complete type `T` consists of `@sizeof(T)` contiguous bytes. A bit pattern encoding a legal value of `T` is a **valid representation** of `T`. Validity is type-specific; padding bytes do not participate in validity checks.

#### Primitive and Reference Types

| Type | Valid Representations |
| --- | --- |
| Integer types | All bit patterns |
| `f32`, `f64` | All bit patterns, including subnormals, `±0.0`, infinities, and NaNs |
| `bool` | Strictly `0x00` (`false`) and `0x01` (`true`) |
| Data and function references | All bit patterns (validity does not guarantee dereferenceability or callability) |
| `Simd$[T, N]` | All bit patterns |
| `SimdMask$[T, N]` | Every lane must be all-zeros (`false`) or all-ones (`true`) |

#### Composite Types

- **`struct`**: Every field must hold a valid representation of its type.
- **`variant`**: The tag must identify a declared case; if that case has a payload, its payload bytes must form a valid representation of the payload type. Inactive payload bytes are ignored.
- **`enum`**: All bit patterns of the underlying integer type are valid, whether or not a named member matches.
- **`union`**: All bit patterns are valid for the `union` as a whole without requiring any field to be valid; reading a field requires that field's bytes to be valid for that field's type.
- **Fixed array `Array$[T, N]`**: Every element must hold a valid representation of `T`.

```ae
union Data { raw: u8, flag: bool }
let DATA: Data = Data{ raw = 2u8 };
// DATA as a whole and DATA.raw are valid; DATA.flag is not a valid bool
```

#### All-Zero Representation

aelang guarantees that the all-zero bit pattern is a valid representation for **every complete value type** (though it need not satisfy user-defined domain invariants or API preconditions):

| Type | Value Represented by All-Zero Bytes |
| --- | --- |
| Integer types | `0` |
| `f32`, `f64` | `+0.0` |
| `bool` | `false` |
| Data and function references | Null address |
| `struct` | Every field in its all-zero representation |
| `variant` | First declared case, with its payload (if any) in its all-zero representation |
| `enum` | Underlying integer value `0` |
| `union` | Any field may be read in its all-zero representation |
| Fixed array `Array$[T, N]` | Every element in its all-zero representation |
| `Simd$[T, N]` | Every lane zero (`+0.0` for floats) |
| `SimdMask$[T, N]` | Every lane `false` (all-zero bit pattern) |

#### Validity vs. Determinism

Representation validity and bit-pattern determinism are orthogonal: a definite bit pattern need not be valid (e.g., `0x02` for `bool`), an unspecified bit pattern is not necessarily invalid (e.g., any byte for `u8`), and a definite logical value does not require every storage byte to be initialized (e.g., padding bytes in a `struct`).

---

## 6. Projects, Namespaces, and Scopes

### Projects and Semantic Inputs

Project identity, build roles, test mode, and source selection are governed by `project.ae.toml`. A project has no intrinsic language-level name. Semantic analysis operates on the active build target, build mode (`debug` or `release`), build kind (normal or test), each project's selected source files and their logical relative paths, the resolved direct-dependency map, active embedded resources, active external native library mappings, and the toolchain-provided `core` library.

If a project is reachable through multiple dependency paths, all paths share its declarations. Dependency keys do not affect the identity of types, function instantiations, or objects. Conversely, if two distinct projects select the same physical source file, their declarations remain completely independent.

### Namespaces

#### Project Sources

Production sources and test sources each take their configured source directory as their logical root. The relative parent-directory chain of each selected file defines its namespace. Files directly under the source root belong to the root namespace; file names and host directory prefixes do not participate in qualification. Directories containing no selected source files introduce no namespace.

Within the same project, files sharing the same logical parent directory share a namespace. In a test build, selected production and test sources follow the same name-uniqueness, visibility, and associated-declaration rules.

```text
src/
├── main.ae                  # Root namespace
└── geometry/
    ├── point.ae             # geometry
    └── space/
        └── ray.ae           # geometry::space
tests/
└── geometry/
    └── point_test.ae        # geometry
```

#### Direct Dependencies

Each active direct dependency key introduces an entry in the current project's root namespace pointing to the target project's root namespace. Dependency keys take effect only inside the declaring project and never implicitly import declarations from the dependency.

A dependency key may appear only as the first segment of a qualified path. Once inside the dependency project, paths traverse only that project's own namespaces and public declarations — neither the dependency's own dependency keys nor its mounted `core` names are accessible through it.

#### Core Library Mounting

The toolchain mounts all public declarations of `core` into every other project's root namespace preserving `core`'s hierarchy, without requiring an explicit dependency declaration and without introducing a `core::` prefix. Only `core` sub-namespaces containing public declarations (directly or in descendants) are mounted.

Root-level declarations, root-level sub-namespaces, active direct dependency keys, and mounted `core` root names within a project must be pairwise distinct; identically named namespaces are never merged. For example, if `core` mounts a top-level type or sub-namespace, a project must not introduce a root declaration, root sub-namespace, or dependency key with the same name.

### Scopes, Name Resolution, and Shadowing

#### Scopes and Forward References

Generic parameters are visible wherever the enclosing declaration permits them. Associated declarations introduce the owner type's generic parameters first, followed by the function's own generic parameters. Function parameters share the outermost lexical scope of the function body. Nested blocks, branch blocks, loop bodies, and `defer` bodies each introduce a child scope.

Namespace-level declarations and type-associated declarations support forward references throughout their visibility domain, independent of file order, declaration order, or analysis order. Local bindings take effect only after their declaration completes and do not support forward references. Type layouts, compile-time evaluation, and generic instantiation remain subject to their respective dependency rules.

#### Name Resolution

An unqualified name (not immediately followed by `::`) is looked up in the following order, stopping at the first match:

1. Enclosing lexical scopes from innermost to outermost (local bindings, function parameters, generic parameters).
2. Direct declarations in the current namespace.
3. Project root declarations, root sub-namespaces, active direct dependency keys, and mounted `core` root names (root declarations already searched in step 2 are not searched twice).

The leading segment of a `::`-qualified path can resolve only to a path container (a namespace, an active direct dependency key, a nominal type, or a generic type parameter). Because local bindings inside function bodies (local `let`, function parameters, `match` bindings) occupy syntactic positions disjoint from path containers, leading-segment lookup skips local bindings and searches in order:

1. Generic parameters.
2. Direct declarations in the current namespace.
3. Project root declarations, root sub-namespaces, active direct dependency keys, and mounted `core` root names.

If none of these match and an identically named local binding exists, compilation fails because a value entity cannot serve as a path prefix.

Intermediate parent namespaces are never searched, and namespace paths always start from the project root rather than relatively. For instance, inside `geometry::space`, local `Ray` and root `Config` are accessible directly, whereas `Point` in the parent namespace requires `geometry::Point`; inside `geometry`, `Ray` requires `geometry::space::Ray`.

Once the leading segment resolves, remaining segments resolve step by step according to the current entity:

- **Namespace**: Looks up direct declarations or direct child namespaces. Namespaces cannot take generic arguments and cannot be used as types or values.
- **Nominal type**: May be followed by one member segment — an enum member, `variant` case, associated binding, or associated function. Fields are accessed with `.`. Associated declarations do not bring the owner type's members into unqualified lookup.
- **Type parameter**: Allows `::` access exclusively to associated functions declared in `require` capability constraints.
- **Functions, value bindings, and type members**: Valid only as the final segment of a path.

Only generic types and generic functions may carry generic arguments, which must be supplied in full. Failure of any segment to resolve uniquely, a kind mismatch, or insufficient visibility is a compile-time error; resolution never backtracks to other identically named entities and never disambiguates by call arguments, expected types, or file order.

#### Name Uniqueness and Shadowing

Types, functions, bindings, generic parameters, function parameters, direct child namespaces, and dependency entries share the ordinary namespace and must be unique within any given scope or namespace. Subject only to the local-binding/path-container separation rule below, no declaration may shadow an outer ordinary name that is directly visible without qualification at that location (including declarations in the current namespace, project root declarations, root sub-namespaces, active direct dependency keys, and mounted `core` root names).

**Local-Binding and Path-Container Separation**: Local bindings inside a function body (local `let`, function parameters, and `match` bindings) can never act as a `::` prefix, whereas root sub-namespaces and active direct dependency keys can appear only as `::` prefixes. Accordingly, they do not shadow one another and may coexist naturally within a function body. This exception applies exclusively to local bindings relative to root sub-namespaces and direct dependency keys. Shadowing remains strictly forbidden when:

- a local binding would shadow an outer local binding, function parameter, generic parameter, or ordinary declaration in the current or root namespace (functions, `let` bindings, nominal types, including mounted `core` types and constants); or
- a top-level declaration or generic parameter in a sub-namespace would shadow a root sub-namespace, direct dependency key, or any other root name.

Names that require qualification do not participate in shadowing checks. Direct subdirectory names of a non-root namespace participate only in sibling uniqueness within their parent namespace. For example, `geometry::Scalar` and `geometry::space::Scalar` may coexist, whereas root `Scalar` and `geometry::Scalar` may not.

```ae
// Assuming a project sub-namespace `config` (src/config/) or dependency key `config`
func load_port(): u32 {
    let config: config::Cfg = config::default();  // Valid: local binding vs. path container
    return config.port;
}

func choose(flag: bool): i32 {
    if (flag) {
        let n: i32 = 1;
        // let flag: bool = false;  // Compile error: shadows parameter `flag`
        return n;
    }
    let n: i32 = 2;  // Valid: prior `n` is out of scope
    return n;
}
```

Every nominal type owns an independent member namespace. Fields, enum members, `variant` cases, associated bindings, and associated functions must be unique within their type and do not participate in ordinary-name shadowing checks.

### Visibility and Cross-Project Interfaces

`@internal` declarations are visible only within their owning project; `@public` declarations are accessible across project boundaries. Visibility neither introduces name paths nor governs external linker symbol import/export.

- Namespace-level declarations and associated declarations default to `@internal`.
- `struct` and `union` fields inherit their enclosing type's visibility by default and may specify visibility explicitly. A field or associated declaration must not be more visible than its enclosing type.
- `enum` members and `variant` cases inherit their enclosing type's visibility and must not carry separate visibility annotations.

#### Types in Public Interfaces

Every nominal type named explicitly in the parameter types, return type, or capability-constraint signatures of a `@public` function, in the static constraints of a `@public` type or function, in the type of a `@public` binding or field, or in the payload of a `@public` `variant` case must be visible at the declaration site and must itself be `@public`.

This check recurses through reference targets, function-reference signatures, array elements, and generic type arguments, stopping at nominal types without inspecting their bodies. Generic parameters are validated at the declaration site without requiring callers' concrete type arguments to be `@public`. Internal constants used to compute layouts, array lengths, or generic constant arguments need not be `@public`.

```ae
let SIZE: usize = 16u;
struct State { value: i32 }

@public
struct Context {
    data: Array$[u8, SIZE],
    @internal state: State,  // Omitting @internal would leak internal type State (compile error)
}
```

#### Direct Dependency Requirement for Cross-Project Types

Both explicitly naming and using a nominal type from another project require a direct dependency or a mounted `core` path. Within any project's source code, whenever a type annotation, evaluated expression type, called function/method signature, or `match` payload binding contains a nominal type from another project (checked recursively through references, function reference signatures, array elements, and generic type arguments, without expanding internal or unaccessed fields of structs/unions), that originating project must be `core`, the current project itself, or an active direct `[dependency]` of the current project; otherwise compilation fails rather than allowing implicit transitive type coupling.

```ae
// `app` depends only on `service`; `service` depends on `model`.
// `service::create()` returns public type `model::Item`.
func example() {
    // let item = service::create(); // Compile error: `app` does not directly depend on `model`
    // Adding `{ key = "m2", ... }` pointing to `model` in `app`'s [dependency] allows calling
    // `service::create()` and explicitly naming `m2::Item`.
}
```

Using a direct dependency's own public types (even if they hold `@internal` fields or unaccessed fields from a third project) or calling functions whose signatures do not expose third-party types does not require depending on that third project. When instantiating a generic across projects, concrete type arguments supplied for type parameters are checked against the call site's project rather than requiring the generic definition's project to depend on the caller's types.

Cross-project code must not access `@internal` fields by name or query them with `@offsetof`. Constructing a `struct` literal requires all fields to be visible; constructing a `union` literal requires only the selected field to be visible. Field visibility does not restrict whole-value copying, parameter passing, returning, writing, forming whole-object references, or applying `@sizeof`, `@alignof`, `@zeroed`, and eligible `@bitcast` operations to visible complete types.

Declarations referenced directly inside a generic definition are checked for visibility in the defining project. Concrete associated functions satisfying `require` capability constraints are checked for visibility in the project containing the source code that explicitly writes the generic call or reference; reusing an existing instantiation never bypasses the use-site visibility check.

---

## 7. Declarations and Generics

### Source Files and Top-Level Declarations

```ebnf
Program = { Decl } .
Decl    = StructDecl | UnionDecl | VariantDecl | EnumDecl | LetDecl | FuncDecl .
```

Top-level declarations comprise type declarations, bindings, and functions. Both `let` bindings and functions may be declared either directly in a namespace or associated with a type.

### Type-Associated Declarations

```ebnf
Associated = identifier [ "$[" identifier { "," identifier } "]" ] .
```

Associated functions and associated bindings must reside in the same `.ae` file as their owner type declaration. The owner type may be a `struct` (including an incomplete `struct`), `union`, `enum`, or `variant`; associated declarations on primitive types are reserved exclusively for `core`.

When the owner type is generic, each associated declaration must list all of the owner type's generic parameter names in their original order, without repeating `: usize` on constant parameters. This list binds the original parameters without introducing new ones and must not rename, reorder, or specialize them. Non-generic owner types must not include such a list.

### Function Declarations, Signatures, and Calling Conventions

```ebnf
FuncDecl          = [ Annotations ] "func" [ Associated "::" ] identifier [ GenericParameterList ]
                    CallParameterList [ CallConv ] [ ":" ( Type | "never" ) ] { RequireClause }
                    ( ";" | BlockStmt ) .
CallParameterList = "(" [ CallParameter { "," CallParameter } ] ")" .
CallParameter     = [ Annotations ] identifier ":" Type .
CallConv          = identifier .
```

After `func`, an identifier optionally followed by `$[...]` parses as `Associated` if and only if immediately followed by `::`; otherwise it parses as the function's own name and `GenericParameterList`.

Parameters are immutable value bindings sharing the outermost lexical scope of the function body. Parameter and return types must be complete value types. Only `@import` and trusted `@intrinsic` functions must omit their body (`;`); all other functions must provide a body, and bodyless declarations cannot serve as forward declarations. Direct and mutual recursion are allowed without guaranteed tail-call elimination. Function overloading, default arguments, native variadic functions, closures, and environment capture are not supported.

#### Signatures and Calling Conventions

A function signature consists of its calling convention, ordered parameter types, and return form; parameter names do not affect signature equality. Three return forms exist and never convert implicitly:

- Omitted return type: returns normally without producing a value.
- `: T`: returns a value of complete type `T`.
- `: never`: control flow never returns normally to the caller (the function terminates or runs indefinitely).

Omitting `CallConv` selects the internal calling convention. An explicit `CallConv` is matched case-sensitively as either `cdecl` or `system` without ordinary name lookup:

- `cdecl`: the target platform's standard C ABI.
- `system`: the platform's system API calling convention — `stdcall` (callee stack cleanup) on 32-bit x86 Windows, and the standard C ABI on all other targets. `system` does not emit a raw kernel syscall instruction.

Distinct calling conventions produce distinct function-reference types even when they lower to the same ABI on a given target:

```ae
func add(a: i32, b: i32): i32 { return a + b; }
func c_add(a: i32, b: i32) cdecl: i32 { return a + b; }

func example() {
    let f: &func(i32, i32): i32 = add;
    let g: &func(i32, i32) cdecl: i32 = c_add;
    // let h: &func(i32, i32): i32 = c_add;  // Compile error: mismatched calling convention
}
```

#### Function Entry Addresses

Within an executable image, a given concrete function instantiation has a stable, non-zero entry address. Distinct functions or distinct generic instantiations may share an address; function references compare raw addresses only and must not be used to infer declaration identity. The address of an `@import` function is determined at link time. Trusted `@intrinsic` functions can satisfy capability constraints and must provide a callable entry point when converted to a function reference. Calling an `@entry` function directly executes it as an ordinary function without triggering program startup or shutdown.

#### Return Completeness and `: never` Protection

A function with an omitted return type may fall off the end of its body. A function declaring `: T` must not have a normal successor at the end of its body (see [Normal Successors and Reachability](#normal-successors-and-reachability)).

A `: never` function must not contain any `return` statement, even if unreachable. If execution reaches the end of a `: never` function body, a `trap` is triggered immediately before exiting the outermost block (without running pending `defer` blocks); neither an infinite-loop proof nor an explicit trailing `trap` is required.

```ae
func run(): never {
    while (true) {
        process();
    }
}

func read_or_fail(ok: bool, fail: &func(String): never): i32 {
    if (ok) {
        return 1;
    }
    fail("read failed");
}
```

Callers determine normal successors strictly from the callee's signature rather than inspecting its body. Whenever a direct or indirect call to a `: never` function unexpectedly returns, the call site must immediately trigger a `trap` in both `debug` and `release` modes (without altering the rules for invalid addresses or mismatched signatures).

### Generic Functions and Capability Constraints

```ebnf
GenericParameterList = "$[" GenericParameter { "," GenericParameter } "]" .
GenericParameter     = [ Annotations ] identifier [ ":" Type ] .

RequireClause        = StaticRequire | CapabilityRequire .
StaticRequire        = "require" "(" Expr ")" .
CapabilityRequire    = "require" identifier "::" identifier "(" [ Type { "," Type } ] ")"
                       [ CallConv ] [ ":" ( Type | "never" ) ] .
```

#### Generic Parameters and Arguments

Both namespace-level and associated functions may declare generic parameters (interleaved type parameters and `usize` constant parameters, with the same argument rules as [Generic Types and Static Constraints](#generic-types-and-static-constraints)). Every call or function-reference expression must supply all generic arguments explicitly in declaration order without inference.

Associated functions introduce the owner type's generic parameters before their own; the function's parameters must not shadow the owner type's parameters. An associated function of a generic type may reference the owner's generic parameters throughout its signature, constraints, and body even if it declares no generic parameters of its own. `@entry`, `@import`, and `@export` are restricted to non-generic namespace-level functions.

```ae
struct Box$[T] { value: T }

func Box$[T]::get(box: Box$[T]): T {
    return box.value;
}

func Box$[T]::map$[U](box: Box$[T], f: &func(T): U): Box$[U] {
    return Box$[U]{ value = f(box.value) };
}

func positive(x: i32): bool { return x > 0; }

func example() {
    let box: Box$[i32] = Box$[i32]{ value = 1 };
    let get: &func(Box$[i32]): i32 = Box$[i32]::get;
    let result: Box$[bool] = Box$[i32]::map$[bool](box, positive);
}
```

#### Capability Constraints

By default, an unconstrained type parameter `T` supports only same-type copying, parameter passing, returning, explicit storage creation, and layout queries (`@sizeof`, `@alignof`). Arithmetic, bitwise operations, comparisons, field access, and concrete `variant` matching cannot be performed directly on values of unknown type `T` (visible fields of known surrounding structures, such as `box.value` above, remain accessible).

A function may attach `require T::name(...)` clauses for any in-scope type parameter to declare required associated functions, freely interleaved with static constraints. Capability signatures may reference in-scope type and constant parameters; duplicate capability names on the same type parameter are disallowed.

```ae
func add$[T](a: T, b: T): T
    require (@is_type(T, u8, u16, u32, u64))
    require T::add(T, T): T
{
    return T::add(a, b);  // Direct `a + b` remains invalid
}
```

Only explicitly declared capabilities may be accessed via `T::name` (either called directly or taken as a function reference). Forwarding `T` to another generic function requires explicitly declaring every capability required by that callee; capabilities are never inferred or propagated implicitly.

```ae
func equal$[T](a: T, b: T): bool
    require T::eq(T, T): bool
{
    return T::eq(a, b);
}

func get_eq$[T](): &func(T, T): bool
    require T::eq(T, T): bool
{
    return T::eq;
}

func compare$[T](a: T, b: T): bool
    require T::eq(T, T): bool
{
    return equal$[T](a, b);  // Omitting `require T::eq` fails at definition time
}
```

At an instantiation site, the concrete type must expose a matching associated function visible in the project containing the source that explicitly writes the generic call or reference (visibility does not tunnel up to outer caller projects). When a generic function forwards one of its own declared capabilities unchanged along a type parameter to another generic function, visibility is inherited from the outer instantiation site rather than re-checked in the forwarding generic's defining project. The target associated function must not itself declare generic parameters (though it may belong to a generic type), and after substitution its signature must match the constraint signature with exact type identity (no permission narrowing, implicit conversion, or automatic wrapping).

Lookup considers only the identically named associated function on the concrete type; any constraints on that target function are verified recursively under the same rules. Cyclic capability proofs at definition or instantiation time are compile-time errors.

#### Two-Phase Checking and On-Demand Instantiation

- **Definition phase**: All rules independent of concrete arguments are checked even if a generic function is never instantiated. Direct references inside the body check visibility in the defining project; capability requirements of callees are checked against declared capabilities or known owner-type associated functions. When comparing types or capability signatures, non-dependent components (nominal types, permissions, calling conventions, and concrete constants) must match immediately; positions involving dependent constant expressions must match structurally and are checked by evaluated value at instantiation.
- **Instantiation phase**: After substituting concrete arguments, all argument-dependent types, layouts, constant evaluations, static constraints, capability constraints, C ABI rules, and target lock-free atomic widths are verified. Dependent constant expressions are compared by evaluated value without requiring algebraic equivalence proofs at definition time. Callers forwarding generic arguments need not restate the callee's static constraints or prove implication.

```ae
func positive$[N: usize](): usize
    require (N >= 1u)
{
    return N;
}

func forward$[N: usize](): usize {
    return positive$[N]();  // forward$[4u]() succeeds; forward$[0u]() fails at instantiation
}

func copy$[N: usize](a: Array$[u8, N + 1u]): Array$[u8, 1u + N] {
    return a;  // Valid: lengths compare equal after instantiation
}
```

A function instantiation is identified by the original declaration, its owner type instantiation (if any), and its concrete generic arguments (by type identity and evaluated constant value). Functions instantiate on demand when called or referenced; instantiating a generic type does not instantiate its associated functions. Every use site must satisfy visibility and all constraints even if an identical instantiation already exists. Recursive calls to the same instantiation reuse it; unboundedly diverging instantiations fail compilation upon reaching implementation limits.

### Top-Level and Associated Bindings

```ebnf
LetDecl = [ Annotations ] "let" [ Associated "::" ] identifier ":" Type [ "=" Expr ] ";" .
```

Top-level `let` declarations require an explicit type annotation and introduce immutable value bindings. Only `@import` and trusted `@intrinsic` bindings must omit an initializer; all other top-level bindings must provide an initializer obeying [Compile-Time Evaluation](#11-compile-time-evaluation) or [Explicit Storage Creation](#explicit-storage-creation-var-and-storage-duration-annotations). An ordinary binding creates no addressable storage.

Namespace-level bindings belong to their enclosing namespace. Associated bindings belong to their owner type's member namespace, are accessed via `Type::NAME` (never via `.` on an instance), and instantiate on demand per owner type instantiation without automatic instantiation when the owner type is instantiated.

```ae
struct Buffer$[T, N: usize] {
    data: Array$[T, N],
}

let Buffer$[T, N]::LENGTH: usize = N;
@static
let Buffer$[T, N]::COUNT: &u32 = var 0u32;
// Buffer$[i32, 4u]::LENGTH and Buffer$[u32, 4u]::LENGTH both equal 4u,
// while their COUNT bindings refer to distinct static objects.
```

---

## 8. Expressions

### Precedence and Associativity

Expressions follow the precedence hierarchy below, ordered from highest (1) to lowest (14):

| Level | Operators / Forms | Associativity |
| --- | --- | --- |
| 1 | Literals, name paths, builtin expressions, parenthesized expressions | — |
| 2 | `.field`, `->method[$[...]] (args)`, `[index]`, `(args)` | Left |
| 3 | `-`, `!`, `~`, `*` (dereference) | Right |
| 4 | `is` | Left |
| 5 | `*`, `/`, `%` | Left |
| 6 | `+`, `-` | Left |
| 7 | `<<`, `>>` | Left |
| 8 | `&` | Left |
| 9 | `^` | Left |
| 10 | `\|` | Left |
| 11 | `==`, `!=`, `<`, `>`, `<=`, `>=` | Non-associative |
| 12 | `&&` | Left |
| 13 | `\|\|` | Left |
| 14 | `var expr` | Right |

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
VariantExpr        = UnaryExpr { "is" "::" identifier } .
UnaryExpr          = ( "-" | "!" | "~" | "*" ) UnaryExpr | PostfixExpr .

PostfixExpr        = PrimaryExpr { PostfixDot | PostfixMethodCall | PostfixCall | PostfixIndex } .
PostfixDot         = "." identifier .
PostfixMethodCall  = "->" NameSegment "(" [ Expr { "," Expr } ] ")" .
PostfixIndex       = "[" Expr "]" .
PostfixCall        = "(" [ Expr { "," Expr } ] ")" .

PrimaryExpr        = LitExpr | Named | BuiltinExpr | "(" Expr ")" .
```

Accordingly, `*p is ::Value` groups as `(*p) is ::Value`; `*list->at(0u)` groups as `*(list->at(0u))`; calling a method on a dereferenced result requires parentheses, e.g. `(*p)->add(1)`. Because `var` has the lowest precedence, `var a + b` groups as `var (a + b)`.

### Evaluation Rules

A value expression yields a typed value whose type is determined strictly bottom-up from its structure and referenced declarations — never inferred backward from bindings, parameters, or return types. Passing a value to a receiving site checks [Type Compatibility](#type-compatibility).

Name expressions evaluate to a binding's value, an `enum` member value, a payloadless `variant` case value, or a concrete function reference. Obtaining a reference does not read its target. Types and namespaces are not values.

Calls to functions with an omitted return type or `: never` produce no value and may appear only as standalone expression statements. Ignoring outer grouping parentheses, an expression statement must be either a function call or a receiver method call; any returned value may be discarded.

#### Grouping and Evaluation Order

Parentheses `(e)` preserve the type, value, and side effects of `e` (both `f();` and `(f());` are valid call statements; type-argument syntax restrictions still apply as specified).

Evaluated operands are evaluated strictly left-to-right in source order, once each. A function call evaluates the callee expression first, then arguments from left to right, and finally enters the function body. If any step fails to complete normally, subsequent steps are not evaluated. For example, `a() + b() * c()` calls `a`, then `b`, then `c`, before performing multiplication and addition.

#### Short-Circuit Evaluation

`&&` returns `false` without evaluating its right operand if the left operand is `false`; `||` returns `true` without evaluating its right operand if the left operand is `true`; otherwise the right operand is evaluated and returned.

Short-circuiting applies at both compile time and runtime. Skipping evaluation never exempts the right operand from name resolution, type checking, static dependency checks, or enclosing constant-expression well-formedness rules.

#### Evaluation Failures

The following checks occur when the corresponding operation executes. Failing during required compile-time evaluation is a compile-time error; failing at runtime triggers a `trap` in both `debug` and `release` modes:

| Operation | Failure Condition |
| --- | --- |
| Integer `/` and `%` | Divisor is zero |
| Signed integer `/` and `%` | Dividend is the type's minimum value and divisor is `-1` |
| Fixed-array indexing | Index is greater than or equal to the array length |

Ordinary runtime expressions that can be statically deduced to fail these checks do not emit compile-time errors or warnings. Null reference accesses and calls are governed by [Null Reference Access](#null-reference-access).

```ae
let SKIP: bool = false && (1 / 0 == 0);      // Valid: division is not evaluated
// let BAD: bool = false && (1 + true == 0); // Compile error: right operand is ill-typed
```

### Composite Literals

```ebnf
LitExpr            = int_lit | float_lit | byte_lit | rune_lit | string_lit | CompositeLit .

CompositeLit       = Named "{" [ NamedElements | PositionalElements ] "}" .
NamedElements      = NamedElement { "," NamedElement } [ "," ] .
NamedElement       = identifier "=" Expr .
PositionalElements = Expr { "," Expr } [ "," ] .
```

In `PrimaryExpr`, a `Named` path followed immediately by `{` parses as `CompositeLit`; otherwise it parses as `Named`.

Composite literals must name the constructed type or variant case explicitly; empty lists and implicit zero-filling are disallowed. Initializers are evaluated left-to-right in source order and checked for type compatibility; named fields must be visible at the construction site.

| Target | Initializer Requirement |
| --- | --- |
| Complete `struct` | Every field by name, exactly once, in any order |
| `union` | Exactly one field by name |
| Fixed array `Array$[T, N]` | Exactly `N` positional elements |
| Payload-bearing `variant` case | Exactly one positional payload expression |

Payloadless `variant` cases evaluate directly by name without braces; payload-bearing case names cannot be used standalone as values or function references.

```ae
struct Point { x: i32, y: i32 }
variant Item: u8 { Empty, Number: i32 }

func example() {
    let p: Point = Point{ y = 2, x = 1 };
    let a: Array$[i32, 2u] = Array$[i32, 2u]{ p.x, p.y };
    let v: Item = Item::Number{ a[0u] };
    let e: Item = Item::Empty;
}
```

### Dereference, Member Access, and Indexing

Unary `*` performs a single read through a data reference and produces the referent value (subject to [Storage Access](#storage-access)).

Field access `e.field` applies to complete `struct` and `union` values and single-layer data references to them, provided `field` is visible at the use site. Indexing `e[i]` applies to `Array$[T, N]` values and single-layer data references to them, with `i` of type `usize`.

- **Value extraction**: If `e` is an aggregate value, the result is the field or element value (`union` reinterprets the shared bytes as the selected field's type).
- **Reference projection**: If `e` is a data reference, the result is a reference to the field or element inheriting the base reference's permission. Projection does not read target storage; `debug` mode checks that the base reference is non-null, while `release` mode performs no null check. For pointer bit width $W$, the projected address is $(\text{base} + \text{offset}) \bmod 2^W$.

Neither `.` nor `[]` performs automatic dereferencing. Multi-level references require explicit dereferencing of intermediate layers (e.g., `(*pp).x` for `pp: & &Point`).

```ae
struct Record { value: u32, valid: bool }

func read_value(p: &readonly Record): u32 {
    return *p.value;   // Reads only `value`; only `value` need be valid
}

func read_record(p: &readonly Record): u32 {
    return (*p).value; // Reads the entire `Record`; all fields must be valid
}
```

Indexing evaluates `e` first, then `i`. If `e` is a data reference, `debug` mode checks non-nullness of `e` before performing the bounds check; element extraction or reference projection occurs only after all checks pass. Multi-dimensional arrays check bounds at each level (e.g., `a[0u][3u]` on `Array$[Array$[i32, 3u], 2u]` traps at the second index).

### Function Calls and Receiver Method Calls

#### Function Calls

Referencing a concrete function produces a function reference value. Calling requires an expression of function-reference type without auto-dereferencing. Argument counts must match parameter counts positionally, with arguments and return values checked under [Type Compatibility](#type-compatibility) and passed via [Value Copying](#value-copying).

```ae
func run(f: &func(), p: &readonly &func()) {
    f();
    (*p)();
    // p();  // Compile error: `p` is a data reference to a function reference
}
```

Null function-reference calls follow [Null Reference Access](#null-reference-access). Calling a non-null invalid address or a target with an incompatible signature is undefined behavior.

#### Receiver Method Calls

Associated functions live in their owner type's member namespace and have no implicit `self`; operations on values or objects declare an explicit value or reference parameter. Associated functions may be invoked statically as `Type::func(args...)` or via the static postfix receiver syntax `e->method[$[FnArgs]](args...)`, never via `.`. Receiver calls obey five purely static rewrite rules:

1. Evaluate `e` as a value expression of type `E`, then strip all outer data-reference layers (`&`, `&readonly`, `&writeonly`, `&noaccess`) from `E` to obtain the underlying base type `B`. This stripping is strictly for compile-time lookup and performs neither dereferencing nor address-taking.
2. `B` must be a nominal type (including `Array$[T, N]`) or an in-scope generic type parameter; function references have no associated functions and cannot be receivers.
3. Look up an **associated function** `B::method` on `B` (if `B` is a type parameter, match an in-scope `require B::method(...)` capability constraint, with no function generic arguments). Enum members, `variant` cases, and associated `let` bindings cannot be invoked via `->`.
4. Rewrite statically to `B::method[$[FnArgs]](e, args...)`, checking `e` as-is against parameter `0` under normal [Type Compatibility](#type-compatibility) (only outermost permission narrowing applies — no auto-ref and no auto-deref). Evaluation proceeds left-to-right: `e` first, then `args...`.
5. Receiver calls are disallowed in compile-time constant expressions; they are valid as expression statements (including inside `defer`), discarding any return value or invoking void/`: never` functions.

```ae
struct Point { x: i32, y: i32 }

func Point::reset(p: &Point) {
    set p.x = 0;
    set p.y = 0;
}

func example() {
    let p: &Point = var Point{ x = 1, y = 2 };
    Point::reset(p);
    p->reset();  // Statically identical to Point::reset(p)
}
```

### Variant Case Testing (`is`)

The left operand of `is` must be a `variant` value (data references are not accepted and no auto-deref occurs; to test through `&readonly Variant`, write `*p is ::Case`). The right-hand `::Case` is resolved statically by name within that concrete `variant` type without value evaluation.

- `v is ::Case` returns `bool` indicating whether `Case` is the active variant case, without changing the operand's static type.

All `variant` payload extraction and reference projection is consolidated into the `match` statement (see [Conditional Branching and Variant Matching](#conditional-branching-if-and-variant-matching-match)); the language provides no expression-level `as` extraction operator.

### Arithmetic, Bitwise, Comparison, and Logical Operators

#### Integer Arithmetic and Bitwise Operations

Integer operations never perform integer promotion. Except for shifts, binary integer operators require identical operand types; arithmetic and bitwise operations yield the type of the left operand.

- `+`, binary `-`, `*`, and unary `-` wrap modulo $2^W$ for bit width $W$ using two's-complement representation for signed types. Unary `-` is valid only on signed integers and is rejected on unsigned integers (even for `0`).
- `/` and `%` perform the runtime/compile-time checks of [Evaluation Failures](#evaluation-failures) first; quotients truncate toward zero, and remainders are zero or carry the dividend's sign.
- `&`, `|`, `^`, and `~` operate bitwise across all $W$ bits.
- `<<` and `>>` require a `usize` right operand. For left operand width $W$ and shift amount $n$, the effective shift is $n \bmod W$. Left shifts zero-fill low bits; right shifts zero-fill high bits for unsigned integers and sign-extend for signed integers.

```ae
let A: u8 = 255u8 + 1u8;        // 0
let B: i32 = -7 / 3;            // -2
let C: i32 = -7 % 3;            // -1
let D: u32 = 1u32 << 32u;       // 1
let E: u32 = 1u32 << 33u;       // 2
// let BAD: i8 = -128i8 % -1i8; // Compile error: required compile-time evaluation failure
```

#### Floating-Point Arithmetic

Same-type `f32` or `f64` operands support binary `+`, `-`, `*`, and `/` (not `%`), yielding the same type. Unary `-` flips only the sign bit, leaving all other bits untouched.

At both compile time and runtime, every operation follows IEEE 754 semantics for its format, rounding each step to nearest, ties to even, preserving signed zeros and subnormals with gradual underflow. Implementations must not alter results via reassociation, implicit contraction into fused multiply-add, or excess intermediate precision.

Floating-point division by zero, overflow, underflow, and invalid operations yield the standard IEEE 754 results without trapping or failing compile-time evaluation. The sign and payload bits of a NaN produced by a binary floating-point operation are unspecified. Dynamic rounding modes and observable floating-point exception flags are not provided.

```ae
let A: f32 = 1.0f32 / -0.0f32;    // -Infinity
let B: f32 = 0.0f32 / 0.0f32;     // NaN
let C: f32 = 1e30f32 * 1e30f32;   // +Infinity
```

#### Comparison and Logical Operations

All comparison and logical operators yield `bool`, with no implicit truthiness conversions:

- Same-type integers support `==`, `!=`, `<`, `<=`, `>`, `>=` by numerical value.
- Same-type floats support all six comparisons by numerical value, with `+0.0 == -0.0`; if either operand is NaN, only `!=` yields `true` and all other comparisons yield `false`.
- `bool` supports only `!`, `&&`, `||`, `==`, and `!=`.
- Same-type `enum` values support `==` and `!=` by underlying integer value (bitwise operators are specified under [`enum`](#enum)).
- Data references with identical target types compare addresses via `==` and `!=` across any combination of permissions; function references compare via `==` and `!=` only when identically typed. Reference comparisons never read target storage, and references do not compare with integers or support pointer arithmetic operators.
- `Array$[T, N]`, `struct`, `union`, and `variant` have no builtin comparison operators.

---

## 9. Statements and Control Flow

### Statement Overview and Blocks

```ebnf
Stmt      = BlockStmt | LetStmt | SetStmt | IfStmt | MatchStmt | WhileStmt | DeferStmt
            | BreakStmt | ContinueStmt | ReturnStmt | ExprStmt .
BlockStmt = "{" { Stmt } "}" .
```

A block `{ ... }` introduces a lexical scope and executes its statements sequentially (empty blocks are valid). Each entry into a block creates independent local bindings and `defer` registrations.

Upon leaving a block normally or via `break`, `continue`, or `return`, all `defer` statements registered in that block execute in reverse registration (LIFO) order, followed by ending the lifetimes of that block's local objects. Exiting multiple nested blocks applies this sequence layer by layer from innermost to outermost.

### Local Bindings (`let`)

```ebnf
LetStmt = "let" identifier [ ":" Type ] "=" Expr ";" .
```

A local `let` introduces an immutable binding in the current scope, evaluating its initializer once. The type annotation `: Type` is optional:

- When annotated, the initializer's type must be compatible with `Type` (including outermost data-reference permission narrowing).
- When omitted, the binding takes the exact static type determined independently by the initializer (zero reverse type inference), which must be a complete value type; for `= var init;`, the binding receives type `&T`.

The bound name enters scope only after the declaration completes, preventing self-reference and forward reference; shadowing obeys [Name Uniqueness and Shadowing](#name-uniqueness-and-shadowing).

### Assignment (`set`) and Expression Statements

```ebnf
SetStmt  = "set" Expr "=" Expr ";" .
ExprStmt = Expr ";" .
```

- **`set r = v;`**: Writes `v` into the object referenced by `r` without altering any binding. `r` must be a writable data reference (`&T` or `&writeonly T`) to a complete type `T`, and `v` must be compatible with `T`. `r` is evaluated first, then `v`, and finally the write occurs; if an earlier step fails to complete normally, later steps do not run. In `debug` mode, `r` is checked to be non-null immediately before writing. Overlapping writes preserve the evaluated value of `v` (see [Aliasing and Overlap](#aliasing-and-overlap)).

  ```ae
  func write(a: &Array$[i32, 4u], i: usize, p: &i32) {
      set a[i] = compute();  // If `i` is out of bounds (or `a` is null in debug), `compute()` is not called
      set p = compute();     // Even if `p` is null in debug, `compute()` runs before the write check
  }
  ```

- **Expression statements**: Evaluate a function call or receiver method call, discarding any returned value. Outer grouping parentheses are permitted, e.g., `(run());` or `p->reset();`.

### Conditional Branching (`if`) and Variant Matching (`match`)

```ebnf
IfStmt    = "if" "(" Expr ")" BlockStmt
            [ "else" ( IfStmt | BlockStmt ) ] .

MatchStmt = "match" "(" Expr ")" MatchArm { MatchArm } [ MatchElse ] .
MatchArm  = MatchCase { "," MatchCase } BlockStmt .
MatchCase = "::" identifier [ "as" identifier ] .
MatchElse = "else" BlockStmt .
```

Parentheses around the controlling expression of `if`, `while`, and `match` are mandatory, eliminating syntactic ambiguity with composite literal braces `{`.

- **`if`**: The condition must have type `bool` and is evaluated once. If `true`, the `then` block runs; otherwise the `else` branch (if present) runs. An `else if` condition is evaluated only if all preceding branches were `false`.
- **`match`**: Exhaustive dispatch and payload-binding statement dedicated exclusively to `variant`. A `match` requires at least one `MatchArm`; multi-case lists (`::A, ::B`) disallow trailing commas. The scrutinee must have a `variant` value type or a single-layer readable data reference to one (`&Variant` or `&readonly Variant`; `&writeonly Variant`, `&noaccess Variant`, multi-layer references such as `&&Variant`, and non-variant types are rejected; to match a reference by value copy, write `match (*p)`). The scrutinee is evaluated once and dispatches exclusively to the single matching arm with no fallthrough:
  - When matching a data reference, `debug` mode checks that the base reference is non-null (trapping on null), whereas a null reference in `release` mode is undefined behavior; dispatch then reads only the tag bytes at offset `0`, leaving payload and padding bytes untouched.
  - Each `::Case` is looked up by name among the scrutinee `variant`'s declared cases; matching the same case twice in one `match` is a compile-time error.
  - `::Case as name` is permitted only on a single-case arm (not on multi-case lists `::A, ::B`) and requires `Case` to carry a payload. It follows the same single projection model as `.` and `[]`:
    - `Variant` value scrutinee → copies the active payload by value as `Payload`;
    - `&Variant` scrutinee → projects the payload region as `&Payload` (allowing in-place payload mutation without changing the tag);
    - `&readonly Variant` scrutinee → projects the payload region as `&readonly Payload` (zero-copy read-only).
    `name` is an immutable local binding scoped to the arm's block (subject to local-binding shadowing rules) and is not a compile-time constant. Omitting `as name` on a payload-bearing case is valid when the payload is unused. If an outer alias overwrites the enclosing `variant` and switches its active case while a projected payload reference is held, any subsequent access through the old payload reference remains subject to [Storage Access](#storage-access) and [Valid Representations](#valid-and-all-zero-representations).
  - **Exhaustiveness**: Without `else`, all declared cases of the `variant` must be covered. With `else`, at least one declared case must remain uncovered (a redundant `else` when all cases are already listed is a compile-time error).
  - Inside generic function definitions, `match` on known generic `variant` types (such as `&Option$[T]` or `&readonly Result$[T]`) is checked completely at definition time; `match` on an unconstrained type parameter `T` is a compile-time error.
  - `break` and `continue` target the innermost enclosing loop; `defer` statements inside an arm execute when that arm's block exits.

### Loops, Returns, and Deferred Execution

```ebnf
WhileStmt    = "while" "(" Expr ")" BlockStmt .
BreakStmt    = "break" ";" .
ContinueStmt = "continue" ";" .
ReturnStmt   = "return" [ Expr ] ";" .
DeferStmt    = "defer" Stmt .
```

- **`while`, `break`, `continue`**: `while` evaluates its `bool` condition before each iteration, executing the body while `true` and terminating when `false`. `break` and `continue` apply to the innermost lexically enclosing `while` loop (error outside a loop), exiting the loop or advancing to the next condition check while running block cleanup for every exited block.
- **`return`**: Functions with an omitted return type allow only `return;`; functions returning `: T` require `return expr;` with a `T`-compatible expression; `: never` functions disallow `return` altogether. Executing `return` evaluates and saves any return value first, then exits all active blocks of the function from inner to outer (running registered `defer` blocks), and finally returns control and the saved value to the caller. Returning a reference copies only its address without extending the target's lifetime (returning a reference to a local object is syntactically permitted and yields a dangling reference after block exit).
- **`defer`**: Reaching a `defer` statement registers its body with the enclosing block without executing it; execution (including evaluating callees and arguments) occurs only when that block exits. Unreached `defer` statements have no effect, and registrations inside loops apply per iteration. A single-statement `defer` body behaves as a block containing that statement. Names inside `defer` resolve lexically at the registration site and cannot reference bindings declared later; bindings declared inside `defer` are scoped to the `defer` body. A `defer` body must not contain `defer` or `return` at any lexical depth, and any `break` or `continue` must target a loop nested inside the `defer` body (these restrictions do not extend into called functions). If a `trap` occurs during deferred cleanup, remaining `defer` actions do not execute.

```ae
func example(): i32 {
    let p: &i32 = var 1;
    defer log(*p);    // Runs second: calls log(2)
    defer set p = 2;  // Runs first: writes 2 into *p
    return *p;        // Evaluates and saves 1, runs defers, then returns 1
}
```

### Normal Successors and Reachability

A statement has a **normal successor** if structural control flow can proceed to the statement immediately following it. Both return completeness and unreachable-code diagnostics use the same rules:

1. `return`, `break`, `continue`, and expression statements calling a `: never` function have no normal successor (outer parentheses around a call do not change this).
2. A block containing a statement with no normal successor itself has no normal successor, and all subsequent statements in that block are unreachable.
3. An `if` statement has no normal successor if and only if it has an `else` branch and both branches have no normal successor (applying recursively to `else if`).
4. A `match` statement has no normal successor if and only if every arm (including `else`, if present) has no normal successor.
5. All other statements have a normal successor — including `while (true)`, ordinary function calls, and `defer` registrations (even when the deferred body calls a `: never` function).

Each block emits at most one `INFO` diagnostic on its first unreachable statement; trailing unreachable statements and nested regions inside unreachable code do not emit duplicate diagnostics. All branches and unreachable statements still undergo full static checking; constant branch conditions do not affect normal-successor analysis or suppress diagnostics.

```ae
func example() {
    if (false) {
        work();  // Constant condition does not emit an unreachable INFO
    }
    return;
    work();      // INFO: unreachable statement
    cleanup();   // No duplicate diagnostic
}
```

---

## 10. Declaration Annotations and Builtin Operators

Declaration annotations specify properties of declarations; builtin operators provide language-defined computation and value construction. All `@`-prefixed names are fixed by the language, case-sensitive, exempt from ordinary name lookup, and non-overloadable; an unrecognized name, invalid placement, or malformed argument list is a compile-time error.

### Declaration Annotations

Parameterless annotations must omit parentheses; parameterized annotations must supply arguments as listed below:

| Annotation | Purpose | Valid Targets |
| --- | --- | --- |
| `@public`, `@internal` | Cross-project or project-internal visibility | Type declarations, top-level/associated bindings, functions, `struct`/`union` fields |
| `@static`, `@const`, `@thread_local` | Static writable, static read-only, or thread-local storage duration | Top-level and associated `let` (must pair with `= var expr;`) |
| `@entry` | Designate the program entry point | Non-generic namespace-level function with body |
| `@test`, `@expect_trap`, `@expect_trap("msg")` | Unit tests and expected-trap assertions | Non-generic namespace-level parameterless void function with default calling convention and body |
| `@import("sym")`, `@import(lib, "sym")`, `@export("sym")` | External symbol import or export | Non-generic namespace-level functions and namespace-level `let` |
| `@align(N)` | Minimum overall alignment | Complete `struct` and `union` declarations |
| `@cold` | Cold-path optimization hint | Functions with body (including associated and generic functions) |
| `@noinline` | Inlining suppression hint | Functions with body (including associated and generic functions) |
| `@intrinsic` | Trusted compiler intrinsic declaration | Reserved exclusively for `core` (`struct`, `let`, and `func`) |

Annotation order on a declaration is insignificant. Combination and argument constraints:

- At most one visibility annotation (`@public` or `@internal`).
- At most one storage-duration annotation (`@static`, `@const`, or `@thread_local`), each taking no arguments and incompatible with `@import` or `@intrinsic`; `@static` and `@const` may combine with `@export`, whereas `@thread_local` may not.
- At most one role annotation (`@entry`, `@test`, `@import`, `@export`, or `@intrinsic`).
- At most one `@align`, incompatible with `@intrinsic`.
- `@expect_trap` may appear at most once and only together with `@test`; with no argument it must omit parentheses, and with an argument it must take a single non-empty string literal.
- `@cold` and `@noinline` take no arguments, each appear at most once, may combine with each other and with `@public`/`@internal`/`@entry`/`@test`/`@export`, and are disallowed on `@import` or `@intrinsic`. Both are purely backend code-generation hints and do not alter function type, calling convention, ABI, or public signature.
- `@export` takes a single string literal; `@import` takes either a single string literal or a single-segment non-generic identifier followed by a string literal.

### Builtin Operators

Builtin operators require argument parentheses. Type arguments must be written directly without enclosing grouping parentheses. Value arguments are evaluated left-to-right once each; builtin operators themselves have no external runtime side effects, though side effects of argument evaluation are preserved. Builtin operators have no function entry address and cannot be taken as function references.

#### Value Construction: `@zeroed`, `@uninit`, and `@filled`

- **`@zeroed(T)`**: Produces the all-zero value of any visible complete type `T` (including types with invisible fields and in-scope generic type parameters), with every bit zeroed including padding and inactive payload bytes. When used directly (with optional grouping parentheses) as the initializer of `var` or the right-hand side of `set`, every byte of the target object is zeroed; subsequent ordinary by-value copies follow [Value Copying](#value-copying).
- **`@uninit(T)`**: First-class runtime value expression producing an uninitialized value of any visible complete type `T` (including generic type parameters) whose representation consists entirely of uninitialized bytes (see [Uninitialized Storage](#uninitialized-storage)). `@uninit(T)` may initialize `let x = var @uninit(T);` or appear inside composite literals to skip initializing selected fields or buffers; performing a consuming operation before writing a valid bit pattern is undefined behavior. `@uninit(T)` is forbidden in compile-time constant evaluation and static/thread-local initializers.
- **`@filled(Array$[T, N], elem)`**: Constructs a pure `Array$[T, N]` value (including generic `Array$[T, N]`). `elem` must be compatible with `T` (allowing outermost permission narrowing), is evaluated exactly once, and its resulting value is copied into all `N` elements. Valid at both runtime and compile time (including static initializers).

```ae
struct Data { flag: u8, count: u32 }
struct PathBuf { buf: Array$[u8, 1024u], len: usize }

func clear() {
    let p: &Data = var @zeroed(Data);
    set p.count = 42u32;
    set p = @zeroed(Data);  // Zeroes every byte, including padding

    let path = var PathBuf{ buf = @uninit(Array$[u8, 1024u]), len = 0u };  // Skips 1024-byte zero-fill
    let ones = var @filled(Array$[u8, 256u], 0xFF_u8);                     // Broadcast-filled array
}
```

#### Reference Construction, Null Testing, and Pointer Offsetting

- **`@null(T)`**: Returns the null-address value of reference type `T`, equivalent to `@zeroed(T)`. `T` must be a data-reference or function-reference type; data-reference targets may be incomplete.
- **`@is_null(p)`** (`bool`): Accepts any data reference (any permission, complete or incomplete target) or function reference `p`, equivalent to `p == @null(P)` where `P` is the type of `p`. Tests only whether the address is zero without accessing storage or trapping. Valid at compile time on non-relocatable constant references (forbidden on relocatable static addresses, matching `==`).
- **`@offset(p, n)`**: Accepts a data reference `p` (any permission) to a complete type `T` and an element offset `n` of type `isize` or `usize`, returning the same reference type as `p`. For pointer width $W$, the resulting address is $(\text{base} + n \cdot \text{@sizeof}(T)) \bmod 2^W$ (identical modulo result for `isize` and `usize` of equal width). Performs pure address arithmetic without reading storage or checking nullness, bounds, or alignment, and confers no dereferenceability guarantee; forbidden in compile-time constants and relocatable static initializers.

```ae
func previous(p: &readonly u32): &readonly u32 {
    return @offset(p, -1i);    // Subtracts 4 bytes, preserving &readonly
}

func advance(p: &readonly u32, count: usize): &readonly u32 {
    return @offset(p, count);  // Adds count * 4 bytes, preserving &readonly
}
```

#### Type and Layout Queries

All operators below accept complete types and yield compile-time constants:

- `@is_type(T, U, ...)` (`bool`): Requires at least one candidate type; returns `true` iff `T` is identical to at least one candidate (strict type identity, e.g., `@is_type(usize, u64)` is `false` even on 64-bit targets).
- `@is_scalar(T)` (`bool`): Returns `true` exclusively for integers, floats, `bool`, `enum`, data references, and function references (`false` for `Simd` and `SimdMask`).
- `@is_ref(T)` (`bool`): Returns `true` exclusively for data references and function references.
- `@sizeof(T)`, `@alignof(T)`, `@offsetof(T, field)` (`usize`): Return type size, alignment, and field byte offset. `@offsetof` applies only to direct visible fields of `struct` and `union`; `field` must be a bare unqualified identifier resolved directly on `T` (no ordinary lookup, parentheses, string literals, or multi-segment paths).

#### Numeric and Enum Conversions

Every conversion operator takes destination type `T` first and source value `e` second, returns `T`, is well-defined for all valid inputs without trapping, and uses IEEE 754 round-to-nearest, ties-to-even for floating-point rounding:

- **`@itoi(T, e)`** (integer to integer): Reduces the source integer's mathematical value modulo $2^W$ (target width $W$) and interprets the bits as `T`.
- **`@itof(T, e)`** (integer to float): Rounds the exact mathematical value of `e` directly to floating-point format `T`.
- **`@ftoi(T, e)`** (float to integer): Truncates finite values toward zero and saturates to `[T::MIN, T::MAX]`; `+Inf` yields `T::MAX`, `-Inf` yields `T::MIN`, and NaN yields `0`.
- **`@ftof(T, e)`** (float to float): Same-type conversion preserves all raw bits; cross-format conversion rounds finite values, preserves the sign of zero and infinity, and maps NaN to NaN (with unspecified sign and payload).
- **`@etoi(e)`**: Returns the underlying integer value of enum `e`.
- **`@itoe(E, e)`**: Constructs a value of enum `E` with the same bit pattern as `e`, where `e` has `E`'s exact underlying integer type (need not match a named member).

```ae
enum Mode: u8 { Read = 1u8, Write = 2u8 }

let A: u8 = @itoi(u8, -1);            // 255
let B: i8 = @itoi(i8, 255u8);         // -1
let C: f32 = @itof(f32, 42);          // 42.0f32
let D: i32 = @ftoi(i32, -3.9);        // -3
let E: u8 = @ftoi(u8, 300.0);         // 255
let F: u8 = @ftoi(u8, -10.0);         // 0
let G: f64 = @ftof(f64, 1.5f32);      // 1.5
let MODE: Mode = @itoe(Mode, 255u8);  // Valid: unnamed enum value
```

#### Bit Reinterpretation (`@bitcast`)

`@bitcast(T, e)` reinterprets the object representation of `e` as type `T` using target layout and endianness, with no numeric or byte-order conversion. Both source and target types must be complete and have identical size (they may be identical types; alignments need not match; dependent size checks occur at instantiation).

References are sized by reference width and may be explicitly reinterpreted across permissions; reinterpretation never alters underlying storage permissions, extends object lifetimes, or guarantees address validity. Producing an invalid representation of `T` at runtime is undefined behavior. Compile-time `@bitcast` is restricted to scalar types (see [Object Representation and Bit Reinterpretation](#object-representation-and-bit-reinterpretation)).

```ae
let BITS: u32 = @bitcast(u32, 1.0f32);  // 0x3F800000
let VALUE: f32 = @bitcast(f32, BITS);   // 1.0f32
```

#### Build Condition Queries

`@target_os`, `@target_arch`, `@target_abi`, `@build_mode`, and `@target_feature` query the target OS, architecture, ABI, build mode, and CPU instruction-set features (reflecting the active cross-compilation target and `--cpu` profile). Each takes a single case-sensitive string literal, rejects unknown values at compile time, and yields a compile-time `bool` constant. `@debug_info()` takes no arguments and yields a compile-time `bool` constant indicating whether debug information is enabled for the active build (defaulting to `true` in `debug` mode and `false` in `release` mode, reflecting any explicit `--debug-info` override).

- Valid values for `@target_os`, `@target_arch`, `@target_abi`, and `@build_mode` correspond to the single-string selectors of `when` clauses in `project.ae.toml` (`os`, `arch`, `abi`, `mode`).
- `@target_feature` accepts only the language's frozen closed feature allowlist:
  - x86 / x86_64: `"sse2"`, `"ssse3"`, `"sse4.1"`, `"sse4.2"`, `"popcnt"`, `"lzcnt"`, `"bmi1"`, `"bmi2"`, `"avx"`, `"avx2"`, `"fma"`, `"aes"`, `"pclmulqdq"`, `"avx512f"`.
  - AArch64: `"neon"`, `"crc"`, `"aes"`, `"pmull"`, `"sha2"`, `"dotprod"` (`"fma"` is unconditionally `true` on AArch64, reflecting mandatory ARMv8-A hardware FMA; `"aes"` and `"pmull"` follow the target CPU profile).
  - Querying a valid allowlisted feature belonging to another architecture (e.g., `@target_feature("avx2")` on `aarch64`) returns `false` rather than an error; any name outside the allowlist is a compile-time error.

Build queries do not exempt unentered branches from full static type and semantic checking (`if (@target_feature(...))` checks every branch) and do not replace `project.ae.toml` source selection.

#### Source Location Queries

All location queries report the exact source position of the operator's `@` token; generic instantiation and inlining never alter the result, and queries inside `defer` report their written site.

- `@file()` returns the canonical virtual source path as a compile-time `String` using `/` separators without exposing host filesystem directories (e.g., `src/parser/expr.ae` in the entry project, `@core/src/option.ae` in `core`, or `@<pkg>/src/reader.ae` in a dependency).
- `@line()` and `@column()` return 1-based `usize` compile-time constants. Each CRLF, standalone CR, or LF advances the line count by 1; columns count UTF-8 bytes within the line (tabs count as 1; a leading BOM is excluded).
- `@function()` returns the enclosing function's project-internal qualified name joining namespace segments, owner type (if any), and function name with `::`, omitting the empty root namespace and excluding project names, dependency keys, and generic parameters/arguments.

`@file` and `@function` return `String` and obey the storage and static-initializer rules of string literals. `@file`, `@line`, and `@column` are valid in both function bodies and static initializers; `@function` is valid only inside function bodies.

#### Static Resource Embedding

`@embed("key")` takes a string literal identifying an active embedded resource declared by the current project for the current build, returning `View$[u8]` (an undeclared or inactive key is a compile-time error). During cross-project generic instantiation, lookup uses the project containing the source code that writes `@embed`.

Embedded bytes are preserved verbatim without UTF-8 validation or NUL termination, and `len` is a compile-time constant. Empty resources yield the all-zero `View$[u8]`; non-empty resources point to static read-only storage valid for the program's lifetime with 1-byte guaranteed alignment. Identical resources may share backing storage with one another or with byte-identical string literals; distinct resources are not guaranteed to have distinct addresses.

---

## 11. Compile-Time Evaluation

### Evaluation Model

Compile-time evaluation computes expressions using the active build target, type layouts, and build conditions, obeying the exact evaluation order and arithmetic semantics of [Expressions](#8-expressions) and [Builtin Operators](#builtin-operators):

- **Compile-time constant**: A value determinable without executing runtime code and without depending on link-time addresses (a definite logical value need not have all storage bytes defined).
- **Static initializer**: A value that can initialize static storage prior to running user code, encompassing both compile-time constants and values containing relocatable addresses.

The compiler is required to evaluate expressions and their dependencies at compile time only where this specification requires a compile-time constant or static initializer; evaluating other expressions eagerly is implementation-defined. Constant folding, propagation, and other optimizations must never change static validity, required diagnostics, or any specified observable behavior.

Compile-time evaluation executes neither statements nor function calls (including `@intrinsic` functions and `->` receiver calls). Reading through a data reference is forbidden at compile time even for `@const` objects. Local storage creation, thread-local object addresses, external symbols imported with `dynamic` or `framework` kind, `@offset`, and `@uninit` cannot participate in compile-time evaluation.

### Compile-Time Constants and Local Constant Chains

Literals, enum members, payloadless `variant` cases, generic constant parameters, `core` builtin constants, and eligible bindings may participate in compile-time evaluation using composite literals, grouping, operators, field/element extraction, `is`, and permitted builtin operators. Results containing relocatable addresses are governed by [Relocatable Static Initializers](#relocatable-static-initializers).

A local `let` binding may participate in required compile-time evaluation provided its initializer satisfies the corresponding evaluation requirements. A local binding need not be constant unless referenced directly or indirectly by a required compile-time evaluation; once referenced, its entire chain of local initializer dependencies must satisfy constant-expression well-formedness (including the unevaluated right-hand sides of short-circuited `&&`/`||`) and evaluation requirements, or compilation fails. Inside a generic function definition, any such local `let` whose initializer depends on function parameters, runtime locals, or runtime operations fails immediately at definition time; only valid initializers depending solely on generic parameters are deferred to instantiation. Individual fields cannot be extracted as compile-time constants from an aggregate constructed at runtime.

```ae
func example(n: usize) {
    let rows: usize = 4u;
    let size: usize = rows * 8u;
    let buffer: &Array$[u8, size] = var @uninit(Array$[u8, size]);
    // let other: &Array$[u8, n] = var @uninit(Array$[u8, n]);  // Compile error: parameter is not constant
}
```

Null addresses and non-zero numeric addresses constructed from definite bit patterns are valid compile-time constants (having a definite numeric value confers no dereferenceability or callability guarantee):

```ae
let ADDRESS: usize = 0x4000_0000u;
let REGISTER: &u32 = @bitcast(&u32, ADDRESS);
let RAW: usize = @bitcast(usize, REGISTER);  // Equals ADDRESS
```

### Relocatable Static Initializers

A relocatable address consists of a symbol plus a constant byte offset whose concrete numeric address is resolved at link or load time. Valid symbols include `@static` and `@const` objects, backing storage of non-empty string literals or embedded resources, concrete function entry points, and external objects or functions imported with static linkage. External objects and functions imported with `dynamic` or `framework` kind cannot appear in relocatable static initializers on any target platform (they may be addressed, accessed, called, or converted to function references only at runtime).

Relocatable addresses may be copied, permission-narrowed, or embedded inside composite values. On a static data reference, field projection and constant-index array projection produce relocatable subobject references computed from target layout; compile-time field or index projection on a null reference is forbidden, and array indices must pass bounds checks.

Relocatable addresses must not be compared at compile time — not even to themselves or to `@null` — and their address bits must not be extracted via arithmetic, conversions, `@bitcast`, or `union` field reads. Extracting a field or element from a valid static initializer yields a compile-time constant or relocatable value depending on that subvalue; `is` inspects only the tag and never depends on addresses inside a payload.

```ae
let MESSAGE: String = "hello";
let LENGTH: usize = MESSAGE.len;          // Compile-time constant 5u
let DATA: &readonly u8 = MESSAGE.data;    // Relocatable address
// let SAME: bool = DATA == DATA;         // Compile error: cannot compare relocatable addresses

let VALUE: i32 = 42;
@const let PTR: &readonly i32 = var VALUE;
// let COPY: i32 = *PTR;                  // Compile error: cannot dereference static objects at compile time
```

### Required Compile-Time Evaluation and Static Dependencies

- **Required compile-time constants**: `Array$[T, N]` lengths, `enum` member initializers, generic constant arguments, static `require (...)` conditions, and `@align(N)` arguments.
- **Required static initializers**: Ordinary initializers of namespace-level and associated `let` declarations, and `init` in `@static`/`@const`/`@thread_local` `= var init;` declarations (thread-local objects may be initialized from templates containing relocatable addresses, though their own addresses cannot appear in any static initializer).

Failure to satisfy these requirements, or hitting any failure condition in [Evaluation Failures](#evaluation-failures), is a compile-time error. Short-circuiting in `&&` and `||` skips only evaluation of the right operand; name resolution, type checking, constant-expression well-formedness, and static dependency checks still apply:

```ae
let SKIP: bool = false && (1 / 0 == 0);  // Valid: division is skipped
// let BAD: bool = false && check();     // Compile error: contains a function call
// let LOOP: bool = false && LOOP;       // Compile error: cyclic value dependency
```

In generic definitions, non-dependent checks run at definition time; dependent evaluations and checks run at instantiation without requiring universal algebraic proofs. `@align` must not depend on the enclosing declaration's generic parameters.

**Cyclic Dependencies**: Compile-time value evaluation, type layout computation, and static constraint checks must not depend directly or indirectly on themselves (forward references do not alter this, and neither short-circuiting nor constant folding breaks static dependencies). Taking the symbol address of a static object does not depend on its initializer, and taking a function's address does not depend on its body, allowing static objects to reference each other's addresses; however, any type layout and constant offset needed for address projection must still be acyclic.

```ae
// Both groups below fail to compile:
let A: &i32 = B;
let B: &i32 = A;  // Cyclic value bindings with no independent object addresses

let N: usize = @sizeof(Buffer);
struct Buffer { data: Array$[u8, N] }  // Computing N requires Buffer's layout
```

### Object Representation and Bit Reinterpretation

Compile-time evaluation operates on a purely algebraic constant model without byte-level aggregate serialization:

- **Compile-time `@bitcast(T, e)`**: Both `T` and the type of `e` must be scalar types (`@is_scalar` — integers, floats, `bool`, `enum`, data references, or function references) of identical size; compile-time `@bitcast` on non-scalar aggregates or SIMD vectors is a compile-time error (runtime `@bitcast` supports all same-sized complete types). The source must not depend on relocation and must not be any floating-point NaN (whether produced by arithmetic, cross-format `@ftof`, or integer `@bitcast`). When `T` is `bool`, the source bit pattern must be `0x00` or `0x01`. Constructing floating-point NaN, infinity, or custom bit-pattern constants from integer constants via `@bitcast` remains valid.
- **Compile-time `union`**: Supports construction (for static initializers) and reading back the same field written during construction; reading any field of `@zeroed(Union)` yields that field's all-zero value. Cross-field type punning is disallowed at compile time and triggers a compile-time error (runtime cross-field `union` reads remain valid).
- **Compile-time `@zeroed(T)`**: Constructs the algebraic all-zero constant of `T` and carries no special exemption from the scalar-only compile-time `@bitcast` rule; writing `@zeroed(T)` to an object at runtime (`let p = var @zeroed(T);` or `set p = @zeroed(T);`) still zeroes every byte including padding and inactive payloads.

```ae
union Data { small: u8, large: u32 }
struct Padded { a: u8, b: u32 }

let PART: Data = Data{ small = 1u8 };
let BYTE: u8 = PART.small;                                              // 1u8 (same-field read: valid)
// let BAD: u32 = PART.large;                                           // Compile error: compile-time union punning
let FULL: Data = @zeroed(Data);
let WORD: u32 = FULL.large;                                             // 0u32 (all fields of @zeroed are zero)
// let FLAG: bool = @bitcast(bool, 2u8);                                // Compile error: invalid bool representation
// let BYTES: Array$[u8, 8u] = @bitcast(Array$[u8, 8u], @zeroed(Padded)); // Compile error: non-scalar

let ONE_BITS: u32 = @bitcast(u32, 1.0f32);                              // 0x3F80_0000u32
let NAN_VAL: f32 = @bitcast(f32, 0x7FC0_0000u32);                       // Valid: float NaN built from integer bits
let IS_NAN: bool = NAN_VAL != NAN_VAL;                                  // true
// let NAN_BITS: u32 = @bitcast(u32, NAN_VAL);                          // Compile error: source is float NaN
```

---

## 12. Concurrency Model

### Threads and Happens-Before

This chapter applies to every thread executing aelang code or accessing shared storage, including threads spawned externally or entering via foreign callbacks.

The **happens-before** relation is the transitive closure of intra-thread sequenced evaluation order and inter-thread synchronization. Initialization performed by a spawning thread prior to thread creation synchronizes with the start of the spawned thread; thread termination happens before the return of a successful join; locks and other external synchronization primitives establish synchronization according to their own contracts. Ordinary foreign calls do not by themselves establish synchronization.

### Data Races

Two storage accesses from different threads form a **data race** — resulting in undefined behavior — when all four conditions hold simultaneously:

1. Their accessed byte ranges overlap;
2. At least one access is a write;
3. At least one access is non-atomic;
4. Neither access happens before the other.

Reading or writing an entire object covers its full byte range; accessing a subobject through a projected reference covers only that subobject's byte range. Computing a reference address accesses no storage.

```ae
struct Pair { a: u32, b: u32 }

func read_a(p: &readonly Pair): u32 {
    return *p.a;    // Accesses only `a`: does not race with an unsynchronized write to `b`
}

func read_pair(p: &readonly Pair): u32 {
    return (*p).a;  // Reads the entire `Pair`: races with an unsynchronized write to `b`
}
```

Static and thread-local storage follow the same rules. Passing a reference to a thread-local object to another thread neither redirects it nor extends its lifetime. Implementations are not required to diagnose data races statically.

### Atomic Accesses

Atomicity is a property of each individual access rather than a wrapper type. Ordinary reads, `set`, and by-value copies carry no implicit atomicity; phases separated by synchronization may freely mix ordinary and atomic accesses to the same memory.

Two overlapping atomic accesses with no happens-before relation between them must share the same starting address and access width; otherwise behavior is undefined. Every atomic access must satisfy normal storage-access preconditions and be aligned to `@sizeof(T)`. An atomic `bool` read requires the stored byte to hold a valid `bool` representation.

Atomic operations are exposed by `core`'s incomplete type `Atomic` as generic associated functions whose names combine operation and memory-ordering suffix (no runtime ordering argument is passed):

| Operation | Supported Types `T` | Behavior | Permitted Orderings |
| --- | --- | --- | --- |
| `load` | `bool`, integers, references (`@is_ref(T)`) | Atomically reads and returns the current value | `relaxed`, `acquire`, `seq_cst` |
| `store` | `bool`, integers, references (`@is_ref(T)`) | Atomically writes a new value | `relaxed`, `release`, `seq_cst` |
| `swap` | `bool`, integers, references (`@is_ref(T)`) | Atomically writes a new value and returns the prior value | All five |
| `fetch_add`, `fetch_sub` | Integers | Wrapping atomic add/subtract, returning the prior value | All five |
| `fetch_and`, `fetch_or`, `fetch_xor` | `bool`, integers | Bitwise (or boolean for `bool`) read-modify-write, returning prior value | All five |
| `cas`, `cas_weak` | `bool`, integers, references (`@is_ref(T)`) | Compare-and-swap returning `StatusWith$[T]` | See below |

```ae
func increment(p: &u32): u32 {
    return Atomic::fetch_add_relaxed$[u32](p, 1u32);
}

func publish(ready: &bool) {
    Atomic::store_release$[bool](ready, true);
}

func is_ready(ready: &readonly bool): bool {
    return Atomic::load_acquire$[bool](ready);
}
```

#### Compare-and-Swap and Lock-Free Guarantees

`cas` and `cas_weak` take `(target, expected, desired)` and return `StatusWith$[T]`. On success, `desired` is written atomically and `Success` is returned; on failure, only a load is performed and the observed value is returned in `Error`. `cas` fails only when the observed value differs from `expected`; `cas_weak` may also fail spuriously when equal. Function names spell out both the success and failure orderings explicitly (never elided even when equal), exposing exactly these nine combinations for both `cas` and `cas_weak`:

| Success Ordering | Permitted Failure Orderings |
| --- | --- |
| `relaxed` | `relaxed` |
| `acquire` | `relaxed`, `acquire` |
| `release` | `relaxed` |
| `acq_rel` | `relaxed`, `acquire` |
| `seq_cst` | `relaxed`, `acquire`, `seq_cst` |

The target platform contract defines the supported lock-free atomic operations and widths. Using an unsupported atomic operation or width is a compile-time error; implementations must never silently fall back to mutex emulation.

### Memory Orderings

All atomic modifications to a single memory location form a total modification order consistent with happens-before. An atomic load observes either the initial value or a value written in that modification order; it cannot observe a write older than one that happens before it, cannot observe a write that it happens before, and a later load sequenced after an earlier load cannot observe an earlier value in modification order. Atomic read-modify-write operations always read the immediately preceding value in modification order (or the initial value for the first modification); a succeeding CAS acts as a read-modify-write with its success ordering, while a failing CAS acts as a load with its failure ordering.

| Suffix | Semantics |
| --- | --- |
| `relaxed` | Guarantees atomicity and single-location coherence without inter-thread synchronization |
| `acquire` | Acquire semantics on loads |
| `release` | Release semantics on stores |
| `acq_rel` | Combined acquire and release semantics |
| `seq_cst` | Acquire/release semantics plus participation in a single total sequentially consistent order |

A release store followed by a contiguous subsequence of atomic read-modify-write operations in modification order forms a **release sequence**. An acquire load reading from any store in that sequence synchronizes with the initiating release store (synchronization requires reading from the write itself; merely observing an equal value does not synchronize).

All `seq_cst` atomic operations and `seq_cst` fences share a single total order. When all atomic accesses use `seq_cst`, each load observes the most recent prior write to that location in the total order (or the initial value); weaker orderings do not participate in this total order. The exact interaction between the `seq_cst` total order, strongly-happens-before, coherence, and fences follows the [C++20 draft N4861 atomic ordering specification](https://timsong-cpp.github.io/cppwp/n4861/atomics.order#4), restricted to the operations defined in this chapter.

### Memory Fences and Volatile Access

- **Fences**: Atomic fences use `Atomic::fence_*` and compiler fences use `Atomic::compiler_fence_*`, each providing parameterless `acquire`, `release`, `acq_rel`, and `seq_cst` variants; a spin-wait hint is provided by `Atomic::spin_loop()`. Let atomic load $R$ read from atomic store $W$ (or a read-modify-write in $W$'s release sequence):
  1. A release fence sequenced before $W$ synchronizes with an acquire load $R$;
  2. A release store $W$ synchronizes with an acquire fence sequenced after $R$;
  3. A release fence sequenced before $W$ synchronizes with an acquire fence sequenced after $R$.
  `acq_rel` and `seq_cst` fences combine acquire and release effects. Compiler fences constrain compiler reordering only, establish no cross-thread synchronization, and do not enter the `seq_cst` total order. Fences never make ordinary storage accesses atomic.
- **Volatile access**: `Memory::volatile_load` and `Memory::volatile_store` perform observable storage operations. An implementation must not elide, coalesce, or invent volatile accesses, nor reorder volatile accesses within the same thread; discarding the result of a volatile load still performs the read. Volatile accesses provide neither atomicity nor inter-thread synchronization.

---

## 13. Program Execution and FFI

### Program Entry, Initialization, and Normal Exit

#### Program Entry (`@entry`)

Every project and every build kind (including test builds and dependencies) validates the placement, mutual-exclusion rules, and signature of `@entry`: an `@entry` function must be a non-generic namespace-level function with a body, default calling convention, zero parameters, and either an omitted return type or `: never`. Any invalid signature is a compile-time error.

Entry-point uniqueness and entry-symbol emission apply only during normal builds of the entry project. If selected production sources contain no `@entry`, the project builds as a non-entry (library) artifact; multiple `@entry` declarations are a compile-time error. Function name, namespace depth, and visibility do not affect entry detection; an unannotated function named `main` is an ordinary function.

Dependency projects and test builds do not enable program-entry semantics: they may contain any number of validly typed `@entry` functions, which compile as ordinary functions without uniqueness checks or entry-symbol emission.

#### Initialization, Startup, and Normal Exit

Before user code executes in a program or library, all static objects are initialized and relocated; before a thread first executes user code, its thread-local objects are initialized from their static templates. Initialization is independent of source file order and executes no implicit user-defined global or thread-local constructors.

The startup environment establishes the target execution environment — including the IEEE 754 floating-point state required by [Floating-Point Arithmetic](#floating-point-arithmetic) — before invoking the active entry point. Command-line arguments are not passed via `@entry` parameters; where a platform exposes argument APIs, the startup environment initializes them before calling `@entry` and keeps their backing storage valid as contracted. Test executables obtain their entry point from the test runner; libraries require no language entry point and are entered via external APIs.

When a void `@entry` function executes `return;` or reaches the end of its body, registered `defer` blocks run normally and control returns to the startup environment (reporting exit status `0` on hosted OS targets; bare-metal continuation is environment-defined). Immediate process exit is provided via external APIs and terminates without unwinding or running pending `defer` blocks. The language provides no implicit global destructors, thread-local destructors, or exit hooks.

### Unrecoverable Termination (`trap`)

Explicit `trap` calls, failed runtime safety checks, and `: never` return-contract violations share a single termination mechanism: uncatchable, non-unwinding, skipping all pending `defer` blocks, and requiring no heap allocation.

- **Hosted OS targets**: In both `debug` and `release` modes, the runtime attempts to write the trap message to standard error and then aborts the process; write failure must not prevent termination. Messages are length-delimited byte sequences that may contain NUL bytes and need not be NUL-terminated or valid UTF-8.
- **Bare-metal targets**: The message expression is evaluated and may be discarded, followed by a target trap instruction or equivalent halt with no required diagnostic output.

Direct calls to `trap`, runtime safety failures, and `: never` contract violations output the trap reason alongside the call-site canonical virtual path, line, column, and enclosing qualified function name (anchored at the call site, failing operation, or closing `}` of a `: never` function). Indirect calls through a function reference output the message without an implicit call-site line. When debug information is enabled (the default in `debug` mode, or in `release` mode with `--debug-info=line-tables|full`), the hosted runtime additionally prints a zero-allocation stack backtrace using the same canonical virtual paths:

```text
trap: division by zero
  at src/math/vector.ae:12:5 in math::Vector::scale
stack backtrace:
  #0  src/math/vector.ae:12:5       math::Vector::scale
  #1  src/main.ae:40:9              main
```

### Foreign Function Interface (FFI)

The FFI connects aelang code to external code according to the target platform's ABI. External symbol annotations govern linkage, whereas `@public` and `@internal` govern visibility strictly within aelang source.

#### External Symbols

`@import("symbol")`, `@import(lib_key, "symbol")`, and `@export("symbol")` specify a C-level logical symbol name (a non-empty string literal representable on the target without NUL bytes), to which the toolchain applies standard target ABI and calling-convention decoration:

- **Library-bound import (`@import(lib_key, "symbol")`)**: `lib_key` must be a single-segment non-generic identifier matching an active `[library]` key in the current project's `project.ae.toml` (not resolved through ordinary names and not inherited from dependencies; an unknown or inactive key is a compile-time error). Its `[library]` `kind` determines linkage:
  - `kind = "static"`: static external symbol access (no `dllimport` on Windows);
  - `kind = "dynamic"` and `kind = "framework"`: load-time dynamic import (`dllimport` on Windows for both functions and data objects via IAT indirection with consistent cross-module function addresses; position-independent GOT/PLT access on Linux and macOS, supporting both complete types and incomplete `struct` objects).
- **Unbound import (`@import("symbol")`)**: Imports a static/ordinary external symbol within the current link unit or default platform runtime (no `dllimport` on Windows), suited for `@export` symbols in sibling projects of the same build, toolchain-reserved symbols (`__ae_*`), or default runtime symbols.

Within a single build, all `@export` declarations share one external symbol namespace: duplicate exported logical symbol names are compile-time errors regardless of declaration kind, namespace, or project. The `__ae_` prefix is reserved by the toolchain; user code must not export `__ae_*` symbols but may import them under platform contracts.

Multiple declarations may import the same symbol, and a build may import a symbol exported elsewhere in the same build (matching symbol names do not prove ABI compatibility). Across all targets, the compiler enforces four static link-unit consistency rules:

1. All `@import` and `@export` declarations naming the same logical symbol must agree on declaration kind (all functions or all objects).
2. Multiple `@import` declarations for the same symbol must agree on linkage kind (cannot mix static import with `dynamic`/`framework` import).
3. A symbol exported via `@export` in the current build must not also be imported with `dynamic`/`framework` kind (use single-argument `@import("symbol")` instead).
4. Objects and functions imported with `dynamic` or `framework` kind must not appear in compile-time evaluation or static initializers.

Exported functions and objects retain their external symbols even if unreferenced from aelang source; all non-`@export` internal symbols are hidden by default. **Only when the entry project builds as a shared/dynamic library do the entry project's own `@export` symbols enter the shared library's public export table** (`dllexport` and import library on Windows; `default` visibility on Linux and macOS). `@export` symbols in dependency projects (archived statically) and in entry executables remain link-unit-visible C symbols without automatically entering an entry artifact's dynamic export table. Distinct symbols are not guaranteed to have distinct addresses.

#### Importing and Exporting Functions and Objects

- **Functions**: Only non-generic namespace-level functions with an explicit `cdecl` or `system` calling convention may be imported or exported. Imported functions must omit their body (`;`); exported functions must provide a body.
- **Objects**: Imported or exported via namespace-level data-reference bindings (accessed with `*` and `set`). Imported objects omit their initializer and may target either a complete type or an incomplete `struct` (when an external C global itself holds a pointer, declare a reference to a pointer such as `& &readonly u8`; importing data from a dynamic library requires `@import(lib_key, "symbol")` with `kind = "dynamic"`). Exported objects must directly create a static object via `@static` or `@const` paired with `= var init;` — ordinary value bindings and reference aliases cannot be exported. Importing or exporting thread-local objects is not supported.

```ae
@import("puts")
func puts(s: &readonly u8) cdecl: i32;

@import(kernel32, "GetCurrentProcessId")
func get_current_process_id() system: u32;

@export("ae_add")
func add(a: i32, b: i32) cdecl: i32 {
    return a + b;
}

@import("counter")
let COUNTER: &i32;

@import(sqlite, "sqlite3_version")
let SQLITE_VERSION: &readonly u8;

@export("ae_version") @const
let VERSION: &readonly u32 = var 10u32;
```

#### C ABI Type Mapping and Restrictions

Every function and function reference carrying `cdecl` or `system` must satisfy the target C ABI regardless of `@import` or `@export`. Both omitted return types and `: never` map to C `void` (while remaining distinct aelang signatures); calling an external `: never` function still guards the call site with a `trap` should it unexpectedly return.

| aelang Type | C ABI Mapping |
| --- | --- |
| Fixed-width integers | Corresponding signed/unsigned integer of identical width |
| `usize`, `isize` | Pointer-width unsigned/signed integer (`uintptr_t` / `intptr_t`) |
| `f32`, `f64` | `float`, `double` |
| `bool` | C `_Bool` (valid representations `0x00` and `0x01`) |
| `enum` | Declared underlying integer type |
| Data reference | Object pointer (permissions do not alter ABI representation) |
| External-convention function reference | Function pointer with matching signature and calling convention |
| Complete `struct`, `union` (including concrete generics) | Corresponding C struct/union with identical layout and ABI classification |

Complete `struct` and `union` values may be passed and returned by value under [Value Copying](#value-copying); identical size and alignment alone do not guarantee ABI compatibility. The following restrictions apply to both function declarations and function-reference types (violations are compile-time errors):

- `Array$[T, N]` cannot appear directly as a parameter or return type and never decays to a pointer (aggregates may contain `Array$[T, N]` fields by value).
- `variant`, `Simd$[T, N]`, `SimdMask$[T, N]`, default-calling-convention function references, and any aggregate containing them directly or indirectly by value (recursing through fields, union members, and array elements including `@internal` fields, stopping at data references) cannot be passed or returned by value across `cdecl`/`system`. Pass them via data references, or pass SIMD vectors as same-layout `Array$[T, N]`.
- C variadic functions are not supported, and no implicit string conversion occurs; callers of C APIs expecting NUL-terminated strings must supply an appropriately terminated buffer explicitly.

#### Foreign Calls, Callbacks, Linking, and Runtime Environment

External code may invoke any aelang function matching the expected signature and calling convention through a function reference. Callbacks passed solely by address need not be marked `@export`; any required state must be passed explicitly:

```ae
@import("register_callback")
func register_callback(callback: &func(i32) cdecl) cdecl;

func on_event(code: i32) cdecl { handle(code); }
func setup() { register_callback(on_event); }
```

Foreign threads entering aelang code must satisfy thread-local initialization and [Concurrency Model](#12-concurrency-model) requirements. Foreign code must never propagate exceptions through an aelang stack frame or bypass active aelang frames via non-local jumps (`longjmp`), which is undefined behavior (foreign code may catch exceptions internally before returning normally, or terminate the process directly).

Unresolved external symbols or symbol conflicts are link-time errors. The compiler does not verify foreign signatures against external headers or binaries; invoking a function or accessing an object through an incompatible declaration is undefined behavior, and references crossing the FFI boundary remain subject to storage permission, alignment, lifetime, and concurrency rules. Upon entering or returning to aelang code, the floating-point environment must match [Floating-Point Arithmetic](#floating-point-arithmetic); foreign code that alters floating-point state must restore it before returning or invoking a callback.

---

## 14. Core Library Trusted Contracts

The `core` library is loaded implicitly by the toolchain, mounted into every project's root namespace, and may declare no external dependencies. Only `core` may use `@intrinsic`. The compiler recognizes trusted declarations by project identity, qualified name, declaration kind, and exact signature/constraints; any missing, altered, or unrecognized `@intrinsic` declaration is a compile-time error.

1. **Primitive Types, Fixed Arrays, SIMD Types, and Boolean Constants**: In `core`'s root namespace, bodyless `@public @intrinsic struct` declarations define the 13 scalar primitives (`bool`, `i8`, `i16`, `i32`, `i64`, `isize`, `u8`, `u16`, `u32`, `u64`, `usize`, `f32`, `f64`), the generic fixed-size array `Array$[T, N: usize]` (with `require (N >= 1u)`), and the two generic SIMD primitives `Simd$[T, N: usize]` and `SimdMask$[T, N: usize]` (requiring `@is_type(T, u8, u16, u32, u64, i8, i16, i32, i64, f32, f64)`, power-of-two `N`, and `@sizeof(T) * N` equal to 16, 32, or 64 bytes — all complete types). Initializer-free `@public @intrinsic let` declarations define `true: bool` and `false: bool`. SIMD types support no builtin operators; all vector operations are expressed explicitly as associated functions.
2. **Termination Primitive**: `@public @intrinsic func trap(message: String): never;` — evaluates `message` once and immediately triggers unrecoverable termination.
3. **Language-Recognized Layout Contracts** (ordinary nominal types without `@intrinsic`, whose field/case order and types must match verbatim — backing string literals and `trap`, `@embed`, and `Atomic::cas*`, respectively):
   ```ae
   @public
   struct String {
       data: &readonly u8,
       len: usize,
   }

   @public
   struct View$[T] {
       data: &readonly T,
       len: usize,
   }

   @public
   variant StatusWith$[E]: u8 {
       Success,
       Error: E,
   }
   ```
4. **Trusted Intrinsic Functions (196 total)**:
   - `trap` (1).
   - `Memory` (7): `volatile_load$[T]` / `volatile_store$[T]` (requiring `require (@is_scalar(T))`), `unaligned_load$[T]` / `unaligned_store$[T]`, `copy_bytes`, `move_bytes`, and `fill_bytes`.
   - `Atomic` (63): `fence_{acquire,release,acq_rel,seq_cst}`, `compiler_fence_{acquire,release,acq_rel,seq_cst}`, `spin_loop`; generic `load_{3}$[T]`, `store_{3}$[T]`, `swap_{5}$[T]`, `cas_{9}$[T]`, `cas_weak_{9}$[T]` (requiring `require (@is_type(T, bool, i8..usize) || @is_ref(T))`), `fetch_{add,sub}_{5}$[T]` (integers only), and `fetch_{and,or,xor}_{5}$[T]` (`bool` and integers).
   - Unsigned bit operations (24): `count_ones`, `leading_zeros`, `trailing_zeros`, and `bit_reverse` on `u8`/`u16`/`u32`/`u64`/`usize`, plus `byte_swap` on `u16`/`u32`/`u64`/`usize` (`u8::byte_swap` is an ordinary function).
   - Floating-point sign-bit primitives (4): `abs` and `copysign` on `f32` and `f64`.
   - `Intrinsics` hardware primitives (23): `frame_address(): &readonly u8` (current stack frame pointer address via `llvm.frameaddress(0)`), `mul_high_u64(left: u64, right: u64): u64` (high 64 bits of unsigned 64×64 product), `mul_high_i64(left: i64, right: i64): i64` (high 64 bits of signed 64×64 product), scalar `{sqrt,mul_add,fma,floor,ceil,trunc,round_even}_{f32,f64}`, and generic vector `simd_{sqrt,fma,floor,ceil,trunc,round_even}$[T, N]` (`T` in `f32`/`f64`). Here `sqrt`/`simd_sqrt` (IEEE 754 0.5 ULP exact rounding, `-0.0` → `-0.0`, negatives → `NaN`), `fma`/`simd_fma` (strict single-rounding IEEE 754 fused multiply-add), and `floor`/`ceil`/`trunc`/`round_even` (including `simd_*` vector forms; exact IEEE 754 rounding with `round_even` assuming default `FE_TONEAREST`) lower directly to native hardware instructions where available and fall back to the target ABI's C99 `libm` symbols when absent; `mul_add` permits either hardware FMA or separate multiply-then-add.
   - `Simd$[T, N]` vector primitives (55; zero `libm` fallback across all targets including soft-float): construction and memory (`splat`, `from_array`, `to_array`, `load`, `unaligned_load`, `store`, `unaligned_store`, `extract`, `replace`); general arithmetic and extrema (`add`, `sub`, `mul`, `min`, `max`); signed/float arithmetic (`negate`, `abs`); floating-point arithmetic and predicates (`div`, `mul_add`, `is_nan`, `is_finite`); integer bitwise, shifts, and saturating arithmetic (`bit_and`, `bit_or`, `bit_xor`, `bit_not`, `bit_and_not`, `shift_left`, `shift_right`, `shift_left_lanes`, `shift_right_lanes`, `saturating_add`, `saturating_sub`); lane-wise comparisons (`lanes_{equal,not_equal,less_than,less_equal,greater_than,greater_equal}`); horizontal reductions (`reduce_{add,min,max}` and integer `reduce_bit_{and,or,xor}`); shuffles and splits (`interleave_{low,high}`, `deinterleave_{even,odd}`, `reverse`, `splat_lane$[IDX]`, `rotate_left$[AMOUNT]`, 16-byte `swizzle`, `low_half`, `high_half`, `from_halves`); and cross-element numeric casts (`cast$[U]`, with saturating float-to-integer truncation and no UB).
   - `SimdMask$[T, N]` mask primitives (19): construction and bitmask conversion (`splat`, `from_array`, `to_array`, `from_bitmask`, `to_bitmask`, `cast$[U]`); lane access (`extract`, `replace`); bitwise logic (`bit_and`, `bit_or`, `bit_xor`, `bit_not`, `bit_and_not`); horizontal predicates and selection (`any`, `all`, `select`); and splits/joins (`low_half`, `high_half`, `from_halves`).
5. **Low-Level Memory and Vector Preconditions**: `Memory::unaligned_*` and `Simd::unaligned_{load,store}` relax only alignment requirements (`Simd::load`/`store` require `@alignof(Simd$[T, N])` alignment); `Memory::volatile_*` requires `@alignof(T)` alignment (observability per [Memory Fences and Volatile Access](#memory-fences-and-volatile-access)); `Memory::{copy,move,fill}_bytes` are no-ops when `len == 0`; `Atomic::*` requires `@sizeof(T)` alignment and target lock-free support (otherwise rejected at instantiation); out-of-bounds `extract`/`replace` (`index >= N`) on `Simd`/`SimdMask` traps at runtime; `Simd::shift_{left,right}` and `Simd::shift_{left,right}_lanes` mask shift counts by `BITS - 1` (matching scalar `<<`/`>>`, never trapping); and `Simd::mul_add` permits hardware FMA or multiply-then-add. Violating alignment, valid-address, or mask bit-pattern preconditions is undefined behavior.
