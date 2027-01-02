#!/usr/bin/env python3
"""
Package self-contained aelang release archives and SHA256SUMS.txt.

Expected prebuilt static binaries under compiler/build/<platform>/release-static/bin/ae(.exe).
Each archive follows the $AE_HOME 5-directory layout:
  aelang-<version>-<platform>/
  ├── README.md
  ├── bin/ae(.exe)
  ├── core/
  ├── runtime/
  ├── sysroot/
  └── repo/       (empty directory for user/official repository packages)
"""

from __future__ import annotations

import argparse
import hashlib
import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

IGNORED_NAMES = {".git", ".gitattributes", ".DS_Store", "Thumbs.db", "__pycache__", "build"}


def detect_version(version_file: Path) -> str:
    text = version_file.read_text(encoding="utf-8").strip()
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?", text):
        raise RuntimeError(f"Invalid version in {version_file}: {text!r}")
    return text


def find_strip_tool(platform: str) -> str | None:
    if platform.startswith("windows-"):
        return None
    candidates = ["llvm-strip"]
    if not sys.platform.startswith("win"):
        candidates.append("strip")
    for name in candidates:
        p = shutil.which(name)
        if p:
            return p
    # Also probe alongside clang if llvm-strip isn't directly on PATH
    clang = shutil.which("clang")
    if clang:
        sib = Path(clang).resolve().parent / ("llvm-strip.exe" if sys.platform.startswith("win") else "llvm-strip")
        if sib.is_file():
            return str(sib)
    return None


def strip_binary(src_bin: Path, dst_bin: Path, platform: str, enable_strip: bool) -> tuple[int, int, str]:
    shutil.copy2(src_bin, dst_bin)
    orig_size = dst_bin.stat().st_size
    if not enable_strip or platform.startswith("windows-"):
        return orig_size, orig_size, "skipped"

    tool = find_strip_tool(platform)
    if not tool:
        return orig_size, orig_size, "tool-not-found"

    args = [tool]
    if platform.startswith("macos-"):
        args.append("-x")
    else:
        args.append("--strip-all")
    args.append(str(dst_bin))

    proc = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"{tool} failed on {src_bin}: {proc.stderr.strip() or proc.stdout.strip()}")

    new_size = dst_bin.stat().st_size
    return orig_size, new_size, Path(tool).name


def render_release_readme(version: str, platform: str) -> bytes:
    is_win = platform.startswith("windows-")
    exe = "ae.exe" if is_win else "ae"
    path_hint = (
        f"  # PowerShell\n"
        f"  $env:PATH = \"<extract_dir>\\bin;$env:PATH\"\n"
        f"  ae version\n"
        if is_win
        else
        f"  export PATH=\"<extract_dir>/bin:$PATH\"\n"
        f"  ae version\n"
    )
    default_target = (
        f"{platform}-gnu" if platform.startswith("windows-")
        else f"{platform}-darwin" if platform.startswith("macos-")
        else f"{platform}-gnu"
    )
    text = f"""# aelang {version} ({platform})

Self-contained, zero-dependency release of the `ae` compiler toolchain.

## Directory Layout (`$AE_HOME`)

```text
aelang-{version}-{platform}/
├── bin/{exe:<14} # Standalone compiler + embedded LLVM & LLD
├── core/              # Built-in OS-independent core library
├── runtime/           # Built-in hosted runtime (trap, test runner, debug backtrace)
├── sysroot/           # 11 open-source target sysroots (musl / glibc 2.28 / MinGW-w64 UCRT / Darwin)
└── repo/              # Optional package repository root (empty by default)
```

`ae` automatically locates `core/`, `runtime/`, `sysroot/`, and `repo/` relative to `bin/{exe}`
(no `AE_HOME` environment variable required unless you relocate components).

## Quick Start

```text
{path_hint.rstrip()}
```

Default host target: `{default_target}`.

## Cross-Compilation Examples (Zero External Toolchain Needed)

```text
ae build -p <project> --target windows-x86_64-gnu
ae build -p <project> --target linux-x86_64-musl
ae build -p <project> --target linux-x86_64-gnu
ae build -p <project> --target macos-aarch64-darwin
```

`--target windows-x86_64-msvc` is also supported via embedded `lld-link` when native
MSVC / Windows SDK libraries are available (via VS install, `LIB`, or `AE_MSVC_SYSROOT`).

## Bundled Third-Party Components

- LLVM / LLD / compiler-rt (Apache-2.0 WITH LLVM-exception)
- mimalloc (MIT)
- tomlc17 (MIT)
- musl 1.2.5 (MIT)
- mingw-w64 v12.0.0 (ZPL 2.1 / Public Domain)
- glibc 2.28 link-time ABI stubs & CRT startup objects (LGPL-2.1-or-later with GCC/glibc runtime exception)
- Darwin `libSystem.tbd` via Zig (MIT)
"""
    return text.encode("utf-8")


def collect_tree_files(src_root: Path, arc_prefix: str) -> list[tuple[str, Path]]:
    items: list[tuple[str, Path]] = []
    for root, dirs, files in os.walk(src_root):
        dirs[:] = sorted(d for d in dirs if d not in IGNORED_NAMES)
        rel_dir = Path(root).relative_to(src_root)
        for fname in sorted(files):
            if fname in IGNORED_NAMES:
                continue
            fpath = Path(root) / fname
            rel_posix = (rel_dir / fname).as_posix() if str(rel_dir) != "." else fname
            items.append((f"{arc_prefix}/{rel_posix}", fpath))
    return items


def write_zip_release(
    archive_path: Path,
    top_dir: str,
    bin_name: str,
    staged_bin: Path,
    readme_bytes: bytes,
    core_files: list[tuple[str, Path]],
    runtime_files: list[tuple[str, Path]],
    sysroot_files: list[tuple[str, Path]],
) -> None:
    fixed_dt = (2026, 1, 1, 0, 0, 0)
    with zipfile.ZipFile(archive_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
        def add_dir(rel_dir: str) -> None:
            zi = zipfile.ZipInfo(f"{top_dir}/{rel_dir.rstrip('/')}/", date_time=fixed_dt)
            zi.external_attr = (0o40755 << 16) | 0x10
            zf.writestr(zi, b"")

        def add_bytes(rel_path: str, data: bytes, mode: int = 0o644) -> None:
            zi = zipfile.ZipInfo(f"{top_dir}/{rel_path}", date_time=fixed_dt)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.external_attr = (0o100000 | mode) << 16
            zf.writestr(zi, data)

        def add_file(rel_path: str, src_path: Path, mode: int = 0o644) -> None:
            add_bytes(rel_path, src_path.read_bytes(), mode=mode)

        add_bytes("README.md", readme_bytes, mode=0o644)
        add_file(f"bin/{bin_name}", staged_bin, mode=0o755)
        for rel_path, src_path in core_files:
            add_file(rel_path, src_path, mode=0o644)
        for rel_path, src_path in runtime_files:
            add_file(rel_path, src_path, mode=0o644)
        for rel_path, src_path in sysroot_files:
            add_file(rel_path, src_path, mode=0o644)
        add_dir("repo")


def write_targz_release(
    archive_path: Path,
    top_dir: str,
    bin_name: str,
    staged_bin: Path,
    readme_bytes: bytes,
    core_files: list[tuple[str, Path]],
    runtime_files: list[tuple[str, Path]],
    sysroot_files: list[tuple[str, Path]],
) -> None:
    fixed_mtime = 1767225600  # 2026-01-01T00:00:00Z
    created_dirs: set[str] = set()

    with tarfile.open(archive_path, "w:gz", compresslevel=9, format=tarfile.PAX_FORMAT) as tf:
        def ensure_dir(rel_dir: str) -> None:
            parts = [p for p in rel_dir.strip("/").split("/") if p]
            cur = top_dir
            if cur not in created_dirs:
                ti = tarfile.TarInfo(name=cur)
                ti.type = tarfile.DIRTYPE
                ti.mode = 0o755
                ti.mtime = fixed_mtime
                ti.uid = 0
                ti.gid = 0
                ti.uname = ""
                ti.gname = ""
                tf.addfile(ti)
                created_dirs.add(cur)
            for p in parts:
                cur = f"{cur}/{p}"
                if cur not in created_dirs:
                    ti = tarfile.TarInfo(name=cur)
                    ti.type = tarfile.DIRTYPE
                    ti.mode = 0o755
                    ti.mtime = fixed_mtime
                    ti.uid = 0
                    ti.gid = 0
                    ti.uname = ""
                    ti.gname = ""
                    tf.addfile(ti)
                    created_dirs.add(cur)

        def add_bytes(rel_path: str, data: bytes, mode: int = 0o644) -> None:
            parent = rel_path.rsplit("/", 1)[0] if "/" in rel_path else ""
            ensure_dir(parent)
            ti = tarfile.TarInfo(name=f"{top_dir}/{rel_path}")
            ti.type = tarfile.REGTYPE
            ti.mode = mode
            ti.size = len(data)
            ti.mtime = fixed_mtime
            ti.uid = 0
            ti.gid = 0
            ti.uname = ""
            ti.gname = ""
            tf.addfile(ti, io.BytesIO(data))

        def add_file(rel_path: str, src_path: Path, mode: int = 0o644) -> None:
            parent = rel_path.rsplit("/", 1)[0] if "/" in rel_path else ""
            ensure_dir(parent)
            st = src_path.stat()
            ti = tarfile.TarInfo(name=f"{top_dir}/{rel_path}")
            ti.type = tarfile.REGTYPE
            ti.mode = mode
            ti.size = st.st_size
            ti.mtime = fixed_mtime
            ti.uid = 0
            ti.gid = 0
            ti.uname = ""
            ti.gname = ""
            with src_path.open("rb") as f:
                tf.addfile(ti, f)

        add_bytes("README.md", readme_bytes, mode=0o644)
        add_file(f"bin/{bin_name}", staged_bin, mode=0o755)
        for rel_path, src_path in core_files:
            add_file(rel_path, src_path, mode=0o644)
        for rel_path, src_path in runtime_files:
            add_file(rel_path, src_path, mode=0o644)
        for rel_path, src_path in sysroot_files:
            add_file(rel_path, src_path, mode=0o644)
        ensure_dir("repo")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            chunk = f.read(1024 * 1024)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def discover_built_platforms(build_root: Path) -> list[str]:
    found: list[str] = []
    if not build_root.is_dir():
        return found
    for child in sorted(build_root.iterdir()):
        if not child.is_dir():
            continue
        plat = child.name
        exe = "ae.exe" if plat.startswith("windows-") else "ae"
        if (child / "release-static" / "bin" / exe).is_file():
            found.append(plat)
    return found


def main() -> int:
    script_dir = Path(__file__).resolve().parent
    compiler_root = script_dir.parent
    repo_root = compiler_root.parent
    build_root = compiler_root / "build"
    default_version = detect_version(repo_root / "VERSION")

    ap = argparse.ArgumentParser(description="Package self-contained aelang release archives.")
    ap.add_argument("--version", default=default_version, help=f"Release version (default: {default_version})")
    ap.add_argument(
        "--platforms",
        default="all",
        help="Comma-separated host platforms (e.g. windows-x86_64,linux-x86_64) or 'all' for auto-detected release-static builds",
    )
    ap.add_argument(
        "--out-dir",
        default="",
        help="Output directory for archives and SHA256SUMS.txt (default: <workspace>/aelang-releases/<version>)",
    )
    ap.add_argument("--no-strip", action="store_true", help="Disable stripping ELF/Mach-O release binaries")
    args = ap.parse_args()

    core_dir = repo_root / "core"
    runtime_dir = repo_root / "runtime"
    sysroot_dir = repo_root / "sysroot"
    if not (core_dir / "project.ae.toml").is_file():
        print(f"Error: core library not found at {core_dir}", file=sys.stderr)
        return 1
    if not (runtime_dir / "project.ae.toml").is_file():
        print(f"Error: runtime library not found at {runtime_dir}", file=sys.stderr)
        return 1
    if not sysroot_dir.is_dir():
        print(f"Error: sysroot directory not found at {sysroot_dir}", file=sys.stderr)
        return 1

    if args.platforms == "all":
        platforms = discover_built_platforms(build_root)
        if not platforms:
            print(f"Error: no release-static binaries found under {build_root}", file=sys.stderr)
            return 1
    else:
        platforms = [p.strip() for p in args.platforms.split(",") if p.strip()]

    out_dir = Path(args.out_dir).resolve() if args.out_dir else (repo_root.parent / "aelang-releases" / args.version).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    core_files = collect_tree_files(core_dir, "core")
    runtime_files = collect_tree_files(runtime_dir, "runtime")
    sysroot_files = collect_tree_files(sysroot_dir, "sysroot")
    print(f"Packaging aelang {args.version} -> {out_dir}")
    print(
        f"  core files: {len(core_files)}, runtime files: {len(runtime_files)}, "
        f"sysroot files: {len(sysroot_files)}"
    )

    produced: list[Path] = []
    with tempfile.TemporaryDirectory(prefix="aelang-pkg-") as tmp:
        tmp_dir = Path(tmp)
        for plat in platforms:
            is_win = plat.startswith("windows-")
            bin_name = "ae.exe" if is_win else "ae"
            src_bin = build_root / plat / "release-static" / "bin" / bin_name
            if not src_bin.is_file():
                print(f"Error: missing static binary for '{plat}': {src_bin}", file=sys.stderr)
                return 1

            staged_bin = tmp_dir / f"{plat}_{bin_name}"
            orig_sz, new_sz, strip_note = strip_binary(src_bin, staged_bin, plat, enable_strip=not args.no_strip)
            top_dir = f"aelang-{args.version}-{plat}"
            readme_bytes = render_release_readme(args.version, plat)

            if is_win:
                archive_path = out_dir / f"{top_dir}.zip"
                write_zip_release(
                    archive_path, top_dir, bin_name, staged_bin, readme_bytes,
                    core_files, runtime_files, sysroot_files,
                )
            else:
                archive_path = out_dir / f"{top_dir}.tar.gz"
                write_targz_release(
                    archive_path, top_dir, bin_name, staged_bin, readme_bytes,
                    core_files, runtime_files, sysroot_files,
                )

            arch_mb = archive_path.stat().st_size / (1024 * 1024)
            print(
                f"  [OK] {archive_path.name} ({arch_mb:.2f} MB) "
                f"[bin: {orig_sz / (1024 * 1024):.2f} MB -> {new_sz / (1024 * 1024):.2f} MB ({strip_note})]"
            )
            produced.append(archive_path)

    # Write SHA256SUMS.txt covering all archives in out_dir (sorted deterministically)
    all_archives = sorted(
        p for p in out_dir.iterdir()
        if p.is_file() and (p.name.endswith(".zip") or p.name.endswith(".tar.gz"))
    )
    sums_lines = [f"{sha256_file(p)}  {p.name}\n" for p in all_archives]
    sums_path = out_dir / "SHA256SUMS.txt"
    sums_path.write_text("".join(sums_lines), encoding="utf-8", newline="\n")
    print(f"  [OK] {sums_path.name} ({len(all_archives)} entries)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
