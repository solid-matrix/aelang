# A 10-Minute Tour of aelang

aelang is designed so that **any function can be read and audited in isolation**, whether by a human engineer or an AI agent. There are no macros, no hidden allocations, no operator overloading, no exceptions, and no reverse type inference.

This tour covers the core constructs you need to read and write idiomatic aelang.

---

## 1. Values, Mutable Storage (`var`), and Assignment (`set`)

In aelang, `let` always introduces an **immutable binding**. To create mutable storage, initialize a binding with `var <expr>` — which produces a typed mutable reference `&T`. Reads dereference explicitly with `*`, and writes use the explicit `set` statement:

```ae
let limit: usize = 10u;       // immutable value (type: usize)
let count = var 0u;           // mutable storage (type: &usize)

while (*count < limit) {
    set count = *count + 1u;
}
```

Why? Because mutation is never hidden behind ordinary assignment syntax or shadowed bindings. Scanning for `var` and `set` tells you every write in a function.

For uninitialized stack buffers (zero initialization overhead), use `@uninit(T)`:

```ae
let scratch = var @uninit(Array$[u8, 1024u]);
```

---

## 2. Explicit Reference Permissions

Every data reference carries one of three explicit permissions:

| Type | Meaning |
| --- | --- |
| `&T` | Read-write reference |
| `&readonly T` | Read-only reference (cannot write through it) |
| `&writeonly T` | Write-only reference (ideal for out-parameters) |

Permissions only weaken safely (`&T` → `&readonly T` or `&writeonly T`) and never silently upgrade. Values (`T`) and references (`&T`) remain strictly distinct — there is no implicit address-taking, no implicit dereferencing, and nullable references are checked explicitly with `@is_null(ptr)` / `@null(&T)`. Member access (`.field`) and indexing (`[i]`) project references directly without copying:

```ae
@public
struct Counter {
    value: i64,
}

@public
func Counter::add(c: &Counter, delta: i64) {
    set c.value = *(c.value) + delta;
}

@public
func Counter::read(c: &readonly Counter): i64 {
    return *(c.value);
}

@public
func write_default(out: &writeonly i64) {
    set out = 42_i64;
}
```

---

## 3. Associated Functions and `->` Receiver Calls

Functions attached to a type (`Type::method(...)`) can be called either explicitly as `Counter::add(c, 5_i64)` or with the static receiver operator `->`:

```ae
let c = var Counter{ value = 10_i64 };
c->add(5_i64);          // identical to Counter::add(c, 5_i64)
let n = c->read();      // identical to Counter::read(c)
```

`->` performs zero dynamic dispatch, zero auto-ref, and zero auto-deref: it resolves the associated function on `T` (from either `T` or `&[readonly|writeonly] T`) and passes the left-hand expression **as-is** as the first argument.

---

## 4. `enum`, Closed `variant`, and Exhaustive `match`

`enum` defines a strongly typed integer enumeration with an explicit underlying integer type:

```ae
@public
enum Mode: u8 {
    Fast = 0_u8,
    Safe = 1_u8,
}
```

`variant` defines a closed tagged union with an explicit discriminant type. The `match` statement handles every branch exhaustively — and when matching a reference (`&Variant` or `&readonly Variant`), `as payload` **projects a reference straight into the payload** for zero-copy reading or in-place mutation:

```ae
@public
struct Rect {
    w: f64,
    h: f64,
}

@public
variant Shape: u8 {
    Circle: f64,
    Rect: Rect,
}

func scale_shape(s: &Shape, factor: f64) {
    match (s)
    ::Circle as radius {
        set radius = *radius * factor;
    }
    ::Rect as rect {
        set rect.w = *(rect.w) * factor;
        set rect.h = *(rect.h) * factor;
    }
}
```

Core error handling uses ordinary `variant` types — `Option$[T]`, `Result$[T]`, `Status`, `ResultWith$[T, E]`, and `StatusWith$[E]` (with explicit trap helpers such as `->value_or_trap()` and `->trap_if_error()`) — with zero language-level exceptions.

---

## 5. Lexical Cleanup (`defer`) and Deterministic `trap`

`defer` registers a statement or block to run in LIFO order whenever the enclosing lexical block exits via normal fallthrough, `return`, `break`, or `continue`:

```ae
let heap = var os::Heap::new();
defer heap->destroy();

let buf = var Buffer::new(heap->as_allocator());
defer buf->destroy();
```

Unrecoverable contract violations (such as out-of-bounds access, integer overflow, division by zero, or explicit `trap("reason")`) abort deterministically with a diagnostic message rather than invoking undefined behavior.

---

## 6. Arrays, Views, Slices, and Explicit Allocators

Fixed-size arrays, read-only views, and mutable slices are ordinary generic types in `core`:

- `Array$[T, N]` — fixed-length inline array (`N >= 1`)
- `View$[T]` — read-only pointer + length pair (`&readonly T`, `usize`)
- `Slice$[T]` — read-write pointer + length pair (`&T`, `usize`)
- `String` — read-only UTF-8 byte view (`&readonly u8`, `usize`)

Heap-using types (`Buffer`, `ds::List`, `ds::HashMap`, etc.) never allocate from a hidden global heap; they take an explicit `Allocator` value (such as stack-backed `FixedArena`, `os::Heap`, or `testing::MemoryChecker`).

---

## 7. Generics and `require` Constraints

Generic types and functions use explicit `$[...]` instantiation (no angle-bracket ambiguity) and explicit `require` clauses checked at instantiation time:

```ae
func contains$[T](items: View$[T], target: T): bool
    require T::equal(T, T): bool
{
    let i = var 0u;
    while (*i < items.len) {
        if (T::equal(*items->at(*i), target)) {
            return true;
        }
        set i = *i + 1u;
    }
    return false;
}
```

Compile-time queries such as `@sizeof(T)`, `@alignof(T)`, `@is_type(T, ...)`, and `@target_feature("avx2")` enable zero-cost specialization with compile-time dead-branch elimination.

---

## 8. Portable SIMD

`core::Simd$[T, N]` provides explicit, deterministic SIMD vectors (128 / 256 / 512-bit lanes) that lower directly to native vector instructions without relying on auto-vectorization guesswork:

```ae
let a = Simd$[f32, 4u]::splat(2.0_f32);
let b = Simd$[f32, 4u]::splat(3.0_f32);
let prod = a->mul(b);
let lane0 = prod->extract(0u); // 6.0_f32
```

Higher-level vector math operations (`sqrt`, `fma`, `floor`, `ceil`, `trunc`, `round_even`) live in `ae/math` under `math::simd::*`.

---

## 9. Direct C FFI

External functions and globals use `@import` / `@export` with an explicit calling convention (`cdecl` or `system`):

```ae
// Import a C function from a library key declared in project.ae.toml [library]
@internal @import(c, "puts")
func c_puts(s: &readonly u8) cdecl: i32;

// Export an aelang function with C ABI
@export("ae_double")
func exported_double(x: i32) cdecl: i32 {
    return x * 2_i32;
}
```

Because `struct` and `union` layouts match target C ABI rules directly and `Array$[T, N]` never silently decays to a pointer, C headers translate cleanly with zero hidden marshaling.

---

## 10. Program Entry Point and Tests

An application designates its single entry point with `@entry`:

```ae
@entry
func main() {
    // program starts here
}
```

Unit tests live under `test/**/*.test.ae` and are marked with `@test` (or `@expect_trap` to assert a deterministic trap):

```ae
@test
func test_counter() {
    let c = var Counter{ value = 1_i64 };
    c->add(41_i64);
    if (c->read() != 42_i64) {
        trap("expected 42");
    }
}
```

Run `ae test` to compile and execute all tests in isolated subprocesses.

---

## Next Steps

- Consult the full [Language Specification](spec.md) for complete grammar, memory/concurrency semantics, FFI rules, and `core` contracts.
- See [Getting Started](getting-started.md) for installation, cross-compilation, and official library setup.
