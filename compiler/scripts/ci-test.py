#!/usr/bin/env python3
"""
Cross-platform CI test driver for aelang (core + ae/* official libraries).

Subcommands:
  lint   Run `ae fmt --check` across selected projects.
  cross  Run `ae build --mode release` across all 11 open-source sysroot targets.
  test   Run `ae test` across (project x target x mode x cpu) matrix.
"""

from __future__ import annotations

import argparse
import os
import platform
import subprocess
import sys
import time
from pathlib import Path

OPEN_SOURCE_TARGETS = [
    "linux-x86_64-gnu",
    "linux-x86_64-musl",
    "linux-aarch64-gnu",
    "linux-aarch64-musl",
    "linux-x86-gnu",
    "linux-x86-musl",
    "windows-x86_64-gnu",
    "windows-aarch64-gnu",
    "windows-x86-gnu",
    "macos-aarch64-darwin",
    "macos-x86_64-darwin",
]


def detect_host_arch() -> str:
    m = platform.machine().lower()
    if m in ("x86_64", "amd64", "x64"):
        return "x86_64"
    if m in ("aarch64", "arm64"):
        return "aarch64"
    if m in ("i386", "i686", "x86"):
        return "x86"
    return m


def target_arch(triple: str) -> str:
    parts = triple.split("-")
    return parts[1] if len(parts) >= 3 else ""


def cpu_applies_to_target(cpu: str, triple: str, host_arch: str) -> bool:
    arch = target_arch(triple)
    if cpu == "baseline":
        return True
    if cpu == "native":
        return arch == host_arch
    if cpu.startswith(("x86-64", "core2", "haswell", "skylake", "znver", "sapphirerapids", "alderlake")):
        return arch == "x86_64"
    if cpu.startswith(("neoverse-", "cortex-", "apple-m", "armv8", "armv9")):
        return arch == "aarch64"
    return True


def discover_projects(
    include_core: bool,
    core_dir: Path | None,
    runtime_dir: Path | None,
    repo_dir: Path | None,
) -> list[tuple[str, Path]]:
    projects: list[tuple[str, Path]] = []
    if include_core:
        if core_dir is None or not (core_dir / "project.ae.toml").is_file():
            raise RuntimeError(f"core project not found at: {core_dir}")
        projects.append(("core", core_dir.resolve()))
        eff_rt = runtime_dir if runtime_dir is not None else (core_dir.resolve().parent / "runtime")
        if (eff_rt / "project.ae.toml").is_file():
            projects.append(("runtime", eff_rt.resolve()))

    if repo_dir is not None:
        ae_ns = repo_dir / "ae"
        if ae_ns.is_dir():
            for child in sorted(ae_ns.iterdir()):
                if child.is_dir() and (child / "project.ae.toml").is_file():
                    projects.append((f"ae/{child.name}", child.resolve()))
    return projects


def common_path_args(
    core_dir: Path | None,
    runtime_dir: Path | None,
    sysroot_dir: Path | None,
    repo_dir: Path | None,
    include_sysroot: bool = True,
) -> list[str]:
    args: list[str] = []
    if core_dir is not None:
        args.extend(["--core-dir", str(core_dir.resolve())])
    if runtime_dir is not None:
        args.extend(["--runtime-dir", str(runtime_dir.resolve())])
    if include_sysroot and sysroot_dir is not None:
        args.extend(["--sysroot-dir", str(sysroot_dir.resolve())])
    if repo_dir is not None:
        args.extend(["--repo-dir", str(repo_dir.resolve())])
    return args


def build_child_env(target: str | None, host_arch: str) -> dict[str, str]:
    env = os.environ.copy()
    # On Windows, ilammy/msvc-dev-cmd exports LIB for host arch (e.g. x64).
    # When linking a different Windows MSVC arch (e.g. windows-x86-msvc on x64),
    # clear LIB so `ae` falls back to its native VS/WinSDK arch-specific probe.
    if target is not None and sys.platform.startswith("win"):
        if target.startswith("windows-") and target.endswith("-msvc") and target_arch(target) != host_arch:
            env.pop("LIB", None)
    return env


def run_step(
    label: str,
    cmd: list[str],
    cwd: Path | None = None,
    env: dict[str, str] | None = None,
) -> tuple[bool, float]:
    print(f"==> {label}", flush=True)
    t0 = time.monotonic()
    proc = subprocess.run(cmd, cwd=str(cwd) if cwd else None, env=env)
    dt = time.monotonic() - t0
    ok = proc.returncode == 0
    status = "PASS" if ok else f"FAIL (exit {proc.returncode})"
    print(f"    [{status}] {label} ({dt:.2f}s)", flush=True)
    return ok, dt


def clean_project(
    ae_bin: Path,
    proj_dir: Path,
    core_dir: Path | None,
    runtime_dir: Path | None,
    repo_dir: Path | None,
) -> None:
    del core_dir, runtime_dir, repo_dir
    cmd = [str(ae_bin), "clean", "-p", str(proj_dir)]
    subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def cmd_lint(args: argparse.Namespace, projects: list[tuple[str, Path]]) -> int:
    ae_bin = Path(args.ae).resolve()

    failures: list[str] = []
    total = 0
    t_start = time.monotonic()

    for name, pdir in projects:
        total += 1
        ok, _ = run_step(f"fmt --check [{name}]", [str(ae_bin), "fmt", "--check"], cwd=pdir)
        if not ok:
            failures.append(f"fmt:{name}")
            if not args.keep_going:
                return 1

    dt = time.monotonic() - t_start
    print(f"\nLint summary: {total - len(failures)}/{total} passed in {dt:.2f}s", flush=True)
    if failures:
        print("Failed checks:", ", ".join(failures), file=sys.stderr)
        return 1
    return 0


def cmd_cross(args: argparse.Namespace, projects: list[tuple[str, Path]]) -> int:
    ae_bin = Path(args.ae).resolve()
    core_dir = Path(args.core_dir) if args.core_dir else None
    runtime_dir = Path(args.runtime_dir) if args.runtime_dir else None
    sysroot_dir = Path(args.sysroot_dir) if args.sysroot_dir else None
    repo_dir = Path(args.repo_dir) if args.repo_dir else None
    targets = [t.strip() for t in args.targets.split(",") if t.strip()] if args.targets else OPEN_SOURCE_TARGETS
    mode = args.mode
    host_arch = detect_host_arch()

    failures: list[str] = []
    total = 0
    t_start = time.monotonic()

    for name, pdir in projects:
        for target in targets:
            total += 1
            cmd = [
                str(ae_bin),
                "build",
                "-p",
                str(pdir),
                "--target",
                target,
                "--mode",
                mode,
            ]
            cmd.extend(common_path_args(core_dir, runtime_dir, sysroot_dir, repo_dir))
            ok, _ = run_step(
                f"build [{name}] target={target} mode={mode}",
                cmd,
                env=build_child_env(target, host_arch),
            )
            if not ok:
                failures.append(f"{name}@{target}")
                if not args.keep_going:
                    clean_project(ae_bin, pdir, core_dir, runtime_dir, repo_dir)
                    return 1
        clean_project(ae_bin, pdir, core_dir, runtime_dir, repo_dir)

    dt = time.monotonic() - t_start
    print(f"\nCross-build summary: {total - len(failures)}/{total} passed in {dt:.2f}s", flush=True)
    if failures:
        print("Failed cross-builds:", ", ".join(failures), file=sys.stderr)
        return 1
    return 0


def cmd_test(args: argparse.Namespace, projects: list[tuple[str, Path]]) -> int:
    ae_bin = Path(args.ae).resolve()
    core_dir = Path(args.core_dir) if args.core_dir else None
    runtime_dir = Path(args.runtime_dir) if args.runtime_dir else None
    sysroot_dir = Path(args.sysroot_dir) if args.sysroot_dir else None
    repo_dir = Path(args.repo_dir) if args.repo_dir else None
    targets = [t.strip() for t in args.targets.split(",") if t.strip()]
    modes = [m.strip() for m in args.modes.split(",") if m.strip()]
    cpus = [c.strip() for c in args.cpus.split(",") if c.strip()]
    host_arch = detect_host_arch()

    if not targets:
        print("Error: --targets must specify at least one target", file=sys.stderr)
        return 2

    failures: list[str] = []
    total = 0
    t_start = time.monotonic()

    for name, pdir in projects:
        for target in targets:
            applicable_cpus = [c for c in cpus if cpu_applies_to_target(c, target, host_arch)]
            if not applicable_cpus:
                applicable_cpus = ["baseline"]
            for mode in modes:
                for cpu in applicable_cpus:
                    total += 1
                    cmd = [
                        str(ae_bin),
                        "test",
                        "-p",
                        str(pdir),
                        "--target",
                        target,
                        "--mode",
                        mode,
                        "--cpu",
                        cpu,
                        "-j",
                        str(args.jobs),
                    ]
                    if args.timeout_ms > 0:
                        cmd.extend(["--timeout", str(args.timeout_ms)])
                    cmd.extend(common_path_args(core_dir, runtime_dir, sysroot_dir, repo_dir))
                    label = f"test [{name}] target={target} mode={mode} cpu={cpu}"
                    ok, _ = run_step(label, cmd, env=build_child_env(target, host_arch))
                    if not ok:
                        failures.append(f"{name}@{target}/{mode}/{cpu}")
                        if not args.keep_going:
                            clean_project(ae_bin, pdir, core_dir, runtime_dir, repo_dir)
                            return 1
        clean_project(ae_bin, pdir, core_dir, runtime_dir, repo_dir)

    dt = time.monotonic() - t_start
    print(f"\nTest matrix summary: {total - len(failures)}/{total} passed in {dt:.2f}s", flush=True)
    if failures:
        print("Failed test runs:", ", ".join(failures), file=sys.stderr)
        return 1
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description="Cross-platform CI test driver for aelang.")
    sub = ap.add_subparsers(dest="command", required=True)

    def add_common(p: argparse.ArgumentParser) -> None:
        p.add_argument("--ae", required=True, help="Path to ae(.exe) binary")
        p.add_argument("--core-dir", default="", help="Path to core library directory (optional if auto-resolved)")
        p.add_argument("--runtime-dir", default="", help="Path to runtime library directory (optional if auto-resolved)")
        p.add_argument("--sysroot-dir", default="", help="Path to sysroot directory (optional if auto-resolved)")
        p.add_argument("--repo-dir", default="", help="Path to repo root containing ae/*")
        p.add_argument("--include-core", action="store_true", help="Include core and runtime projects in runs")
        p.add_argument("--keep-going", action="store_true", help="Run all remaining items even after failures")

    p_lint = sub.add_parser("lint", help="Run ae fmt --check")
    add_common(p_lint)

    p_cross = sub.add_parser("cross", help="Run cross-compilation build checks")
    add_common(p_cross)
    p_cross.add_argument("--targets", default="", help="Comma-separated target triples (default: all 11 open-source targets)")
    p_cross.add_argument("--mode", default="release", choices=["debug", "release"])

    p_test = sub.add_parser("test", help="Run ae test matrix")
    add_common(p_test)
    p_test.add_argument("--targets", required=True, help="Comma-separated target triples to execute")
    p_test.add_argument("--modes", default="debug,release", help="Comma-separated build modes")
    p_test.add_argument("--cpus", default="baseline", help="Comma-separated CPU profiles")
    p_test.add_argument("--jobs", type=int, default=4, help="Parallel test jobs passed to ae test -j")
    p_test.add_argument("--timeout-ms", type=int, default=30000, help="Per-test timeout in milliseconds")

    args = ap.parse_args()

    core_dir = Path(args.core_dir) if args.core_dir else None
    runtime_dir = Path(args.runtime_dir) if args.runtime_dir else None
    repo_dir = Path(args.repo_dir) if args.repo_dir else None
    projects = discover_projects(args.include_core, core_dir, runtime_dir, repo_dir)
    if not projects:
        print("Error: no projects discovered to run", file=sys.stderr)
        return 2

    print("Discovered projects:", ", ".join(name for name, _ in projects), flush=True)

    if args.command == "lint":
        return cmd_lint(args, projects)
    if args.command == "cross":
        return cmd_cross(args, projects)
    if args.command == "test":
        return cmd_test(args, projects)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
