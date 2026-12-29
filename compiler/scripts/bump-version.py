#!/usr/bin/env python3
"""
Manage the single source of truth version file (`VERSION`) for the aelang repository.

Usage:
  python compiler/scripts/bump-version.py              # print current version
  python compiler/scripts/bump-version.py 0.1.6        # set explicit SemVer version
  python compiler/scripts/bump-version.py --patch      # bump patch (0.1.5 -> 0.1.6)
  python compiler/scripts/bump-version.py --minor      # bump minor (0.1.5 -> 0.2.0)
  python compiler/scripts/bump-version.py --major      # bump major (0.1.5 -> 1.0.0)
  python compiler/scripts/bump-version.py --check      # verify VERSION & ensure no hardcoded drift
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

SEMVER_RE = re.compile(r"^([0-9]+)\.([0-9]+)\.([0-9]+)(?:-([0-9A-Za-z.-]+))?$")


def parse_semver(value: str) -> tuple[int, int, int, str | None]:
    m = SEMVER_RE.fullmatch(value)
    if not m:
        raise ValueError(
            f"Invalid SemVer '{value}' (expected MAJOR.MINOR.PATCH or MAJOR.MINOR.PATCH-prerelease)"
        )
    return int(m.group(1)), int(m.group(2)), int(m.group(3)), m.group(4)


def read_version(version_file: Path) -> str:
    if not version_file.is_file():
        raise FileNotFoundError(f"Missing version file: {version_file}")
    raw = version_file.read_text(encoding="utf-8").strip()
    parse_semver(raw)
    return raw


def check_repo(repo_root: Path) -> list[str]:
    errors: list[str] = []
    version_file = repo_root / "VERSION"
    try:
        current = read_version(version_file)
    except Exception as exc:
        return [str(exc)]

    checks: list[tuple[Path, re.Pattern[str], str]] = [
        (
            repo_root / "compiler" / "CMakeLists.txt",
            re.compile(r"project\s*\(\s*ae_compiler\b[^)]*?\bVERSION\s+[0-9]+\.[0-9]+", re.DOTALL),
            "hardcoded VERSION literal in compiler/CMakeLists.txt",
        ),
        (
            repo_root / "compiler" / "cli" / "tests" / "test_cli.c",
            re.compile(r'"ae [0-9]+\.[0-9]+\.[0-9]+'),
            "hardcoded version string in compiler/cli/tests/test_cli.c (use AE_VERSION_STRING)",
        ),
        (
            repo_root / "compiler" / "scripts" / "build-sysroot.py",
            re.compile(r"aelang-sysroot-builder/[0-9]+\.[0-9]+\.[0-9]+"),
            "hardcoded User-Agent version in compiler/scripts/build-sysroot.py",
        ),
    ]
    for path, pattern, desc in checks:
        if path.is_file():
            text = path.read_text(encoding="utf-8")
            if pattern.search(text):
                errors.append(f"{path.relative_to(repo_root)}: {desc}")

    doc_dirs = [repo_root / "doc" / "spec", repo_root / "compiler" / "doc"]
    spec_ver_re = re.compile(r"^>\s*版本：[0-9]+\.[0-9]+\.[0-9]+", re.MULTILINE)
    link_ver_re = re.compile(r"\[aelang [^\]]+ [0-9]+\.[0-9]+\.[0-9]+\]")
    for d in doc_dirs:
        if not d.is_dir():
            continue
        for md in sorted(d.glob("*.md")):
            text = md.read_text(encoding="utf-8")
            if spec_ver_re.search(text) or link_ver_re.search(text):
                errors.append(
                    f"{md.relative_to(repo_root)}: hardcoded version in documentation (remove version from doc)"
                )

    if not errors:
        print(f"OK: aelang VERSION = {current} (single source of truth verified)")
    return errors


def main() -> int:
    repo_root = Path(__file__).resolve().parents[2]
    version_file = repo_root / "VERSION"

    ap = argparse.ArgumentParser(description="Inspect, check, or bump aelang's VERSION file.")
    ap.add_argument("version", nargs="?", help="Explicit target SemVer (e.g. 0.1.6 or 0.2.0-rc.1)")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--patch", action="store_true", help="Increment patch version (X.Y.Z -> X.Y.(Z+1))")
    mode.add_argument("--minor", action="store_true", help="Increment minor version (X.Y.Z -> X.(Y+1).0)")
    mode.add_argument("--major", action="store_true", help="Increment major version (X.Y.Z -> (X+1).0.0)")
    mode.add_argument("--check", action="store_true", help="Validate VERSION and check for hardcoded version drift")
    args = ap.parse_args()

    if args.check:
        if args.version is not None:
            ap.error("cannot combine --check with an explicit version")
        errors = check_repo(repo_root)
        if errors:
            for err in errors:
                print(f"ERROR: {err}", file=sys.stderr)
            return 1
        return 0

    current = read_version(version_file)
    major, minor, patch, _pre = parse_semver(current)

    if args.version is None and not (args.patch or args.minor or args.major):
        print(current)
        return 0

    if args.version is not None and (args.patch or args.minor or args.major):
        ap.error("cannot combine an explicit version with --patch/--minor/--major")

    if args.version is not None:
        parse_semver(args.version)
        target = args.version
    elif args.major:
        target = f"{major + 1}.0.0"
    elif args.minor:
        target = f"{major}.{minor + 1}.0"
    else:
        target = f"{major}.{minor}.{patch + 1}"

    version_file.write_text(f"{target}\n", encoding="utf-8", newline="\n")
    print(f"Updated {version_file.relative_to(repo_root)}: {current} -> {target}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
