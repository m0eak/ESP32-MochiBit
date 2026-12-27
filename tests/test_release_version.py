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


if __name__ == "__main__":
    unittest.main()
