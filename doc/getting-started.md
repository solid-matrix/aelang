# Getting Started with aelang

This guide walks through installing the `ae` toolchain, creating your first project, cross-compiling across operating systems, and adding official standard libraries from [`solid-matrix/ae`](https://github.com/solid-matrix/ae).

---

## 1. Install a Prebuilt Release

Download the archive for your host platform from [GitHub Releases](https://github.com/solid-matrix/aelang/releases):

- Windows: `aelang-<version>-windows-x86_64.zip` or `aelang-<version>-windows-aarch64.zip`
- Linux: `aelang-<version>-linux-x86_64.tar.gz` or `aelang-<version>-linux-aarch64.tar.gz`
- macOS: `aelang-<version>-macos-aarch64.tar.gz` or `aelang-<version>-macos-x86_64.tar.gz`

Extract the archive to any directory of your choice. Every release follows a relocatable 5-directory `$AE_HOME` layout:

```text
aelang-<version>-<platform>/
├── bin/ae(.exe)    # Compiler CLI
├── core/           # Built-in OS-independent core library
├── runtime/        # Built-in hosted runtime (trap, test runner, debug backtrace)
├── sysroot/        # Bundled target sysroots for cross-compilation
└── repo/           # Local package repository root (for solid-matrix/ae, etc.)
```

Add `bin/` to your `PATH`:

```powershell
# Windows (PowerShell)
$env:PATH = "C:\path\to\aelang\bin;$env:PATH"
ae version
```

```sh
# Linux / macOS
export PATH="/path/to/aelang/bin:$PATH"
ae version
```

`ae` automatically locates `core/`, `runtime/`, `sysroot/`, and `repo/` relative to `bin/ae` — setting `AE_HOME` is only needed if you relocate components separately.

---

## 2. Create and Run Your First Project

All builds in aelang are explicitly anchored by `project.ae.toml`. Use `ae init` to scaffold a minimal project:

```sh
ae init hello
cd hello
```

This creates:

```text
hello/
├── project.ae.toml
├── src/main.ae
└── test/main.test.ae
```

Build and run the executable on your host target:

```sh
ae run
```

To build a release executable without running it:

```sh
ae build --mode release
```

Outputs are written deterministically under `build/<target>/<mode>/out/`.

To initialize a library project (without `@entry`):

```sh
ae init mylib --lib
```

Libraries default to shared libraries (`.dll` / `.so` / `.dylib`); pass `--static` to produce a static archive (`.a` / `.lib`).

---

## 3. Cross-Compilation

Cross-compile to other operating systems and architectures using `--target`:

```sh
# Static Linux ELF executables (musl 1.2.5)
ae build --target linux-x86_64-musl --mode release
ae build --target linux-aarch64-musl --mode release

# Dynamic Linux ELF executables (glibc 2.28 ABI baseline)
ae build --target linux-x86_64-gnu --mode release

# Windows PE executables (MinGW-w64 UCRT, no third-party runtime DLLs)
ae build --target windows-x86_64-gnu --mode release
ae build --target windows-aarch64-gnu --mode release

# macOS Mach-O executables (libSystem)
ae build --target macos-aarch64-darwin --mode release
ae build --target macos-x86_64-darwin --mode release
```

### Targeting Specific CPU Microarchitectures

By default (`--cpu baseline`), binaries target the portable baseline ISA of each architecture. Pass `--cpu` to unlock wider SIMD/hardware instructions (evaluated at compile time by `@target_feature(...)`):

```sh
# Enable AVX2, FMA3, BMI2 on x86_64
ae build --mode release --cpu x86-64-v3

# Optimize for the current host CPU (when target arch matches host)
ae build --mode release --cpu native
```

### Windows MSVC Target

On Windows hosts with Visual Studio or the Windows SDK installed, you can also target MSVC directly:

```sh
ae build --target windows-x86_64-msvc --mode release
```

---

## 4. Installing Official Standard Libraries (`solid-matrix/ae`)

The built-in `core` library is intentionally minimal and OS-independent. Official libraries — `ae/ds`, `ae/math`, `ae/os`, `ae/crypto`, and `ae/testing` — live in [`solid-matrix/ae`](https://github.com/solid-matrix/ae).

Clone or unpack a matching release of `solid-matrix/ae` into `$AE_HOME/repo/ae`:

```sh
git clone https://github.com/solid-matrix/ae.git <ae_home>/repo/ae
```

Once present, projects can declare repository dependencies in `project.ae.toml`:

```toml
[dependency]
select = [
    { key = "ds", repo = "ae/ds" },
    { key = "math", repo = "ae/math" },
    { key = "os", repo = "ae/os" },
    { key = "testing", repo = "ae/testing", when = { test = true } },
]
```

And you can run the scaffolded `@test` suite immediately (`ae init` already wires `ae/testing` with `when = { test = true }`, so `ae build` / `ae run` work standalone while `ae test` uses `solid-matrix/ae`):

```sh
ae test
ae test --mode release -j 4
```

---

## 5. Essential `ae` Subcommands

| Command | Purpose |
| --- | --- |
| `ae init [path] [--lib]` | Scaffold a new application or library project |
| `ae fmt [paths...] [--check]` | Format `.ae` files according to canonical zero-config style |
| `ae doc [targets...]` | Batch-query and print public API documentation for `core` and project dependencies |
| `ae check` | Run full syntax, semantic, and layout/deployment checks without codegen |
| `ae build` | Compile, archive/link, and deploy outputs (`--mode`, `--target`, `--cpu`, `--static`, `--emit`) |
| `ae run [-- <args>...]` | Build and run an executable project, forwarding arguments |
| `ae test [--filter <str>]` | Build and run `@test` functions in isolated subprocesses |
| `ae clean` | Remove the project's build directory |
| `ae version` | Print toolchain version, host target, and resolved `$AE_HOME` paths |

Run `ae help <subcommand>` for full flag documentation.

---

## Next Steps

- Continue with the [Language Tour](tour.md) to learn aelang's syntax, memory model, permissions, `match`, generics, and C FFI in 10 minutes.
- Need formal rules? Consult the [Language Specification](spec.md).
- Want to hack on the compiler? See [Building from Source](building-from-source.md).
