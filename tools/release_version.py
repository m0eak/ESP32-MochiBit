#!/usr/bin/env python3
"""
Read, validate, and bump PROJECT_VER in firmware/CMakeLists.txt.

Single source of truth for ESP32-MochiBit firmware semantic versions.
Zero third-party dependencies (Python 3 standard library only).
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from pack_ota_release import ImageInspectError, VERSION_RE, parse_semver

DEFAULT_CMAKE_PATH = SCRIPT_DIR.parent / "firmware" / "CMakeLists.txt"
DEFAULT_CHANGELOG_PATH = SCRIPT_DIR.parent / "CHANGELOG.md"
PROJECT_VER_LINE_RE = re.compile(
    r'^([ \t]*set\(\s*PROJECT_VER\s+")([^"]+)("\s*\)[ \t]*)$',
    re.MULTILINE,
)
CHANGELOG_HEADING_RE = re.compile(
    r'^##[ \t]+\[?v?([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?)\]?(?:[ \t]*(?:[-–—(].*)?)?[ \t]*$'
)
NOISE_COMMIT_PREFIXES = (
    "chore(community):",
    "chore(release): bump firmware version to ",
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


def normalize_version(raw: str) -> str:
    ver = raw.strip()
    if ver.startswith("v"):
        ver = ver[1:]
    parse_semver(ver)
    return ver


def extract_changelog_notes(version: str, changelog_path: Path = DEFAULT_CHANGELOG_PATH) -> str | None:
    ver = normalize_version(version)
    if not changelog_path.is_file():
        return None
    lines = changelog_path.read_text(encoding="utf-8").replace("\r\n", "\n").splitlines()
    collecting = False
    captured: list[str] = []
    for line in lines:
        if line.startswith("## ") or line.startswith("##\t"):
            m = CHANGELOG_HEADING_RE.match(line)
            if collecting:
                break
            if m and m.group(1) == ver:
                collecting = True
                continue
        elif collecting:
            captured.append(line)
    body = "\n".join(captured).strip()
    return body or None


def collect_git_commit_notes(
    version: str,
    ref: str = "HEAD",
    repo_dir: Path | None = None,
    max_commits: int = 12,
) -> str | None:
    ver = normalize_version(version)
    cwd = str(repo_dir or SCRIPT_DIR.parent)
    tag = f"v{ver}"

    prev_tag = ""
    desc = subprocess.run(
        ["git", "describe", "--tags", "--abbrev=0", "--match", "v*.*.*", "--exclude", tag, ref],
        cwd=cwd,
        capture_output=True,
        text=True,
        check=False,
    )
    if desc.returncode == 0:
        prev_tag = desc.stdout.strip()

    rev_range = f"{prev_tag}..{ref}" if prev_tag else ref
    log_cmd = ["git", "log", rev_range, "--no-merges", "--pretty=format:%s"]
    if not prev_tag:
        log_cmd.append(f"--max-count={max(200, max_commits * 4)}")
    log = subprocess.run(
        log_cmd,
        cwd=cwd,
        capture_output=True,
        text=True,
        check=False,
    )
    if log.returncode != 0:
        return None

    items: list[str] = []
    for subj in log.stdout.splitlines():
        s = subj.strip()
        if not s:
            continue
        if any(s.startswith(prefix) for prefix in NOISE_COMMIT_PREFIXES):
            continue
        items.append(f"- {s}")
        if len(items) >= max_commits:
            break
    return "\n".join(items) if items else None


def resolve_release_notes(
    version: str,
    manual_notes: str = "",
    changelog_path: Path = DEFAULT_CHANGELOG_PATH,
    ref: str = "HEAD",
    repo_dir: Path | None = None,
    max_chars: int = 1500,
) -> str:
    ver = normalize_version(version)
    manual = manual_notes.replace("\r\n", "\n").strip()
    if manual:
        notes = manual
    else:
        notes = (
            extract_changelog_notes(ver, changelog_path)
            or collect_git_commit_notes(ver, ref=ref, repo_dir=repo_dir)
            or f"ESP32-MochiBit release v{ver}"
        )
    if max_chars > 4 and len(notes) > max_chars:
        notes = notes[: max_chars - 4].rstrip() + "\n..."
    return notes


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

    p_notes = sub.add_parser(
        "notes",
        help="Resolve release notes (manual > CHANGELOG.md > git commits > default)",
    )
    p_notes.add_argument("--version", required=True, help="Release SemVer (with or without leading v)")
    p_notes.add_argument("--manual", default="", help="Optional manual override notes")
    p_notes.add_argument("--changelog", type=Path, default=DEFAULT_CHANGELOG_PATH)
    p_notes.add_argument("--ref", default="HEAD", help="Git ref used for commit-log fallback")
    p_notes.add_argument("--repo-dir", type=Path, default=SCRIPT_DIR.parent)
    p_notes.add_argument("--max-chars", type=int, default=1500)

    args = parser.parse_args(argv)
    try:
        if args.cmd == "read":
            print(read_project_ver(args.file))
            return 0
        if args.cmd == "check":
            expected = normalize_version(args.expected)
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
        if args.cmd == "notes":
            print(
                resolve_release_notes(
                    args.version,
                    manual_notes=args.manual,
                    changelog_path=args.changelog,
                    ref=args.ref,
                    repo_dir=args.repo_dir,
                    max_chars=args.max_chars,
                )
            )
            return 0
    except (ValueError, ImageInspectError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
