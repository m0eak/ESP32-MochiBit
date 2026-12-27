#!/usr/bin/env python3
"""
Read, validate, and bump PROJECT_VER in firmware/CMakeLists.txt.

Single source of truth for ESP32-MochiBit firmware semantic versions.
Zero third-party dependencies (Python 3 standard library only).
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from pack_ota_release import ImageInspectError, VERSION_RE, parse_semver

DEFAULT_CMAKE_PATH = SCRIPT_DIR.parent / "firmware" / "CMakeLists.txt"
PROJECT_VER_LINE_RE = re.compile(
    r'^([ \t]*set\(\s*PROJECT_VER\s+")([^"]+)("\s*\)[ \t]*)$',
    re.MULTILINE,
)


def read_project_ver(cmake_path: Path = DEFAULT_CMAKE_PATH) -> str:
    text = cmake_path.read_text(encoding="utf-8")
    matches = PROJECT_VER_LINE_RE.findall(text)
    if len(matches) != 1:
        raise ValueError(
            f"Expected exactly 1 set(PROJECT_VER \"...\") in {cmake_path}, found {len(matches)}"
        )
    ver = matches[0][1]
    parse_semver(ver)
    return ver


def compute_next_version(current: str, bump: str, custom_version: str = "") -> str:
    parse_semver(current)
    m = VERSION_RE.fullmatch(current)
    assert m is not None
    major, minor, patch = int(m.group(1)), int(m.group(2)), int(m.group(3))
    has_pre = m.group(4) is not None

    if bump == "custom":
        raw = custom_version.strip()
        if raw.startswith("v"):
            raw = raw[1:]
        parse_semver(raw)
        return raw
    if bump == "patch":
        # Graduate prerelease (e.g. 1.5.0-rc.1 -> 1.5.0) or increment patch (1.4.2 -> 1.4.3)
        nxt = f"{major}.{minor}.{patch}" if has_pre else f"{major}.{minor}.{patch + 1}"
    elif bump == "minor":
        nxt = f"{major}.{minor + 1}.0"
    elif bump == "major":
        nxt = f"{major + 1}.0.0"
    else:
        raise ValueError(f"Unsupported bump kind {bump!r}; expected patch|minor|major|custom")

    parse_semver(nxt)
    return nxt


def write_project_ver(new_ver: str, cmake_path: Path = DEFAULT_CMAKE_PATH) -> str:
    parse_semver(new_ver)
    text = cmake_path.read_text(encoding="utf-8")
    matches = PROJECT_VER_LINE_RE.findall(text)
    if len(matches) != 1:
        raise ValueError(
            f"Expected exactly 1 set(PROJECT_VER \"...\") in {cmake_path}, found {len(matches)}"
        )
    updated = PROJECT_VER_LINE_RE.sub(
        lambda m: f"{m.group(1)}{new_ver}{m.group(3)}",
        text,
        count=1,
    )
    cmake_path.write_text(updated, encoding="utf-8")
    return new_ver


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="ESP32-MochiBit firmware version helper")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_read = sub.add_parser("read", help="Print PROJECT_VER from firmware/CMakeLists.txt")
    p_read.add_argument("--file", type=Path, default=DEFAULT_CMAKE_PATH)

    p_check = sub.add_parser("check", help="Assert PROJECT_VER matches --expected")
    p_check.add_argument("--expected", required=True)
    p_check.add_argument("--file", type=Path, default=DEFAULT_CMAKE_PATH)

    p_bump = sub.add_parser("bump", help="Compute (and optionally write) next SemVer")
    p_bump.add_argument("kind", choices=["patch", "minor", "major", "custom"])
    p_bump.add_argument("--custom", default="", help="Exact SemVer when kind=custom")
    p_bump.add_argument("--file", type=Path, default=DEFAULT_CMAKE_PATH)
    p_bump.add_argument("--write", action="store_true", help="Write bumped version back to CMakeLists.txt")

    args = parser.parse_args(argv)
    try:
        if args.cmd == "read":
            print(read_project_ver(args.file))
            return 0
        if args.cmd == "check":
            expected = args.expected.strip()
            if expected.startswith("v"):
                expected = expected[1:]
            parse_semver(expected)
            actual = read_project_ver(args.file)
            if actual != expected:
                print(
                    f"Version mismatch: {args.file} has PROJECT_VER={actual!r}, expected {expected!r}",
                    file=sys.stderr,
                )
                return 1
            print(actual)
            return 0
        if args.cmd == "bump":
            cur = read_project_ver(args.file)
            nxt = compute_next_version(cur, args.kind, args.custom)
            if args.write and nxt != cur:
                write_project_ver(nxt, args.file)
            print(nxt)
            return 0
    except (ValueError, ImageInspectError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
