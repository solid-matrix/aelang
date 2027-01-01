<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="doc/assets/logo-dark.svg">
  <source media="(prefers-color-scheme: light)" srcset="doc/assets/logo-light.svg">
  <img alt="aelang logo" src="doc/assets/logo-light.svg" width="120">
</picture>

# aelang

**The Aequus Programming Language**

A deterministic, zero-magic systems programming language where every line can be audited in isolation — built for both humans and AI.

[![Release](https://img.shields.io/github/v/release/solid-matrix/aelang?include_prereleases&style=flat-square&color=2563eb&label=release)](https://github.com/solid-matrix/aelang/releases)
[![License](https://img.shields.io/badge/license-Apache--2.0-334155?style=flat-square)](LICENSE)
[![Platforms](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-0f766e?style=flat-square)](#supported-targets)
[![Status](https://img.shields.io/badge/status-early%20alpha-b45309?style=flat-square)](#project-status)

[Quick Start](#quick-start) · [Language Tour](doc/tour.md) · [Language Spec](doc/spec.md) · [Why aelang](#why-aelang) · [Targets](#supported-targets) · [Performance](#performance) · [Ecosystem](#ecosystem) · [Build from Source](doc/building-from-source.md)

</div>

---

**aelang** (from Latin *aequus* — flat, consistent, balanced) is a compiled systems programming language for infrastructure, compilers, engines, toolchains, and performance-critical native libraries.

Writing code is no longer the bottleneck — **reading, auditing, and trusting systems code** is. aelang is designed from first principles for **local reasoning, low cognitive load, and read-write asymmetry**: zero macros, zero operator overloading, zero hidden allocations, zero exceptions, and zero reverse type inference. Any reviewer — human or AI — can verify types, mutability, permissions, memory ownership, and control flow from a plain diff without an IDE.

## A Taste of aelang

```ae
variant Event: u8 {
    Done: u64,
    Failed: String,
}

struct Metrics {
    events: ds::List$[Event],
}

func Metrics::new(alloc: Allocator): Metrics {
    return Metrics{ events = ds::List$[Event]::new(alloc) };
}

func Metrics::destroy(m: &Metrics) {
    m.events->destroy();
}

func Metrics::record(m: &Metrics, ev: Event): Status {
    return m.events->push(ev);
}

func Metrics::summarize(m: &readonly Metrics): u64 {
    let events = m.events->as_view();
    let total_ms = var 0_u64;
    let i = var 0u;
    while (*i < events.len) {
        match (events->get(*i)->value_or_trap())
        ::Done as ms {
            set total_ms = *total_ms + ms;
        }
        ::Failed as reason {
            os::Console::eprintln(reason);
        }
        set i = *i + 1u;
    }
    return *total_ms;
}

@entry
func main() {
    let heap = var os::Heap::new();
    defer heap->destroy();

    let metrics = var Metrics::new(heap->as_allocator());
    defer metrics->destroy();

    metrics->record(Event::Done{ 12_u64 })->trap_if_error();
    metrics->record(Event::Failed{ "timeout" })->trap_if_error();

    let total = metrics->summarize(); // logs "timeout", returns 12
}
```

What you can verify from this snippet alone:
- **Explicit heap & lifecycle**: `os::Heap` is created and passed explicitly as an `Allocator` (`heap->as_allocator()`), with `defer` releasing `metrics` and `heap` deterministically in LIFO order — no hidden global heap or destructors.
- **Associated functions & static `->` calls**: methods are ordinary associated functions (`Metrics::record`, `Metrics::summarize`) called via chainable static receiver syntax (`metrics->record(...)`, `events->get(*i)->value_or_trap()`) with zero dynamic dispatch or implicit deref.
- **Explicit storage, mutation & permissions**: `var` allocates mutable storage (`&T`), `set` marks every write, `&Metrics` vs `&readonly Metrics` enforces mutability in the signature, and `m.events->as_view()` borrows a zero-copy `View$[Event]`.
- **Zero hidden control flow**: fallible operations return ordinary closed `variant` values (`Status` / `Result$[T]`), `match` exhaustively unpacks every case, and unrecoverable contract violations abort explicitly via `->trap_if_error()` or `->value_or_trap()`.

## Why aelang?

- **Built for AI & Fast to Learn**
  The language is intentionally small, orthogonal, and lightweight, with a compact, self-contained specification. AI coding agents can absorb the entire ruleset in a minimal context window without relying on noisy pretraining recall, and experienced C or systems developers can learn the whole language in an afternoon.
- **Audit-First & Locally Understandable**
  Designed for minimal global context: no macros, no operator overloading, no reverse type inference, and no hidden dialects. Because types flow strictly forward and every signature is self-describing, both human reviewers and AI agents can understand and audit any function from a plain diff without an IDE.
- **Explicit & Highly Deterministic**
  A strict **value-vs-reference split** keeps storage, mutation, and permissions completely explicit (`var`, `set`, `*`, `&`, `&readonly`, `&writeonly`) — with zero hidden heap allocations, zero exceptions, and zero implicit destructors (`Allocator`, `defer`). Checked arithmetic, bounds checks, exhaustive `match`, and deterministic `trap` tightly bound undefined behavior.
- **Full Systems Capability**
  Flat, unboxed value aggregates with direct control over struct/union layout, alignment, uninitialized memory (`@uninit`), and portable `Simd$[T, N]` vectors; first-class C ABI FFI (`@import` / `@export`, `cdecl`, `system`) for OS APIs and native C libraries with zero wrapper overhead; and built-in cross-compilation across Windows, Linux, and macOS.
- **C-Class Native Performance**
  Zero garbage collector, zero hidden runtime, whole-program optimization in `--mode release`, and explicit `--cpu` microarchitecture targeting — delivering C/C++-class native throughput on SIMD, cryptography, and systems workloads.
- **Fast, Unified & AI-Ready Toolchain**
  One unified CLI (`ae`) replaces external build-system sprawl with a fast, staged fail-fast build pipeline and incremental object caching. Zero-config `ae fmt` eliminates style noise from diffs and LLM contexts, clean plain-text/CommonMark output keeps feedback token-efficient (with optional JSONL for automation), and the toolchain is designed around explicit conventions and dedicated AI write-and-audit workflows (`ae guide`, `ae audit`, and live batch `ae doc`).

## Quick Start

### 1. Install `ae`

Download the prebuilt archive for your host platform from [GitHub Releases](https://github.com/solid-matrix/aelang/releases), extract it anywhere, and add its `bin/` directory to your `PATH`:

```sh
ae version
```

See [Getting Started](doc/getting-started.md) for platform details and `$AE_HOME` layout.

### 2. Create, Run, and Cross-Compile Your First Project

```sh
ae init hello
cd hello
ae run
```

Cross-compile the same project for other operating systems and architectures with `--target`:

```sh
ae build --target linux-x86_64-musl --mode release
ae build --target linux-aarch64-gnu --mode release
ae build --target windows-x86_64-gnu --mode release
ae build --target macos-aarch64-darwin --mode release
```

## Supported Targets

| OS | Architectures | ABI | Notes |
| --- | --- | --- | --- |
| **Linux** | `x86`, `x86_64`, `aarch64` | `musl` | Static linking (`musl 1.2.5`) |
| **Linux** | `x86`, `x86_64`, `aarch64` | `gnu` | Dynamic linking (`glibc 2.28` ABI baseline) |
| **Windows** | `x86`, `x86_64`, `aarch64` | `gnu` | MinGW-w64 UCRT (default host target on Windows) |
| **Windows** | `x86`, `x86_64`, `aarch64` | `msvc` | Native MSVC / Windows SDK libraries |
| **macOS** | `x86_64`, `aarch64` | `darwin` | `libSystem` (macOS SDK for system frameworks) |

## Performance

Measured on an **Intel Core i7-12700** (Windows x86_64), comparing `ae --mode release --cpu native` against **Clang 22.1.8** (`-O3`, `-march=native`, `x86_64-pc-windows-msvc`) across two standard cross-language benchmark suites, with interleaved trials, warm-up excluded, and verified output parity.

Runtime columns report median milliseconds (**lower is better**); **Efficiency** is relative to `C/C++ -O3 = 100%` (**higher is faster**).

### [Are We Fast Yet](https://github.com/smarr/are-we-fast-yet) (All 14 Benchmarks)

Baseline: C++ `-O3 -flto` (`100%`). `aelang` CRT uses the same OS CRT `malloc`/`free` as C++; `aelang` `os::Heap` uses the explicit slab allocator from `ae/os`.

| Benchmark | C++ `-O3 + LTO` (ms) | `aelang` CRT (ms) | `aelang` `os::Heap` (ms) | Efficiency (CRT / `os::Heap`) |
| --- | ---: | ---: | ---: | :---: |
| Bounce | 9.79 | 8.23 | **8.13** | 119% / **120%** |
| List | 14.67 | 14.63 | **13.47** | 100% / **109%** |
| Mandelbrot | 28.47 | **28.32** | 28.36 | **101%** / 100% |
| NBody | 8.00 | 8.24 | 8.30 | 97% / 96% |
| Permute | 14.48 | 14.73 | **14.12** | 98% / **103%** |
| Queens | 7.65 | 8.45 | 8.13 | 91% / 94% |
| Sieve | 13.60 | **12.14** | 12.47 | **112%** / 109% |
| Storage | 258.22 | 260.30 | **236.03** | 99% / **109%** |
| Towers | 12.45 | 10.41 | **10.26** | 120% / **121%** |
| CD | 40.14 | 45.23 | 41.53 | 89% / 97% |
| DeltaBlue | 16.83 | 16.29 | **13.16** | 103% / **128%** |
| Havlak | 110.83 | 112.10 | **61.52** | 99% / **180%** |
| Json | 42.28 | 41.53 | **31.06** | 102% / **136%** |
| Richards | 58.85 | **29.55** | 29.70 | **199%** / 198% |
| **Geomean (All 14)** | — | — | — | **107%** / **118%** |

### [Kostya Benchmarks](https://github.com/kostya/benchmarks)

Baseline: C / C++ `-O3` (`100%`).

| Benchmark | C / C++ `-O3` (ms) | `aelang` (ms) | Efficiency |
| --- | ---: | ---: | :---: |
| `matmul` (`1500×1500 f64`)¹ | 1,623.0 | **1,623.1** | **100%** |
| `base64` (`131 KB × 8192`)² | 1,079.3 | **1,003.0** | **108%** |
| `brainfuck` (`bench.b`) | 1,203.6 | 1,220.8 | 99% |
| `brainfuck` (`mandel.b`) | 12,734.6 | **12,546.2** | **102%** |
| `primes` (`5M Atkin + Trie`) | 67.4 | 68.5 | 98% |
| **Geomean (All 5)** | — | — | **101%** |

> ¹ `clang` defaults to `-ffp-contract=on` (2,924.4 ms on Alder Lake due to scalar FMA dependency latency); baseline uses `-ffp-contract=off` (1,623.0 ms) to match `aelang`'s strict IEEE 754 `mul + add` semantics.
> ² Upstream `base64` discards the loop output buffer so `clang -O3` dead-code-eliminates work (517.4 ms); baseline adds a `volatile` sink (`no-DCE`, 1,079.3 ms) so both execute the full encode/decode loops.

## Ecosystem

| Repository | Description |
| --- | --- |
| [**`solid-matrix/aelang`**](https://github.com/solid-matrix/aelang) | This repository: the `ae` compiler, built-in `core` library, and bundled target sysroots. |
| [**`solid-matrix/ae`**](https://github.com/solid-matrix/ae) | Official standard libraries: `ds` (List, HashMap, HashSet, Deque, BinaryHeap, BitSet, SlotMap), `math` (scalar & SIMD), `os`, `crypto`, and `testing` (with `MemoryChecker`). |

## Project Status

> **Early Alpha (Pre-1.0)**: The core language, compiler backend, and cross-compilation pipeline are working and actively tested across Windows, Linux, and macOS, while diagnostics, tooling, and standard libraries are still evolving. Expect breaking changes before 1.0.

**Working today**
- [x] Full compiler pipeline (`project` → `syntax` → `semantic` → `ir` → `cli`) with incremental object caching
- [x] Out-of-the-box cross-compilation across Windows, Linux, and macOS (`x86`, `x86_64`, `aarch64`)
- [x] Debug info emission (`DWARF v4` on Linux/macOS/MinGW, `CodeView` / `.pdb` on Windows MSVC)
- [x] Built-in `core` library, portable `Simd$[T, N]`, C FFI, `ae fmt`, `ae doc`, and isolated `ae test` runner
- [x] Official standard libraries (`ds`, `math`, `os`, `crypto`, `testing`) in [`solid-matrix/ae`](https://github.com/solid-matrix/ae)

**Actively in progress**
- [ ] Rich diagnostics with fix-it hints, compact plain-text output, and parser error recovery
- [ ] AI-native CLI workflows: version-locked `ae guide`, semantic risk analyzer `ae audit`, and live batch-query `ae doc`
- [ ] Dynamic safety verification in `ae test` (ASan/TSan sanitizers, coverage, and fuzzing integration)
- [ ] Shared semantic kernel powering `ae lsp`, `ae mcp`, and editor tooling
- [ ] Expanded standard libraries (`net`, `path`, `text`, `json`)

## Building from Source

The compiler is written in **C17** and builds with CMake 3.24+, Ninja, and Clang:

```sh
git clone --recursive https://github.com/solid-matrix/aelang.git
cd aelang/compiler

cmake --preset <os>-<arch>-debug
cmake --build --preset <os>-<arch>-debug
ctest --preset <os>-<arch>-debug --output-on-failure
```

See [Building from Source](doc/building-from-source.md) for prerequisites, static release builds, and packaging.

## Documentation

- [Getting Started](doc/getting-started.md) — installation, project workflow, cross-compilation, and official libraries
- [Language Tour](doc/tour.md) — a 10-minute walkthrough of aelang's syntax, memory model, permissions, `match`, generics, SIMD, and C FFI
- [Language Specification](doc/spec.md) — authoritative reference for grammar, static semantics, memory & concurrency models, FFI, and `core` contracts
- [Building from Source](doc/building-from-source.md) — prerequisites, CMake presets, release builds, and test suites
- [Contributing](CONTRIBUTING.md) — development workflow, formatting, and verification guidelines

## License & Acknowledgments

**aelang** is licensed under the [Apache License 2.0](LICENSE).

Prebuilt release archives bundle third-party open-source components under their respective licenses:
- [LLVM / LLD / compiler-rt](https://llvm.org/) — Apache-2.0 WITH LLVM-exception
- [mimalloc](https://github.com/microsoft/mimalloc) & [tomlc17](https://github.com/cktan/tomlc17) — MIT
- [musl](https://musl.libc.org/) — MIT · [mingw-w64](https://www.mingw-w64.org/) — ZPL 2.1 / Public Domain
- [glibc](https://www.gnu.org/software/libc/) 2.28 ABI link stubs — LGPL-2.1-or-later with GCC/glibc runtime exception
- Darwin `libSystem.tbd` via [Zig](https://ziglang.org/) — MIT
