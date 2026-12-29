#!/usr/bin/env bash
# Build a minimal, self-contained static LLVM + LLD prefix (Plan A) for the aelang compiler
# on Linux / WSL / macOS.
#
# Usage:
#   ./compiler/scripts/build-llvm.sh
#   ./compiler/scripts/build-llvm.sh --version 22.1.8 --install-dir "$HOME/aelang-deps/llvm-22.1.8-static"
#   ./compiler/scripts/build-llvm.sh --source-dir /path/to/llvm-project-22.1.8.src

set -euo pipefail

VERSION="22.1.8"
TARGETS="X86;AArch64"
SOURCE_DIR=""
WORK_DIR=""
INSTALL_DIR=""
JOBS=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --version)     VERSION="$2"; shift 2 ;;
        --targets)     TARGETS="$2"; shift 2 ;;
        --source-dir)  SOURCE_DIR="$2"; shift 2 ;;
        --work-dir)    WORK_DIR="$2"; shift 2 ;;
        --install-dir) INSTALL_DIR="$2"; shift 2 ;;
        --jobs|-j)     JOBS="$2"; shift 2 ;;
        -h|--help)
            sed -n '2,10p' "$0"
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            exit 1
            ;;
    esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
COMPILER_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
REPO_ROOT="$(cd "${COMPILER_ROOT}/.." && pwd)"
RAW_OS="$(uname -s)"
RAW_ARCH="$(uname -m)"

case "${RAW_OS}" in
    Linux)  HOST_OS="linux" ;;
    Darwin) HOST_OS="macos" ;;
    *)      HOST_OS="$(printf '%s' "${RAW_OS}" | tr '[:upper:]' '[:lower:]')" ;;
esac

case "${RAW_ARCH}" in
    x86_64|amd64)  HOST_ARCH="x86_64" ;;
    aarch64|arm64) HOST_ARCH="aarch64" ;;
    i386|i686)     HOST_ARCH="x86" ;;
    *)             HOST_ARCH="${RAW_ARCH}" ;;
esac

HOST_ID="${HOST_OS}-${HOST_ARCH}"

if [[ -z "${JOBS}" ]]; then
    if command -v nproc >/dev/null 2>&1; then
        JOBS="$(nproc)"
    elif command -v sysctl >/dev/null 2>&1; then
        JOBS="$(sysctl -n hw.ncpu)"
    else
        JOBS="4"
    fi
fi

# Default work & install directories stay self-contained inside compiler/
if [[ -z "${WORK_DIR}" ]]; then
    WORK_DIR="${COMPILER_ROOT}/build/llvm-work/${HOST_ID}"
fi
if [[ -z "${INSTALL_DIR}" ]]; then
    INSTALL_DIR="${COMPILER_ROOT}/.deps/llvm-${VERSION}-static/${HOST_ID}"
fi

for tool in cmake ninja clang clang++ tar curl; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
        echo "Error: required tool '${tool}' not found in PATH." >&2
        exit 1
    fi
done

mkdir -p "${WORK_DIR}" "${INSTALL_DIR}"

# 1. Obtain or locate llvm-project source tree
if [[ -z "${SOURCE_DIR}" ]]; then
    TAR_NAME="llvm-project-${VERSION}.src.tar.xz"
    TAR_PATH="${WORK_DIR}/${TAR_NAME}"
    EXTRACT_DIR="${WORK_DIR}/llvm-project-${VERSION}.src"
    URL="https://github.com/llvm/llvm-project/releases/download/llvmorg-${VERSION}/${TAR_NAME}"

    if [[ ! -f "${EXTRACT_DIR}/llvm/CMakeLists.txt" ]]; then
        if [[ ! -f "${TAR_PATH}" ]]; then
            echo "==> Downloading ${URL} ..."
            curl -fL --retry 3 -o "${TAR_PATH}" "${URL}"
        fi
        echo "==> Extracting ${TAR_NAME} ..."
        tar -xf "${TAR_PATH}" -C "${WORK_DIR}"
    fi
    SOURCE_DIR="${EXTRACT_DIR}"
fi

if [[ -f "${SOURCE_DIR}/llvm/CMakeLists.txt" ]]; then
    LLVM_SRC="${SOURCE_DIR}/llvm"
elif [[ -f "${SOURCE_DIR}/CMakeLists.txt" ]]; then
    LLVM_SRC="${SOURCE_DIR}"
else
    echo "Error: could not find llvm/CMakeLists.txt under '${SOURCE_DIR}'." >&2
    exit 1
fi

BUILD_DIR="${WORK_DIR}/build-${VERSION}"

EXTRA_FLAGS=()
if [[ "${HOST_OS}" == "linux" ]]; then
    EXTRA_FLAGS+=(
        "-DCMAKE_C_FLAGS=-ffunction-sections -fdata-sections"
        "-DCMAKE_CXX_FLAGS=-ffunction-sections -fdata-sections"
    )
    if command -v ld.lld >/dev/null 2>&1; then
        EXTRA_FLAGS+=("-DLLVM_USE_LINKER=lld")
    fi
fi

echo "==> Configuring minimal static LLVM ${VERSION} (${HOST_ID}, targets: ${TARGETS})..."
cmake -G Ninja \
    -S "${LLVM_SRC}" \
    -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER=clang \
    -DCMAKE_CXX_COMPILER=clang++ \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_DIR}" \
    -DLLVM_TARGETS_TO_BUILD="${TARGETS}" \
    -DLLVM_ENABLE_PROJECTS="lld" \
    -DLLVM_BUILD_LLVM_DYLIB=OFF \
    -DLLVM_BUILD_LLVM_C_DYLIB=OFF \
    -DLLVM_LINK_LLVM_DYLIB=OFF \
    -DLLVM_INCLUDE_TOOLS=ON \
    -DLLVM_BUILD_TOOLS=OFF \
    -DLLD_BUILD_TOOLS=OFF \
    -DLLVM_INSTALL_UTILS=OFF \
    -DLLVM_BUILD_UTILS=OFF \
    -DLLVM_INCLUDE_UTILS=OFF \
    -DLLVM_INCLUDE_TESTS=OFF \
    -DLLVM_INCLUDE_EXAMPLES=OFF \
    -DLLVM_INCLUDE_BENCHMARKS=OFF \
    -DLLVM_INCLUDE_DOCS=OFF \
    -DLLVM_ENABLE_BINDINGS=OFF \
    -DLLVM_ENABLE_OCAMLDOC=OFF \
    -DLLVM_ENABLE_ASSERTIONS=OFF \
    -DLLVM_ENABLE_EH=OFF \
    -DLLVM_ENABLE_RTTI=OFF \
    -DLLVM_ENABLE_ZLIB=OFF \
    -DLLVM_ENABLE_ZSTD=OFF \
    -DLLVM_ENABLE_LIBXML2=OFF \
    -DLLVM_ENABLE_CURL=OFF \
    -DLLVM_ENABLE_HTTPLIB=OFF \
    -DLLVM_ENABLE_TERMINFO=OFF \
    -DLLVM_ENABLE_Z3_SOLVER=OFF \
    ${EXTRA_FLAGS[@]+"${EXTRA_FLAGS[@]}"}

echo "==> Building and installing static LLVM (${JOBS} parallel jobs)..."
cmake --build "${BUILD_DIR}" --target install -j "${JOBS}"

cat <<EOF

Minimal static LLVM ${VERSION} installed to:
  ${INSTALL_DIR}

Build aelang with this static LLVM (auto-discovered under compiler/.deps/):
  cd "${COMPILER_ROOT}"
  cmake --preset ${HOST_ID}-release-static
  cmake --build --preset ${HOST_ID}-release-static
  ctest --preset ${HOST_ID}-release-static --output-on-failure
EOF
