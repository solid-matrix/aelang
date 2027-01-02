# Building aelang from Source

The `aelang` compiler is implemented in **C17** (plus a single thin C++17 bridge file when linking static LLVM/LLD) and uses **CMake 3.24+**, **Ninja**, **Clang**, and **LLVM 18+** (LLVM 22.1.8 is used for official static releases).

---

## 1. Clone the Repository

Clone with `--recursive` to fetch the bundled `sysroot/` and `compiler/vendor/` submodules (`mimalloc`, `tomlc17`, `unity`):

```sh
git clone --recursive https://github.com/solid-matrix/aelang.git
cd aelang
```

If you already cloned without submodules:

```sh
git submodule update --init --recursive
```

---

## 2. Fast Development Build (Dynamic LLVM)

Development presets (`debug`, `release`, `asan`) dynamically link against a system LLVM installation (`LLVM >= 18`) for fast incremental linking.

### Prerequisites

- **Linux (Ubuntu/Debian)**:
  ```sh
  sudo apt-get update
  sudo apt-get install -y clang lld ninja-build cmake llvm-18 llvm-18-dev lld-18
  ```
- **macOS (Homebrew)**:
  ```sh
  brew install cmake ninja llvm
  ```
- **Windows**:
  - Visual Studio 2022/2026 (C++ workload with the **C++ Clang Compiler for Windows** component & Ninja — prefer VS's bundled Clang so its version stays aligned with MSVC STL headers) and an installed LLVM (`LLVM-C.lib` / `LLVM-C.dll`, via `LLVM_DIR` or `CMAKE_PREFIX_PATH`).

### Configure, Build, and Test

Pick the preset matching your host (`<os>-<arch>-<mode>`, e.g., `linux-x86_64-debug`, `macos-aarch64-debug`, `windows-x86_64-debug`):

```sh
cd compiler
cmake --preset <os>-<arch>-debug
cmake --build --preset <os>-<arch>-debug
ctest --preset <os>-<arch>-debug --output-on-failure
```

To run the ASan + UBSan suite with warnings as errors (Linux/macOS/Windows Clang):

```sh
cmake --preset <os>-<arch>-asan -DAE_WARNINGS_AS_ERRORS=ON
cmake --build --preset <os>-<arch>-asan
ctest --preset <os>-<arch>-asan --output-on-failure
```

> If CMake cannot locate LLVM automatically, pass `-DLLVM_DIR`:
> - Ubuntu/Debian (`llvm-18-dev`): `-DLLVM_DIR=/usr/lib/llvm-18/lib/cmake/llvm`
> - macOS (Homebrew): `-DLLVM_DIR=$(brew --prefix llvm)/lib/cmake/llvm`

---

## 3. Static Release Build (`release-static`)

Official releases use `AE_STATIC_LLVM=ON` to embed a trimmed static LLVM 22.1.8 + LLD directly inside the `ae` executable, eliminating all runtime compiler/linker dependencies.

### Step 1: Build the Trimmed Static LLVM + LLD Prefix

Reproducible helper scripts download LLVM source and build only the required `X86` and `AArch64` targets with RTTI, exceptions, tools, and optional third-party libraries disabled:

```sh
# Linux / macOS
bash ./compiler/scripts/build-llvm.sh
```

```powershell
# Windows (PowerShell, inside a VS Developer shell with Clang & Ninja on PATH)
.\compiler\scripts\build-llvm.ps1
```

The prefix installs to `compiler/.deps/llvm-22.1.8-static/<os>-<arch>` and is discovered automatically by CMake (override via `AE_LLVM_STATIC_DIR` or `-DLLVM_DIR`).

### Step 2: Build `ae` and Verify

```sh
cd compiler
cmake --preset <os>-<arch>-release-static
cmake --build --preset <os>-<arch>-release-static
ctest --preset <os>-<arch>-release-static --output-on-failure
```

The resulting standalone binary is written to:

```text
compiler/build/<os>-<arch>/release-static/bin/ae(.exe)
```

---

## 4. Running the `core` & `runtime` Test & Lint Matrix

From the repository root:

```sh
# Verify VERSION single source of truth
python3 compiler/scripts/bump-version.py --check

# Format & doc-comment lint on core and runtime
python3 compiler/scripts/ci-test.py lint \
  --ae compiler/build/<os>-<arch>/release-static/bin/ae \
  --core-dir core --runtime-dir runtime --include-core

# Run core & runtime tests on your host target
compiler/build/<os>-<arch>/release-static/bin/ae test \
  -p core --core-dir core --runtime-dir runtime --sysroot-dir sysroot --mode release -j 4
compiler/build/<os>-<arch>/release-static/bin/ae test \
  -p runtime --core-dir core --runtime-dir runtime --sysroot-dir sysroot --mode release -j 4
```

---

## 5. Packaging a Self-Contained Release Archive

Once `release-static` is built, package a relocatable `$AE_HOME` archive (`.zip` on Windows, `.tar.gz` on Linux/macOS) along with `SHA256SUMS.txt`:

```sh
python3 compiler/scripts/package-release.py --platforms <os>-<arch> --out-dir dist
```
