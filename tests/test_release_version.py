import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))

import release_version as rv
from pack_ota_release import ImageInspectError


SAMPLE_CMAKE = """cmake_minimum_required(VERSION 3.16)
if(NOT DEFINED PROJECT_VER OR "${PROJECT_VER}" STREQUAL "")
    set(PROJECT_VER "1.4.2")
endif()
project(esp32_mochibit)
"""


class ReleaseVersionTests(unittest.TestCase):
    def test_reads_real_repo_cmake(self):
        ver = rv.read_project_ver()
        self.assertRegex(ver, r"^\d+\.\d+\.\d+")

    def test_compute_patch_minor_major_and_prerelease(self):
        self.assertEqual(rv.compute_next_version("1.4.2", "patch"), "1.4.3")
        self.assertEqual(rv.compute_next_version("1.4.2", "minor"), "1.5.0")
        self.assertEqual(rv.compute_next_version("1.4.2", "major"), "2.0.0")
        self.assertEqual(rv.compute_next_version("1.5.0-rc.1", "patch"), "1.5.0")
        self.assertEqual(rv.compute_next_version("1.4.2", "custom", "v1.6.0-beta.2"), "1.6.0-beta.2")

    def test_rejects_invalid_custom_version(self):
        with self.assertRaises(ImageInspectError):
            rv.compute_next_version("1.4.2", "custom", "not-a-semver")
        with self.assertRaises(ImageInspectError):
            rv.compute_next_version("1.4.2", "custom", "")

    def test_write_and_check_roundtrip(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "CMakeLists.txt"
            p.write_text(SAMPLE_CMAKE, encoding="utf-8")
            self.assertEqual(rv.read_project_ver(p), "1.4.2")
            rv.write_project_ver("1.5.0", p)
            self.assertEqual(rv.read_project_ver(p), "1.5.0")
            self.assertEqual(rv.main(["check", "--expected", "v1.5.0", "--file", str(p)]), 0)
            self.assertEqual(rv.main(["check", "--expected", "1.4.2", "--file", str(p)]), 1)

    def test_extract_changelog_notes_variants(self):
        sample = """# Changelog

## [v1.4.9] - 2026-12-31
- 新增：支持多行更新说明
- 修复：某个边角问题

## v1.4.8
- 新增：生病针筒图标

## v1.4.7 (2026-12-31)
- 修复：CDN gzip OTA 校验
"""
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / "CHANGELOG.md"
            p.write_text(sample, encoding="utf-8")
            self.assertEqual(
                rv.extract_changelog_notes("1.4.9", p),
                "- 新增：支持多行更新说明\n- 修复：某个边角问题",
            )
            self.assertEqual(rv.extract_changelog_notes("v1.4.8", p), "- 新增：生病针筒图标")
            self.assertEqual(rv.extract_changelog_notes("1.4.7", p), "- 修复：CDN gzip OTA 校验")
            self.assertIsNone(rv.extract_changelog_notes("1.4.6", p))

    def test_resolve_release_notes_priority_and_git_fallback(self):
        with tempfile.TemporaryDirectory() as td:
            repo = Path(td)
            def git(*args: str):
                subprocess.run(["git", *args], cwd=repo, check=True, capture_output=True, text=True)

            git("init")
            git("config", "user.name", "tester")
            git("config", "user.email", "tester@example.com")
            (repo / "a.txt").write_text("1", encoding="utf-8")
            git("add", "a.txt")
            git("commit", "-m", "feat: initial")
            git("tag", "-a", "v1.4.8", "-m", "v1.4.8")

            (repo / "a.txt").write_text("2", encoding="utf-8")
            git("add", "a.txt")
            git("commit", "-m", "chore(community): refresh unified pet/food/game registry")

            (repo / "a.txt").write_text("3", encoding="utf-8")
            git("add", "a.txt")
            git("commit", "-m", "fix(ui): polish syringe pixels")

            (repo / "a.txt").write_text("4", encoding="utf-8")
            git("add", "a.txt")
            git("commit", "-m", "chore(release): bump firmware version to v1.4.9")

            # 1. Manual override wins over everything
            self.assertEqual(
                rv.resolve_release_notes("1.4.9", manual_notes="手动发布说明", changelog_path=repo / "CHANGELOG.md", repo_dir=repo),
                "手动发布说明",
            )
            # 2. Without CHANGELOG, falls back to filtered git commits (excluding bot & bump commits)
            self.assertEqual(
                rv.resolve_release_notes("1.4.9", changelog_path=repo / "CHANGELOG.md", repo_dir=repo),
                "- fix(ui): polish syringe pixels",
            )
            # 3. With CHANGELOG section present, CHANGELOG wins over git log
            (repo / "CHANGELOG.md").write_text("## v1.4.9\n- 修复：针筒细节\n", encoding="utf-8")
            self.assertEqual(
                rv.resolve_release_notes("1.4.9", changelog_path=repo / "CHANGELOG.md", repo_dir=repo),
                "- 修复：针筒细节",
            )
            # 4. Truncation guard
            long_manual = "A" * 40
            trunc = rv.resolve_release_notes("1.4.9", manual_notes=long_manual, max_chars=16)
            self.assertLessEqual(len(trunc), 16)
            self.assertTrue(trunc.endswith("\n..."))

            # 5. CLI '=' flag syntax safely passes dash-prefixed bullet/markdown notes
            dash_notes = "- 新增：多行说明\n---"
            self.assertEqual(
                rv.main(["notes", "--version=1.4.9", f"--manual={dash_notes}"]),
                0,
            )


if __name__ == "__main__":
    unittest.main()
