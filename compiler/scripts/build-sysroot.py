#!/usr/bin/env python3
"""
Build reproducible, self-contained open-source target sysroots for the aelang toolchain.

Produces $AE_HOME/sysroot/<target>/ for 11 zero-dependency targets:
  - linux-{x86_64,aarch64,x86}-musl    (musl 1.2.5 + LLVM compiler-rt builtins)
  - linux-{x86_64,aarch64,x86}-gnu     (glibc 2.28 pinned stub DSOs + Scrt1/crti/crtn + compiler-rt)
  - windows-{x86_64,aarch64,x86}-gnu   (mingw-w64 v12.0.0 UCRT + Win32 import libs + compiler-rt)
  - macos-{aarch64,x86_64}-darwin      (libSystem.tbd + compiler-rt builtins)

Zero symlinks are written to the output sysroot so the directory can be shared
identically across Windows (NTFS), Linux/WSL, and macOS.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.request
from pathlib import Path

MUSL_VERSION = "1.2.5"
MINGW_VERSION = "12.0.0"
GLIBC_TAG = "glibc-2.28"

# Core Win32 system import libraries copied from mingw-w64 UCRT build into each windows-*-gnu sysroot.
WINDOWS_CORE_LIBS = [
    "libmingw32.a",
    "libmingwex.a",
    "libmoldname.a",
    "libucrtbase.a",
    "libucrt.a",
    "libkernel32.a",
    "libntdll.a",
    "libadvapi32.a",
    "libbcrypt.a",
    "libws2_32.a",
    "libuser32.a",
    "libgdi32.a",
    "libshell32.a",
    "libole32.a",
    "liboleaut32.a",
    "libuuid.a",
    "libpsapi.a",
    "libcrypt32.a",
    "libiphlpapi.a",
    "libshlwapi.a",
    "libwinmm.a",
    "libopengl32.a",
    "libdbghelp.a",
    "libversion.a",
    "libimm32.a",
    "libsetupapi.a",
    "libcomdlg32.a",
    "libcomctl32.a",
    "libsecur32.a",
    "libnetapi32.a",
    "libdnsapi.a",
    "libdwmapi.a",
    "libuxtheme.a",
    "libd3d11.a",
    "libdxgi.a",
    "libmsvcrt.a",
]

# Freestanding compiler-rt builtins required across targets (no OS headers needed).
COMPILER_RT_GENERIC = [
    "absvdi2.c", "absvsi2.c", "absvti2.c",
    "adddf3.c", "addsf3.c", "addvdi3.c", "addvsi3.c", "addvti3.c",
    "ashldi3.c", "ashlti3.c", "ashrdi3.c", "ashrti3.c",
    "bswapdi2.c", "bswapsi2.c",
    "clzdi2.c", "clzsi2.c", "clzti2.c",
    "cmpdi2.c", "cmpti2.c", "comparedf2.c", "comparesf2.c",
    "ctzdi2.c", "ctzsi2.c", "ctzti2.c",
    "divdc3.c", "divdf3.c", "divdi3.c", "divmoddi4.c", "divmodsi4.c", "divmodti4.c",
    "divsc3.c", "divsf3.c", "divsi3.c", "divti3.c",
    "extendsfdf2.c", "ffsdi2.c", "ffssi2.c", "ffsti2.c",
    "fixdfdi.c", "fixdfsi.c", "fixdfti.c", "fixsfdi.c", "fixsfsi.c", "fixsfti.c",
    "fixunsdfdi.c", "fixunsdfsi.c", "fixunsdfti.c", "fixunssfdi.c", "fixunssfsi.c", "fixunssfti.c",
    "floatdidf.c", "floatdisf.c", "floatsidf.c", "floatsisf.c", "floattidf.c", "floattisf.c",
    "floatundidf.c", "floatundisf.c", "floatunsidf.c", "floatunsisf.c", "floatuntidf.c", "floatuntisf.c",
    "fp_mode.c", "int_util.c",
    "lshrdi3.c", "lshrti3.c",
    "moddi3.c", "modsi3.c", "modti3.c",
    "muldc3.c", "muldf3.c", "muldi3.c", "mulodi4.c", "mulosi4.c", "muloti4.c",
    "mulsc3.c", "mulsf3.c", "multi3.c", "mulvdi3.c", "mulvsi3.c", "mulvti3.c",
    "negdf2.c", "negdi2.c", "negsf2.c", "negti2.c", "negvdi2.c", "negvsi2.c", "negvti2.c",
    "paritydi2.c", "paritysi2.c", "parityti2.c",
    "popcountdi2.c", "popcountsi2.c", "popcountti2.c",
    "powidf2.c", "powisf2.c",
    "subdf3.c", "subsf3.c", "subvdi3.c", "subvsi3.c", "subvti3.c",
    "truncdfsf2.c",
    "ucmpdi2.c", "ucmpti2.c",
    "udivdi3.c", "udivmoddi4.c", "udivmodsi4.c", "udivmodti4.c", "udivsi3.c", "udivti3.c",
    "umoddi3.c", "umodsi3.c", "umodti3.c",
]

# IEEE 754 binary128 (TFmode / long double on Linux AArch64) soft-float builtins.
# Required by musl's vfprintf/frexpl and any AArch64 Linux code using long double.
COMPILER_RT_TF = [
    "addtf3.c",
    "comparetf2.c",
    "divtc3.c",
    "divtf3.c",
    "extenddftf2.c",
    "extendhftf2.c",
    "extendsftf2.c",
    "fixtfdi.c",
    "fixtfsi.c",
    "fixtfti.c",
    "fixunstfdi.c",
    "fixunstfsi.c",
    "fixunstfti.c",
    "floatditf.c",
    "floatsitf.c",
    "floattitf.c",
    "floatunditf.c",
    "floatunsitf.c",
    "floatuntitf.c",
    "multc3.c",
    "multf3.c",
    "powitf2.c",
    "subtf3.c",
    "trunctfdf2.c",
    "trunctfhf2.c",
    "trunctfsf2.c",
]

# Minimal PIE startup assembly for glibc 2.28+ (calls __libc_start_main with main, argc, argv).
GLIBC_SCRT1_X86_64 = r"""
.text
.globl _start
.type _start, @function
_start:
    xorl %ebp, %ebp
    movq %rdx, %r9
    popq %rsi
    movq %rsp, %rdx
    andq $-16, %rsp
    pushq %rax
    pushq %rsp
    xorl %r8d, %r8d
    xorl %ecx, %ecx
    movq main@GOTPCREL(%rip), %rdi
    call __libc_start_main@PLT
    hlt
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
"""

GLIBC_SCRT1_AARCH64 = r"""
.text
.globl _start
.type _start, @function
_start:
    mov x29, #0
    mov x30, #0
    mov x5, x0
    ldr x1, [sp]
    add x2, sp, #8
    mov x6, sp
    mov x3, #0
    mov x4, #0
    adrp x0, :got:main
    ldr x0, [x0, :got_lo12:main]
    bl __libc_start_main
    brk #0
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
"""

GLIBC_SCRT1_I386 = r"""
.text
.globl _start
.type _start, @function
_start:
    xorl %ebp, %ebp
    popl %esi
    movl %esp, %ecx
    andl $-16, %esp
    pushl %eax
    pushl %esp
    pushl %edx
    call .Lget_pc
.Lget_pc:
    popl %ebx
    addl $_GLOBAL_OFFSET_TABLE_+(. - .Lget_pc), %ebx
    pushl $0
    pushl $0
    pushl %ecx
    pushl %esi
    pushl main@GOT(%ebx)
    call __libc_start_main@PLT
    hlt
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
"""

GLIBC_CRTI = r"""
.section .init,"ax",@progbits
.globl _init
.type _init, @function
_init:
.section .fini,"ax",@progbits
.globl _fini
.type _fini, @function
_fini:
.section .note.GNU-stack,"",@progbits
"""

GLIBC_CRTN_X86 = r"""
.section .init,"ax",@progbits
    ret
.section .fini,"ax",@progbits
    ret
.section .note.GNU-stack,"",@progbits
"""

GLIBC_CRTN_AARCH64 = r"""
.section .init,"ax",@progbits
    ret
.section .fini,"ax",@progbits
    ret
.section .note.GNU-stack,"",@progbits
"""


def run(cmd: list[str], cwd: Path | None = None, env: dict[str, str] | None = None) -> None:
    res = subprocess.run(cmd, cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if res.returncode != 0:
        print(f"COMMAND FAILED ({res.returncode}): {' '.join(cmd)}", file=sys.stderr)
        print(res.stdout[-4000:], file=sys.stderr)
        raise RuntimeError(f"Command failed: {cmd[0]}")


def detect_aelang_version() -> str:
    version_file = Path(__file__).resolve().parents[2] / "VERSION"
    if version_file.is_file():
        v = version_file.read_text(encoding="utf-8").strip()
        if v:
            return v
    return "dev"


AELANG_VERSION = detect_aelang_version()


def download(url: str, dest: Path, retries: int = 6) -> None:
    if dest.exists() and dest.stat().st_size > 0:
        return
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".tmp")
    for attempt in range(1, retries + 1):
        try:
            req = urllib.request.Request(
                url, headers={"User-Agent": f"aelang-sysroot-builder/{AELANG_VERSION}"}
            )
            with urllib.request.urlopen(req, timeout=60) as r, open(tmp, "wb") as f:
                shutil.copyfileobj(r, f)
            tmp.replace(dest)
            return
        except Exception as e:
            if tmp.exists():
                tmp.unlink()
            if attempt == retries:
                raise RuntimeError(f"Failed to download {url}: {e}") from e
            wait = min(2 * attempt, 10)
            print(f"  retry {attempt}/{retries} for {url} after {wait}s ({e})")
            time.sleep(wait)


def build_compiler_rt_builtins(
    builtins_dir: Path,
    work_dir: Path,
    out_lib: Path,
    llvm_triple: str,
    arch: str,
    is_windows: bool,
    is_macos: bool,
    jobs: int,
    extra_include: Path | None = None,
) -> None:
    if out_lib.exists() and out_lib.stat().st_size > 0:
        return
    obj_dir = work_dir / f"crt_builtins_{llvm_triple}"
    obj_dir.mkdir(parents=True, exist_ok=True)

    sources: list[Path] = []
    use_aarch64_fp_mode = (arch == "aarch64" and (builtins_dir / "aarch64" / "fp_mode.c").exists())
    for name in COMPILER_RT_GENERIC:
        if name == "fp_mode.c" and use_aarch64_fp_mode:
            sources.append(builtins_dir / "aarch64" / "fp_mode.c")
            continue
        p = builtins_dir / name
        if p.exists():
            sources.append(p)

    if arch == "aarch64" and not is_windows and not is_macos:
        for name in COMPILER_RT_TF:
            p = builtins_dir / name
            if p.exists():
                sources.append(p)

    if is_windows:
        if arch == "x86_64":
            sources.append(builtins_dir / "x86_64" / "chkstk.S")
        elif arch == "x86":
            sources.append(builtins_dir / "i386" / "chkstk.S")
            sources.append(builtins_dir / "i386" / "chkstk2.S")
        elif arch == "aarch64":
            sources.append(builtins_dir / "aarch64" / "chkstk.S")

    base_flags = [
        "clang",
        f"--target={llvm_triple}",
        "-O2",
        "-ffreestanding",
        "-nostdlibinc",
        "-fno-builtin",
        "-fno-stack-protector",
        "-fomit-frame-pointer",
        "-DVISIBILITY_HIDDEN",
        f"-I{builtins_dir}",
        "-Wno-everything",
    ]
    if arch == "x86":
        base_flags += ["-march=i686", "-msse2"]
    if extra_include is not None:
        base_flags += ["-isystem", str(extra_include)]
    if not is_windows and not is_macos:
        base_flags += ["-fPIC"]

    def compile_one(src: Path) -> Path:
        rel = src.relative_to(builtins_dir).as_posix().replace("/", "_")
        obj = obj_dir / f"{rel}.o"
        if not obj.exists():
            run(base_flags + ["-c", str(src), "-o", str(obj)])
        return obj

    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
        objs = list(ex.map(compile_one, sources))

    out_lib.parent.mkdir(parents=True, exist_ok=True)
    tmp_lib = obj_dir / out_lib.name
    if tmp_lib.exists():
        tmp_lib.unlink()
    ar_fmt = "darwin" if is_macos else "gnu"
    run(["llvm-ar", f"--format={ar_fmt}", "rcs", str(tmp_lib)] + [str(o) for o in objs])
    shutil.copy2(tmp_lib, out_lib)


def build_musl_targets(work_dir: Path, out_root: Path, builtins_dir: Path, jobs: int) -> None:
    tar_path = work_dir / f"musl-{MUSL_VERSION}.tar.gz"
    src_dir = work_dir / f"musl-{MUSL_VERSION}"
    download(f"https://musl.libc.org/releases/musl-{MUSL_VERSION}.tar.gz", tar_path)
    if not (src_dir / "configure").exists():
        run(["tar", "-xf", str(tar_path), "-C", str(work_dir)])

    specs = [
        ("linux-x86_64-musl", "x86_64", "x86_64-unknown-linux-musl", "x86_64-linux-musl", "-O2 -fPIC"),
        ("linux-aarch64-musl", "aarch64", "aarch64-unknown-linux-musl", "aarch64-linux-musl", "-O2 -fPIC"),
        ("linux-x86-musl", "x86", "i686-unknown-linux-musl", "i686-linux-musl", "-O2 -fPIC -march=i686 -msse2"),
    ]

    for ae_triple, arch, llvm_triple, musl_target, cflags in specs:
        print(f"==> Building {ae_triple} (musl {MUSL_VERSION}) ...")
        dest_dir = out_root / ae_triple
        dest_dir.mkdir(parents=True, exist_ok=True)

        rt_lib = dest_dir / "libclang_rt.builtins.a"
        build_compiler_rt_builtins(builtins_dir, work_dir, rt_lib, llvm_triple, arch, False, False, jobs)

        if (dest_dir / "libc.a").exists() and (dest_dir / "crt1.o").exists():
            print(f"  cached: {dest_dir}")
            continue

        bdir = work_dir / f"build_{ae_triple}"
        stage = work_dir / f"stage_{ae_triple}"
        if bdir.exists():
            shutil.rmtree(bdir)
        if stage.exists():
            shutil.rmtree(stage)
        bdir.mkdir(parents=True)

        env = os.environ.copy()
        env["CC"] = f"clang --target={llvm_triple} -Qunused-arguments"
        env["CFLAGS"] = cflags
        env["AR"] = "llvm-ar"
        env["RANLIB"] = "llvm-ranlib"
        env["LIBCC"] = str(rt_lib)

        run([
            str(src_dir / "configure"),
            f"--target={musl_target}",
            f"--prefix={stage}",
            "--disable-shared",
        ], cwd=bdir, env=env)
        run(["make", f"-j{jobs}", "install-libs"], cwd=bdir, env=env)

        stage_lib = stage / "lib"
        for fname in ["crt1.o", "Scrt1.o", "rcrt1.o", "crti.o", "crtn.o", "libc.a", "libm.a", "libpthread.a", "libdl.a", "librt.a"]:
            src_f = stage_lib / fname
            if src_f.exists():
                shutil.copy2(src_f, dest_dir / fname)


def parse_version_tuple(ver: str) -> tuple[int, ...]:
    nums = re.findall(r"\d+", ver)
    return tuple(int(x) for x in nums) if nums else (0,)


def build_glibc_stub_dso(
    abilist_path: Path,
    soname: str,
    link_name: str,
    out_dir: Path,
    work_dir: Path,
    llvm_triple: str,
    arch: str,
    ld_emul: str,
) -> None:
    max_ver = (2, 28)
    # sym -> list of (ver_tuple, ver_str, kind, size)
    sym_versions: dict[str, list[tuple[tuple[int, ...], str, str, int]]] = {}
    all_versions: set[str] = set()

    for raw in abilist_path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if len(parts) < 3:
            continue
        ver, sym, kind = parts[0], parts[1], parts[2]
        if sym == ver or kind == "A":
            continue
        if not (ver.startswith("GLIBC_") or ver.startswith("GCC_")):
            continue
        vt = parse_version_tuple(ver)
        if ver.startswith("GLIBC_") and vt > max_ver:
            continue
        size = int(parts[3], 0) if kind == "D" and len(parts) >= 4 else 8
        all_versions.add(ver)
        sym_versions.setdefault(sym, []).append((vt, ver, kind, size))

    asm_lines = [".text\n"]
    data_lines = [".data\n"]
    ver_syms: dict[str, list[str]] = {v: [] for v in all_versions}
    idx = 0

    for sym, entries in sorted(sym_versions.items()):
        # Deduplicate per version
        seen_v: set[str] = set()
        uniq = []
        for item in sorted(entries, key=lambda x: x[0]):
            if item[1] not in seen_v:
                seen_v.add(item[1])
                uniq.append(item)
        highest_v = uniq[-1][1]
        for _, ver, kind, size in uniq:
            idx += 1
            local_sym = f"__ae_gstub_{idx}"
            at = "@@" if ver == highest_v else "@"
            if kind == "F":
                asm_lines.append(
                    f".globl {local_sym}\n"
                    f".type {local_sym}, @function\n"
                    f"{local_sym}: .byte 0\n"
                    f".symver {local_sym}, {sym}{at}{ver}\n"
                )
            else:
                sz = max(size, 1)
                data_lines.append(
                    f".globl {local_sym}\n"
                    f".type {local_sym}, @object\n"
                    f".size {local_sym}, {sz}\n"
                    f"{local_sym}: .zero {sz}\n"
                    f".symver {local_sym}, {sym}{at}{ver}\n"
                )
            ver_syms[ver].append(sym)

    asm_lines.append('.section .note.GNU-stack,"",@progbits\n')

    map_lines = []
    for ver in sorted(all_versions, key=lambda v: (0 if v.startswith("GLIBC_") else 1, parse_version_tuple(v))):
        map_lines.append(f"{ver} {{}};\n")

    stub_dir = work_dir / f"glibc_stub_{arch}"
    stub_dir.mkdir(parents=True, exist_ok=True)
    stem = soname.replace(".", "_")
    s_file = stub_dir / f"{stem}.S"
    o_file = stub_dir / f"{stem}.o"
    m_file = stub_dir / f"{stem}.map"
    so_out = out_dir / soname

    s_file.write_text("".join(asm_lines) + "".join(data_lines), encoding="utf-8")
    m_file.write_text("".join(map_lines), encoding="utf-8")

    cc_flags = ["clang", f"--target={llvm_triple}", "-fPIC", "-c", str(s_file), "-o", str(o_file)]
    if arch == "x86":
        cc_flags += ["-march=i686"]
    run(cc_flags)

    run([
        "ld.lld",
        "-m", ld_emul,
        "-shared",
        "--no-undefined-version",
        f"--version-script={m_file}",
        f"-soname={soname}",
        "-z", "noexecstack",
        "-o", str(so_out),
        str(o_file),
    ])

    # Portable GNU ld script instead of symlink (safe on NTFS/WSL/macOS)
    (out_dir / link_name).write_text(f"INPUT({soname})\n", encoding="utf-8")


def build_glibc_targets(work_dir: Path, out_root: Path, builtins_dir: Path, jobs: int) -> None:
    abi_cache = work_dir / "glibc_abilists"
    base_url = f"https://raw.githubusercontent.com/bminor/glibc/{GLIBC_TAG}/sysdeps/unix/sysv/linux"

    specs = [
        ("linux-x86_64-gnu", "x86_64", "x86_64-unknown-linux-gnu", "x86_64/64", "elf_x86_64", GLIBC_SCRT1_X86_64, GLIBC_CRTN_X86),
        ("linux-aarch64-gnu", "aarch64", "aarch64-unknown-linux-gnu", "aarch64", "aarch64linux", GLIBC_SCRT1_AARCH64, GLIBC_CRTN_AARCH64),
        ("linux-x86-gnu", "x86", "i686-unknown-linux-gnu", "i386", "elf_i386", GLIBC_SCRT1_I386, GLIBC_CRTN_X86),
    ]
    libs = [
        ("libc.abilist", "libc.so.6", "libc.so"),
        ("libm.abilist", "libm.so.6", "libm.so"),
        ("libpthread.abilist", "libpthread.so.0", "libpthread.so"),
        ("libdl.abilist", "libdl.so.2", "libdl.so"),
        ("librt.abilist", "librt.so.1", "librt.so"),
    ]

    for ae_triple, arch, llvm_triple, abi_sub, ld_emul, scrt1_src, crtn_src in specs:
        print(f"==> Building {ae_triple} (glibc 2.28 stubs) ...")
        dest_dir = out_root / ae_triple
        dest_dir.mkdir(parents=True, exist_ok=True)

        rt_lib = dest_dir / "libclang_rt.builtins.a"
        build_compiler_rt_builtins(builtins_dir, work_dir, rt_lib, llvm_triple, arch, False, False, jobs)

        # Build Scrt1.o, crti.o, crtn.o
        crt_work = work_dir / f"glibc_crt_{arch}"
        crt_work.mkdir(parents=True, exist_ok=True)
        for obj_name, asm_text in [("Scrt1.o", scrt1_src), ("crti.o", GLIBC_CRTI), ("crtn.o", crtn_src)]:
            s_path = crt_work / f"{obj_name}.S"
            s_path.write_text(asm_text, encoding="utf-8")
            cmd = ["clang", f"--target={llvm_triple}", "-fPIC", "-c", str(s_path), "-o", str(dest_dir / obj_name)]
            if arch == "x86":
                cmd += ["-march=i686"]
            run(cmd)

        for abifile, soname, link_name in libs:
            local_abi = abi_cache / arch / abifile
            download(f"{base_url}/{abi_sub}/{abifile}", local_abi)
            build_glibc_stub_dso(local_abi, soname, link_name, dest_dir, work_dir, llvm_triple, arch, ld_emul)


def build_mingw_targets(work_dir: Path, out_root: Path, builtins_dir: Path, jobs: int) -> None:
    tar_path = work_dir / f"mingw-w64-v{MINGW_VERSION}.tar.gz"
    src_dir = work_dir / f"mingw-w64-{MINGW_VERSION}"
    download(f"https://github.com/mingw-w64/mingw-w64/archive/refs/tags/v{MINGW_VERSION}.tar.gz", tar_path)
    if not (src_dir / "mingw-w64-crt" / "configure").exists():
        run(["tar", "-xf", str(tar_path), "-C", str(work_dir)])

    # Install mingw-w64 headers once (UCRT default)
    hdr_prefix = work_dir / "mingw_headers_ucrt"
    if not (hdr_prefix / "include" / "windows.h").exists():
        hb = work_dir / "build_mingw_headers"
        if hb.exists():
            shutil.rmtree(hb)
        hb.mkdir(parents=True)
        run([
            str(src_dir / "mingw-w64-headers" / "configure"),
            f"--prefix={hdr_prefix}",
            "--with-default-msvcrt=ucrt",
            "--with-default-win32-winnt=0x0A00",
        ], cwd=hb)
        run(["make", f"-j{jobs}", "install"], cwd=hb)

    specs = [
        ("windows-x86_64-gnu", "x86_64", "x86_64-w64-windows-gnu", "x86_64-w64-mingw32",
         ["--disable-lib32", "--enable-lib64", "--disable-libarm32", "--disable-libarm64"], "lib"),
        ("windows-aarch64-gnu", "aarch64", "aarch64-w64-windows-gnu", "aarch64-w64-mingw32",
         ["--disable-lib32", "--disable-lib64", "--disable-libarm32", "--enable-libarm64"], "lib"),
        ("windows-x86-gnu", "x86", "i686-w64-windows-gnu", "i686-w64-mingw32",
         ["--enable-lib32", "--disable-lib64", "--disable-libarm32", "--disable-libarm64"], "lib"),
    ]

    for ae_triple, arch, llvm_triple, mingw_host, arch_flags, lib_subdir in specs:
        print(f"==> Building {ae_triple} (mingw-w64 v{MINGW_VERSION} UCRT) ...")
        dest_dir = out_root / ae_triple
        dest_dir.mkdir(parents=True, exist_ok=True)

        rt_lib = dest_dir / "libclang_rt.builtins.a"
        build_compiler_rt_builtins(
            builtins_dir, work_dir, rt_lib, llvm_triple, arch, True, False, jobs,
            extra_include=hdr_prefix / "include",
        )

        if (dest_dir / "crt2.o").exists() and (dest_dir / "libkernel32.a").exists() and (dest_dir / "libucrtbase.a").exists():
            print(f"  cached: {dest_dir}")
            continue

        bdir = work_dir / f"build_{ae_triple}"
        stage = work_dir / f"stage_{ae_triple}"
        if bdir.exists():
            shutil.rmtree(bdir)
        if stage.exists():
            shutil.rmtree(stage)
        bdir.mkdir(parents=True)

        extra_cc = "-march=i686 -msse2" if arch == "x86" else ""
        cc_cmd = f"clang --target={llvm_triple} -isystem {hdr_prefix}/include {extra_cc} -Wno-everything -Qunused-arguments"
        env = os.environ.copy()
        env["CC"] = cc_cmd
        env["AR"] = "llvm-ar"
        env["RANLIB"] = "llvm-ranlib"
        env["DLLTOOL"] = "llvm-dlltool"
        env["AS"] = "clang"
        env["CFLAGS"] = "-O2"

        run([
            str(src_dir / "mingw-w64-crt" / "configure"),
            f"--host={mingw_host}",
            f"--prefix={stage}",
            "--with-default-msvcrt=ucrt",
            f"--with-sysroot={hdr_prefix}",
        ] + arch_flags, cwd=bdir, env=env)
        run(["make", f"-j{jobs}"], cwd=bdir, env=env)
        run(["make", "install"], cwd=bdir, env=env)

        stage_lib = stage / lib_subdir
        for crt_obj in ["crt2.o", "dllcrt2.o", "crtbegin.o", "crtend.o"]:
            p = stage_lib / crt_obj
            if p.exists():
                shutil.copy2(p, dest_dir / crt_obj)
        for lib_name in WINDOWS_CORE_LIBS:
            p = stage_lib / lib_name
            if p.exists():
                shutil.copy2(p, dest_dir / lib_name)


def sanitize_darwin_tbd(text: str) -> str:
    """Normalize Apple TBD v4 target lists for LLVM 22 TextAPI compatibility.

    - Strips newer `arm64e.x1-*` pointer-auth sub-targets unrecognized by LLVM 22 TAPI.
    - Ensures plain `arm64-macos` / `arm64-maccatalyst` accompanies `arm64e-*` slices
      so `lld` (`-arch arm64`) resolves all libSystem re-exported symbols.
    """
    def repl(match: re.Match) -> str:
        prefix = match.group(1)
        raw_items = [item.strip() for item in match.group(2).split(",") if item.strip()]
        items: list[str] = []
        for item in raw_items:
            if ".x1-" in item:
                continue
            if item not in items:
                items.append(item)
        if "arm64e-macos" in items and "arm64-macos" not in items:
            items.insert(items.index("arm64e-macos"), "arm64-macos")
        if "arm64e-maccatalyst" in items and "arm64-maccatalyst" not in items:
            items.insert(items.index("arm64e-maccatalyst"), "arm64-maccatalyst")
        return f"{prefix}[ " + ", ".join(items) + " ]"

    return re.sub(r"(targets:\s*)\[([^\]]*)\]", repl, text, flags=re.DOTALL)


def build_macos_targets(work_dir: Path, out_root: Path, builtins_dir: Path, jobs: int) -> None:
    tbd_cache = work_dir / "libSystem.tbd"
    download("https://raw.githubusercontent.com/ziglang/zig/master/lib/libc/darwin/libSystem.tbd", tbd_cache)
    tbd_sanitized = sanitize_darwin_tbd(tbd_cache.read_text(encoding="utf-8"))

    specs = [
        ("macos-aarch64-darwin", "aarch64", "arm64-apple-darwin"),
        ("macos-x86_64-darwin", "x86_64", "x86_64-apple-darwin"),
    ]
    for ae_triple, arch, llvm_triple in specs:
        print(f"==> Building {ae_triple} (libSystem.tbd + compiler-rt) ...")
        dest_dir = out_root / ae_triple
        usr_lib = dest_dir / "usr" / "lib"
        usr_lib.mkdir(parents=True, exist_ok=True)
        (usr_lib / "libSystem.tbd").write_text(tbd_sanitized, encoding="utf-8", newline="\n")
        rt_lib = dest_dir / "libclang_rt.builtins.a"
        build_compiler_rt_builtins(builtins_dir, work_dir, rt_lib, llvm_triple, arch, False, True, jobs)


def main() -> int:
    ap = argparse.ArgumentParser(description="Build open-source target sysroots for aelang.")
    ap.add_argument("--llvm-src", required=True, help="Path to extracted llvm-project source root (containing compiler-rt/)")
    ap.add_argument("--out-dir", required=True, help="Output sysroot root directory (e.g. aelang/sysroot)")
    ap.add_argument("--work-dir", default=str(Path.home() / ".cache" / "aelang-sysroot-work"), help="Native build scratch dir")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 8)
    ap.add_argument("--only", default="all", help="Comma-separated subset: musl,glibc,mingw,macos or all")
    args = ap.parse_args()

    llvm_src = Path(args.llvm_src).resolve()
    builtins_dir = llvm_src / "compiler-rt" / "lib" / "builtins"
    if not builtins_dir.is_dir():
        print(f"Error: compiler-rt builtins not found at {builtins_dir}", file=sys.stderr)
        return 1

    work_dir = Path(args.work_dir).resolve()
    out_root = Path(args.out_dir).resolve()
    work_dir.mkdir(parents=True, exist_ok=True)
    out_root.mkdir(parents=True, exist_ok=True)

    selected = set(args.only.split(",")) if args.only != "all" else {"musl", "glibc", "mingw", "macos"}

    if "musl" in selected:
        build_musl_targets(work_dir, out_root, builtins_dir, args.jobs)
    if "glibc" in selected:
        build_glibc_targets(work_dir, out_root, builtins_dir, args.jobs)
    if "mingw" in selected:
        build_mingw_targets(work_dir, out_root, builtins_dir, args.jobs)
    if "macos" in selected:
        build_macos_targets(work_dir, out_root, builtins_dir, args.jobs)

    print(f"\nAll requested sysroots built successfully in: {out_root}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
