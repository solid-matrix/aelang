<#
.SYNOPSIS
    Build a minimal, self-contained static LLVM prefix (Plan A) for the aelang compiler on Windows.

.DESCRIPTION
    Compiles LLVM + LLD from official llvm-project source with only X86 and AArch64 targets,
    disabling all external third-party dependencies (zlib, zstd, libxml2, curl, DIA SDK),
    LLVM CLI tools, tests, RTTI, and exceptions, using static MSVC CRT (/MT) to match `ae` release-static.

.EXAMPLE
    .\compiler\scripts\build-llvm.ps1
    .\compiler\scripts\build-llvm.ps1 -Version 22.1.8 -InstallDir D:\aelang-space\aelang\compiler\.deps\llvm-22.1.8-static\windows-x86_64
    .\compiler\scripts\build-llvm.ps1 -SourceDir D:\src\llvm-project-22.1.8.src
#>
[CmdletBinding()]
param(
    [string]$Version = "22.1.8",
    [string]$Targets = "X86;AArch64",
    [string]$SourceDir = "",
    [string]$WorkDir = "",
    [string]$InstallDir = "",
    [int]$Jobs = [Environment]::ProcessorCount
)

$ErrorActionPreference = "Stop"

$CompilerRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path

$HostArch = switch ([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString().ToLowerInvariant()) {
    "x64"   { "x86_64" }
    "arm64" { "aarch64" }
    "x86"   { "x86" }
    default { "x86_64" }
}
$HostId = "windows-$HostArch"

if ([string]::IsNullOrWhiteSpace($WorkDir)) {
    $WorkDir = Join-Path $CompilerRoot "build\llvm-work\$HostId"
}
if ([string]::IsNullOrWhiteSpace($InstallDir)) {
    $InstallDir = Join-Path $CompilerRoot ".deps\llvm-$Version-static\$HostId"
}

foreach ($tool in @("cmake", "ninja", "clang", "clang++")) {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw "Required tool '$tool' not found in PATH."
    }
}

New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null
New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null

# 1. Obtain or locate llvm-project source tree
if ([string]::IsNullOrWhiteSpace($SourceDir)) {
    $TarName = "llvm-project-$Version.src.tar.xz"
    $TarPath = Join-Path $WorkDir $TarName
    $ExtractDir = Join-Path $WorkDir "llvm-project-$Version.src"
    $Url = "https://github.com/llvm/llvm-project/releases/download/llvmorg-$Version/$TarName"

    if (-not (Test-Path (Join-Path $ExtractDir "llvm\CMakeLists.txt"))) {
        if (-not (Test-Path $TarPath)) {
            Write-Host "==> Downloading $Url ..."
            & curl.exe -fL --retry 3 -o $TarPath $Url
            if ($LASTEXITCODE -ne 0) { throw "Failed to download $Url" }
        }
        Write-Host "==> Extracting $TarName ..."
        & tar.exe -xf $TarPath -C $WorkDir
        if ($LASTEXITCODE -ne 0) { throw "Failed to extract $TarPath" }
    }
    $SourceDir = $ExtractDir
}

$LlvmSrc = if (Test-Path (Join-Path $SourceDir "llvm\CMakeLists.txt")) {
    Join-Path $SourceDir "llvm"
} elseif (Test-Path (Join-Path $SourceDir "CMakeLists.txt")) {
    $SourceDir
} else {
    throw "Could not find llvm/CMakeLists.txt under '$SourceDir'."
}

$BuildDir = Join-Path $WorkDir "build-$Version"
$LlvmSrcCMake = $LlvmSrc -replace '\\', '/'
$BuildDirCMake = $BuildDir -replace '\\', '/'
$InstallDirCMake = $InstallDir -replace '\\', '/'

$CmakeArgs = @(
    "-G", "Ninja",
    "-S", $LlvmSrcCMake,
    "-B", $BuildDirCMake,
    "-DCMAKE_BUILD_TYPE=Release",
    "-DCMAKE_C_COMPILER=clang",
    "-DCMAKE_CXX_COMPILER=clang++",
    "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded",
    "-DCMAKE_INSTALL_PREFIX=$InstallDirCMake",
    "-DLLVM_TARGETS_TO_BUILD=$Targets",
    "-DLLVM_ENABLE_PROJECTS=lld",
    "-DLLVM_BUILD_LLVM_DYLIB=OFF",
    "-DLLVM_BUILD_LLVM_C_DYLIB=OFF",
    "-DLLVM_LINK_LLVM_DYLIB=OFF",
    "-DLLVM_INCLUDE_TOOLS=ON",
    "-DLLVM_BUILD_TOOLS=OFF",
    "-DLLD_BUILD_TOOLS=OFF",
    "-DLLVM_INSTALL_UTILS=OFF",
    "-DLLVM_BUILD_UTILS=OFF",
    "-DLLVM_INCLUDE_UTILS=OFF",
    "-DLLVM_INCLUDE_TESTS=OFF",
    "-DLLVM_INCLUDE_EXAMPLES=OFF",
    "-DLLVM_INCLUDE_BENCHMARKS=OFF",
    "-DLLVM_INCLUDE_DOCS=OFF",
    "-DLLVM_ENABLE_BINDINGS=OFF",
    "-DLLVM_ENABLE_OCAMLDOC=OFF",
    "-DLLVM_ENABLE_ASSERTIONS=OFF",
    "-DLLVM_ENABLE_EH=OFF",
    "-DLLVM_ENABLE_RTTI=OFF",
    "-DLLVM_ENABLE_ZLIB=OFF",
    "-DLLVM_ENABLE_ZSTD=OFF",
    "-DLLVM_ENABLE_LIBXML2=OFF",
    "-DLLVM_ENABLE_CURL=OFF",
    "-DLLVM_ENABLE_HTTPLIB=OFF",
    "-DLLVM_ENABLE_TERMINFO=OFF",
    "-DLLVM_ENABLE_Z3_SOLVER=OFF",
    "-DLLVM_ENABLE_DIA_SDK=OFF",
    "-DLLVM_ENABLE_PDB=OFF"
)

if (Get-Command "lld-link" -ErrorAction SilentlyContinue) {
    $CmakeArgs += "-DLLVM_USE_LINKER=lld"
}

Write-Host "==> Configuring minimal static LLVM $Version (targets: $Targets)..."
& cmake @CmakeArgs
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }

Write-Host "==> Building and installing static LLVM ($Jobs parallel jobs)..."
& cmake --build $BuildDir --target install -j $Jobs
if ($LASTEXITCODE -ne 0) { throw "LLVM build/install failed." }

Write-Host ""
Write-Host "Minimal static LLVM $Version installed to:"
Write-Host "  $InstallDir"
Write-Host ""
Write-Host "Build aelang with this static LLVM (auto-discovered under compiler/.deps/):"
Write-Host "  cd '$CompilerRoot'"
Write-Host "  cmake --preset $HostId-release-static"
Write-Host "  cmake --build --preset $HostId-release-static"
Write-Host "  ctest --preset $HostId-release-static --output-on-failure"
