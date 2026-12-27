#!/usr/bin/env python3
"""Unit tests for tools/pack_ota_release.py."""

import hashlib
import json
import struct
import sys
import tempfile
import unittest
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import pack_ota_release as packer  # noqa: E402


def make_valid_esp_app_bin(
    board_id: str = "waveshare_s3_amoled_216",
    version: str = "1.1.0",
    chip_id: int = 9,
    with_app_desc: bool = True,
    with_board_desc: bool = True,
    corrupt_checksum: bool = False,
) -> bytes:
    # Build a structurally valid 1-segment ESP32-S3 app image with XOR checksum & appended SHA-256
    seg0_len = 0x200  # 512 bytes (>= 256 + 40)
    hdr = bytearray(24)
    hdr[0] = 0xE9
    hdr[1] = 1  # segment_count = 1
    struct.pack_into("<H", hdr, 0x0C, chip_id)
    hdr[0x17] = 1  # hash_appended = 1

    seg_hdr = struct.pack("<II", 0x3C000020, seg0_len)
    seg_data = bytearray(seg0_len)
    if with_app_desc:
        struct.pack_into("<I", seg_data, 0x00, 0xABCD5432)
        ver_b = version.encode("ascii")
        seg_data[0x10 : 0x10 + len(ver_b)] = ver_b
    else:
        seg_data[0x00] = 0x50
    if with_board_desc:
        struct.pack_into("<IHH", seg_data, 0x100, 0x4D4F4348, 1, 0)
        bid_b = board_id.encode("ascii")
        seg_data[0x108 : 0x108 + len(bid_b)] = bid_b

    body = bytes(hdr) + seg_hdr + bytes(seg_data)
    checksum = 0xEF
    for b in seg_data:
        checksum ^= b
    if corrupt_checksum:
        checksum ^= 0xFF
    pad_len = (16 - ((len(body) + 1) % 16)) % 16
    img_no_sha = body + (b"\x00" * pad_len) + bytes([checksum])
    return img_no_sha + hashlib.sha256(img_no_sha).digest()


class PackOtaReleaseTests(unittest.TestCase):
    def test_inspect_and_pack_valid_bin(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            app = root / "app.bin"
            app.write_bytes(make_valid_esp_app_bin())
            out = root / "ota"
            res = packer.pack_ota_output(app, out, "https://example.test/ota", notes="Test OTA")
            self.assertEqual(res["info"]["board_id"], "waveshare_s3_amoled_216")
            self.assertEqual(res["info"]["version"], "1.1.0")
            self.assertTrue((out / "waveshare_s3_amoled_216_v1.1.0_app.bin").is_file())
            mf = json.loads((out / "latest.json").read_text(encoding="utf-8"))
            self.assertEqual(mf["boards"]["waveshare_s3_amoled_216"]["version"], "1.1.0")
            self.assertTrue(mf["boards"]["waveshare_s3_amoled_216"]["url"].endswith("waveshare_s3_amoled_216_v1.1.0_app.bin"))

    def test_rejects_full_bin_missing_desc_truncated_and_bad_checksum(self) -> None:
        with self.assertRaises(packer.ImageInspectError):
            packer.inspect_app_bin(make_valid_esp_app_bin(with_app_desc=False))
        with self.assertRaises(packer.ImageInspectError):
            packer.inspect_app_bin(make_valid_esp_app_bin(with_board_desc=False))
        with self.assertRaises(packer.ImageInspectError):
            packer.inspect_app_bin(make_valid_esp_app_bin(corrupt_checksum=True))
        # Truncated right after MochiBoardDesc (328 bytes) MUST be rejected!
        with self.assertRaises(packer.ImageInspectError):
            packer.inspect_app_bin(make_valid_esp_app_bin()[:328])

    def test_validation_parameters_and_cli(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            app = Path(tmp) / "app.bin"
            raw = make_valid_esp_app_bin()
            app.write_bytes(raw)
            self.assertEqual(packer.inspect_app_bin(raw, "waveshare_s3_amoled_216", "1.1.0", len(raw))["version"], "1.1.0")
            for args in (("--expected-board", "other"), ("--expected-version", "9.9.9"), ("--max-size", str(len(raw) - 1)), ("--max-size", "0")):
                result = subprocess.run([sys.executable, str(ROOT / "tools/pack_ota_release.py"), "--app-bin", str(app), "--inspect-only", *args], capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0, args)
            for args in (("--expected-board", "waveshare_s3_amoled_216"), ("--expected-version", "1.1.0"), ("--max-size", str(len(raw)))):
                result = subprocess.run([sys.executable, str(ROOT / "tools/pack_ota_release.py"), "--app-bin", str(app), "--inspect-only", *args], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)

    def test_rejects_invalid_descriptor_strings(self) -> None:
        for board_id, version in (("../evil", "1.1.0"), ("ok", "1.1"), ("ok", "1.1.0_abc")):
            with self.subTest(board_id=board_id, version=version), self.assertRaises(packer.ImageInspectError):
                packer.inspect_app_bin(make_valid_esp_app_bin(board_id=board_id, version=version))

    def test_corrupt_manifest_is_preserved_as_error(self) -> None:
        bad_manifests = (
            "{broken",
            "[]",
            '{"schema_version": 1, "boards": "not-a-dict"}',
            '{"schema_version": 2, "boards": {}}',
            '{"schema_version": 1.0, "boards": {}}',
            '{"schema_version": true, "boards": {}}',
            '{"schema_version": 1, "boards": {"../evil": {"version": "1.0.0", "chip_id": 9, "size": 512, "sha256": "' + ("a" * 64) + '", "url": "https://x/a.bin"}}}',
            '{"schema_version": 1, "boards": {"ok_board": {"version": "1.0.0", "chip_id": 65536, "size": 512, "sha256": "' + ("a" * 64) + '", "url": "https://x/a.bin"}}}',
            '{"schema_version": 1, "boards": {"ok_board": {"version": "1.0.0", "chip_id": 9, "size": 512, "sha256": "' + ("a" * 64) + '", "url": "https://"}}}',
            '{"schema_version": 1, "boards": {"ok_board": {"version": "1.0.0", "chip_id": 9, "size": 512, "sha256": "' + ("a" * 64) + '", "url": "https://:443/fw.bin"}}}',
            '{"schema_version": 1, "boards": {"ok_board": {"version": "1.0.0", "chip_id": 9, "size": 512, "sha256": "short", "url": "https://x/a.bin"}}}',
        )
        for bad_content in bad_manifests:
            with self.subTest(bad_content=bad_content), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                app = root / "app.bin"
                app.write_bytes(make_valid_esp_app_bin())
                out = root / "ota"
                out.mkdir()
                existing_bin = out / "waveshare_s3_amoled_216_v1.1.0_app.bin"
                existing_bin.write_bytes(b"ORIGINAL_BYTES")
                manifest = out / "latest.json"
                manifest.write_text(bad_content, encoding="utf-8")
                with self.assertRaises(packer.ImageInspectError):
                    packer.pack_ota_output(app, out, "https://example.test/ota")
                self.assertEqual(manifest.read_text(encoding="utf-8"), bad_content)
                self.assertEqual(existing_bin.read_bytes(), b"ORIGINAL_BYTES")

    def test_semver_ordering_and_downgrade_guard(self) -> None:
        self.assertGreater(packer.parse_semver("1.2.0-rc.10"), packer.parse_semver("1.2.0-rc.2"))
        self.assertGreater(packer.parse_semver("1.2.0"), packer.parse_semver("1.2.0-rc.10"))
        self.assertGreater(packer.parse_semver("1.2.0-beta.1"), packer.parse_semver("1.2.0-10"))
        live = {
            "schema_version": 1,
            "boards": {
                "waveshare_s3_amoled_216": {
                    "version": "1.2.0-rc.10",
                    "chip_id": 9,
                    "size": 512,
                    "sha256": "a" * 64,
                    "url": "https://example.test/ota/a.bin",
                }
            },
        }
        # rc.2 is strictly older than rc.10 and MUST be rejected!
        with self.assertRaises(packer.ImageInspectError):
            packer.check_not_downgrade("1.2.0-rc.2", live, allow_downgrade=False)
        # allow_downgrade=True permits intentional downgrade
        packer.check_not_downgrade("1.2.0-rc.2", live, allow_downgrade=True)
        # 1.2.0 stable is newer than 1.2.0-rc.10
        packer.check_not_downgrade("1.2.0", live, allow_downgrade=False)

    def test_atomic_pack_writes_exact_inspected_bytes_without_temps(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            app = root / "app.bin"
            raw = make_valid_esp_app_bin()
            app.write_bytes(raw)
            out = root / "ota"
            res = packer.pack_ota_output(app, out, "https://example.test/ota")
            self.assertEqual(Path(res["bin_path"]).read_bytes(), raw)
            self.assertFalse(any(path.suffix == ".tmp" for path in out.iterdir()))


if __name__ == "__main__":
    unittest.main()
