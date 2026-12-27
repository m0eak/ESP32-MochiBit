#!/usr/bin/env python3
"""Unit tests for tools/pet_registry_indexer.py."""

import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import pet_registry_indexer as idx  # noqa: E402


def make_tspr(frames: int = 4, w: int = 16, h: int = 16, pal_size: int = 3, blank_frame: int = -1) -> bytes:
    header = struct.pack("<4sHHBBBB", b"TSPR", w, h, frames, 4, pal_size, 0)
    palette = b"".join(struct.pack("<H", 0 if i == 0 else (0x07E0 + i)) for i in range(pal_size))
    body = bytearray()
    for f in range(frames):
        fill = 0 if f == blank_frame else 1
        body.extend(bytes([fill]) * (w * h))
    return header + palette + bytes(body)


class PetRegistryIndexerTests(unittest.TestCase):
    def test_valid_4_and_12_frame_local_repo(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "corgi.tspr").write_bytes(make_tspr(12, 32, 32, 8))
            (root / "preview.png").write_bytes(b"\x89PNG\r\n\x1a\nfake")
            (root / "mochi-pet.json").write_text(
                json.dumps(
                    {
                        "schema_version": 1,
                        "id": "corgi",
                        "name": "CORGI",
                        "author": "alice",
                        "version": "1.0.0",
                        "description": "Cute corgi pet",
                        "tspr": "corgi.tspr",
                        "preview": "preview.png",
                        "tags": ["dog", "12f"],
                    }
                ),
                encoding="utf-8",
            )
            pets = idx.validate_local_repo(root)
            self.assertEqual(len(pets), 1)
            self.assertEqual(pets[0]["id"], "corgi")
            self.assertEqual(pets[0]["frames"], 12)
            self.assertEqual(pets[0]["width"], 32)
            self.assertEqual(pets[0]["size_bytes"], 12 + 16 + 12 * 32 * 32)

    def test_rejects_reserved_mochi_and_bad_id(self) -> None:
        with self.assertRaises(idx.ValidationError):
            idx.validate_pet_entry_fields({"id": "mochi", "name": "MOCHI", "tspr": "m.tspr"})
        with self.assertRaises(idx.ValidationError):
            idx.validate_pet_entry_fields({"id": "Corgi!", "name": "CORGI", "tspr": "c.tspr"})
        with self.assertRaises(idx.ValidationError):
            idx.validate_pet_entry_fields({"id": "corgi\n", "name": "CORGI", "tspr": "c.tspr"})
        with self.assertRaises(idx.ValidationError):
            idx.validate_pet_entry_fields({"id": "corgi", "name": "CORGI\n", "tspr": "c.tspr"})
        with self.assertRaises(idx.ValidationError):
            idx.validate_pet_entry_fields({"id": "corgi", "name": "柯基", "tspr": "c.tspr"})
        with self.assertRaises(idx.ValidationError):
            idx.normalize_manifest_entries({"schema_version": True, "id": "corgi", "tspr": "c.tspr"})
        with self.assertRaises(idx.ValidationError):
            idx.normalize_manifest_entries({"schema_version": 1.0, "id": "corgi", "tspr": "c.tspr"})

    def test_rejects_path_traversal(self) -> None:
        with self.assertRaises(idx.ValidationError):
            idx.validate_pet_entry_fields({"id": "corgi", "name": "CORGI", "tspr": "../evil.tspr"})
        with self.assertRaises(idx.ValidationError):
            idx.validate_pet_entry_fields({"id": "corgi", "name": "CORGI", "tspr": "packs/../corgi.tspr"})
        with self.assertRaises(idx.ValidationError):
            idx.validate_pet_entry_fields({"id": "corgi", "name": "CORGI", "tspr": "/etc/passwd.tspr"})

    def test_rejects_corrupt_tspr_binaries(self) -> None:
        good = make_tspr(4, 16, 16, 3)
        self.assertEqual(idx.validate_tspr_bytes(good)["frames"], 4)

        # Trailing garbage byte
        with self.assertRaises(idx.ValidationError):
            idx.validate_tspr_bytes(good + b"\x00")
        # Invalid frame count
        with self.assertRaises(idx.ValidationError):
            idx.validate_tspr_bytes(make_tspr(5, 16, 16, 3))
        # Blank frame 2
        with self.assertRaises(idx.ValidationError):
            idx.validate_tspr_bytes(make_tspr(4, 16, 16, 3, blank_frame=2))
        # Oversized dimensions
        with self.assertRaises(idx.ValidationError):
            idx.validate_tspr_bytes(make_tspr(4, 49, 32, 3))

    def test_multi_pet_manifest_supported(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "packs").mkdir()
            (root / "packs" / "poyo.tspr").write_bytes(make_tspr(4, 16, 16, 3))
            (root / "packs" / "rex.tspr").write_bytes(make_tspr(12, 16, 16, 4))
            (root / "mochi-pet.json").write_text(
                json.dumps(
                    {
                        "schema_version": 1,
                        "author": "bob",
                        "pets": [
                            {"id": "poyo", "name": "POYO", "tspr": "packs/poyo.tspr"},
                            {"id": "rex", "name": "REX", "tspr": "packs/rex.tspr"},
                        ],
                    }
                ),
                encoding="utf-8",
            )
            pets = idx.validate_local_repo(root)
            self.assertEqual([p["id"] for p in pets], ["poyo", "rex"])
            self.assertEqual(pets[0]["author"], "bob")

    def test_forgejo_indexer_pins_commit_sha_and_raw_urls(self):
        from unittest import mock

        tspr_bytes = make_tspr(12, 16, 16, 4)
        fake_sha = "a" * 40
        manifest = json.dumps(
            {
                "schema_version": 1,
                "id": "shiba",
                "name": "SHIBA",
                "author": "example-owner",
                "tspr": "shiba.tspr",
                "preview": "preview.png",
            }
        ).encode("utf-8")

        def fake_get(url, headers=None, max_bytes=2 * 1024 * 1024):
            if "/api/v1/repos/search?" in url:
                return json.dumps(
                    {
                        "ok": True,
                        "data": [
                            {
                                "full_name": "example-owner/ESP32-MochiBit-Pet-Shiba",
                                "default_branch": "main",
                                "html_url": "https://forgejo.example.test/example-owner/ESP32-MochiBit-Pet-Shiba",
                                "owner": {"login": "example-owner"},
                                "stars_count": 3,
                                "archived": False,
                                "fork": False,
                                "private": False,
                            }
                        ],
                    }
                ).encode("utf-8")
            if url.endswith("/api/v1/repos/example-owner/ESP32-MochiBit-Pet-Shiba/branches/main"):
                return json.dumps({"commit": {"id": fake_sha}}).encode("utf-8")
            if url.endswith(f"/api/v1/repos/example-owner/ESP32-MochiBit-Pet-Shiba/raw/mochi-pet.json?ref={fake_sha}"):
                return manifest
            if url.endswith(f"/api/v1/repos/example-owner/ESP32-MochiBit-Pet-Shiba/raw/shiba.tspr?ref={fake_sha}"):
                return tspr_bytes
            if url.endswith(f"/api/v1/repos/example-owner/ESP32-MochiBit-Pet-Shiba/raw/preview.png?ref={fake_sha}"):
                return b"\x89PNG\r\n\x1a\n" + b"\x00" * 16
            raise AssertionError(f"Unexpected URL: {url}")

        with mock.patch.object(idx, "http_get_bytes", side_effect=fake_get):
            reg = idx.scan_forgejo_to_registry("https://forgejo.example.test", "esp32-mochibit-pet", token=None)

        self.assertEqual(reg["pet_count"], 1)
        self.assertEqual(reg["rejected_count"], 0)
        pet = reg["pets"][0]
        self.assertEqual(pet["id"], "shiba")
        self.assertEqual(pet["commit"], fake_sha)
        self.assertEqual(
            pet["tspr_url"],
            f"https://forgejo.example.test/api/v1/repos/example-owner/ESP32-MochiBit-Pet-Shiba/raw/shiba.tspr?ref={fake_sha}",
        )

    def test_valid_local_food_and_game_repos_and_rejections(self) -> None:
        import pack_mfd
        import mgm_compiler

        # Valid food repo (auto-detects mochi-food.json)
        ramen_mfd = pack_mfd.pack_mfd(
            category=0,
            hunger_gain=35,
            happy_gain=15,
            energy_gain=5,
            width=8,
            height=8,
            label="RAMEN",
            palette_rgb565=[0x0000, 0xF800, 0xFFE0],
            frames=[bytes([1] * 64), bytes([2] * 64)],
        )
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "ramen.mfd").write_bytes(ramen_mfd)
            (root / "mochi-food.json").write_text(
                json.dumps(
                    {
                        "schema_version": 1,
                        "id": "ramen",
                        "name": "RAMEN",
                        "author": "example-owner",
                        "mfd": "ramen.mfd",
                        "tags": ["meal", "hot"],
                    }
                ),
                encoding="utf-8",
            )
            items = idx.validate_local_repo(root)
            self.assertEqual(len(items), 1)
            self.assertEqual(items[0]["kind"], "food")
            self.assertEqual(items[0]["category"], "meal")
            self.assertEqual(items[0]["hunger_gain"], 35)

            # Corrupt CRC32 in .mfd must fail
            bad = bytearray(ramen_mfd)
            bad[-1] ^= 0x01
            (root / "ramen.mfd").write_bytes(bytes(bad))
            with self.assertRaises(idx.ValidationError):
                idx.validate_local_repo(root, kind="food")

        # Reserved food id rejected
        with self.assertRaises(idx.ValidationError):
            idx.validate_entry_fields({"id": "rice", "name": "RICE", "mfd": "rice.mfd"}, kind="food")

        # Valid game repo using compiled catch.mgm
        catch_mgm = (ROOT / "examples" / "games" / "catch.mgm").read_bytes()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "catch.mgm").write_bytes(catch_mgm)
            (root / "mochi-game.json").write_text(
                json.dumps(
                    {
                        "schema_version": 1,
                        "id": "catch",
                        "name": "CATCH",
                        "author": "example-owner",
                        "mgm": "catch.mgm",
                        "tags": ["arcade"],
                    }
                ),
                encoding="utf-8",
            )
            items = idx.validate_local_repo(root)
            self.assertEqual(len(items), 1)
            self.assertEqual(items[0]["kind"], "game")
            self.assertEqual(items[0]["vm_api_version"], 1)
            self.assertGreater(items[0]["code_size"], 0)

        # Reserved game id & path traversal rejected
        with self.assertRaises(idx.ValidationError):
            idx.validate_entry_fields({"id": "guess_lr", "name": "GUESS", "mgm": "g.mgm"}, kind="game")
        with self.assertRaises(idx.ValidationError):
            idx.validate_entry_fields({"id": "catch", "name": "CATCH", "mgm": "../catch.mgm"}, kind="game")
        # Corrupt .mgm CRC rejected
        bad_mgm = bytearray(catch_mgm)
        bad_mgm[-1] ^= 0xFF
        with self.assertRaises(idx.ValidationError):
            idx.validate_mgm_bytes(bytes(bad_mgm), game_id="catch")
        # Keep mgm_compiler import referenced cleanly
        self.assertEqual(mgm_compiler.validate_mgm_bytes(catch_mgm, game_id="catch")["label"], "CATCH")

    def test_forgejo_unified_all_kinds_registry(self) -> None:
        from unittest import mock
        import pack_mfd

        tspr_bytes = make_tspr(12, 16, 16, 4)
        ramen_mfd = pack_mfd.pack_mfd(
            category=0, hunger_gain=35, happy_gain=15, energy_gain=5,
            width=8, height=8, label="RAMEN", palette_rgb565=[0x0000, 0xF800],
            frames=[bytes([1] * 64)],
        )
        catch_mgm = (ROOT / "examples" / "games" / "catch.mgm").read_bytes()
        sha_p, sha_f, sha_g = "1" * 40, "2" * 40, "3" * 40

        def fake_get(url, headers=None, max_bytes=2 * 1024 * 1024):
            if "q=esp32-mochibit-pet" in url:
                return json.dumps({"data": [{"full_name": "example-owner/Pet-Shiba", "default_branch": "main", "owner": {"login": "example-owner"}, "stars_count": 5}]}).encode()
            if "q=esp32-mochibit-food" in url:
                return json.dumps({"data": [{"full_name": "example-owner/Food-Ramen", "default_branch": "main", "owner": {"login": "example-owner"}, "stars_count": 4}]}).encode()
            if "q=esp32-mochibit-game" in url:
                return json.dumps({"data": [{"full_name": "example-owner/Game-Catch", "default_branch": "main", "owner": {"login": "example-owner"}, "stars_count": 6}]}).encode()
            if url.endswith("/Pet-Shiba/branches/main"):
                return json.dumps({"commit": {"id": sha_p}}).encode()
            if url.endswith("/Food-Ramen/branches/main"):
                return json.dumps({"commit": {"id": sha_f}}).encode()
            if url.endswith("/Game-Catch/branches/main"):
                return json.dumps({"commit": {"id": sha_g}}).encode()
            if f"/Pet-Shiba/raw/mochi-pet.json?ref={sha_p}" in url:
                return json.dumps({"schema_version": 1, "id": "shiba", "name": "SHIBA", "tspr": "shiba.tspr"}).encode()
            if f"/Pet-Shiba/raw/shiba.tspr?ref={sha_p}" in url:
                return tspr_bytes
            if f"/Food-Ramen/raw/mochi-food.json?ref={sha_f}" in url:
                return json.dumps({"schema_version": 1, "id": "ramen", "name": "RAMEN", "mfd": "ramen.mfd"}).encode()
            if f"/Food-Ramen/raw/ramen.mfd?ref={sha_f}" in url:
                return ramen_mfd
            if f"/Game-Catch/raw/mochi-game.json?ref={sha_g}" in url:
                return json.dumps({"schema_version": 1, "id": "catch", "name": "CATCH", "mgm": "catch.mgm"}).encode()
            if f"/Game-Catch/raw/catch.mgm?ref={sha_g}" in url:
                return catch_mgm
            raise AssertionError(f"Unexpected URL: {url}")

        with mock.patch.object(idx, "http_get_bytes", side_effect=fake_get):
            reg = idx.scan_all_forgejo_to_registry("https://forgejo.example.test", token=None)

        self.assertEqual(reg["pet_count"], 1)
        self.assertEqual(reg["food_count"], 1)
        self.assertEqual(reg["game_count"], 1)
        self.assertEqual(reg["rejected_count"], 0)
        import zlib
        self.assertEqual(reg["pets"][0]["id"], "shiba")
        self.assertEqual(reg["pets"][0]["crc32"], f"{zlib.crc32(tspr_bytes) & 0xFFFFFFFF:08x}")
        self.assertEqual(reg["foods"][0]["id"], "ramen")
        self.assertEqual(reg["foods"][0]["hunger_gain"], 35)
        self.assertEqual(reg["foods"][0]["crc32"], f"{zlib.crc32(ramen_mfd) & 0xFFFFFFFF:08x}")
        self.assertEqual(reg["games"][0]["id"], "catch")
        self.assertEqual(reg["games"][0]["crc32"], f"{zlib.crc32(catch_mgm) & 0xFFFFFFFF:08x}")
        self.assertTrue(reg["games"][0]["mgm_url"].endswith(f"/Game-Catch/raw/catch.mgm?ref={sha_g}"))

    def test_registry_size_contract_compacts_and_enforces_cap(self) -> None:
        reg = {"schema_version": 1, "pets": [{"id": f"p{i}", "name": "PET", "description": "x" * 40} for i in range(40)]}
        pretty_sz = len((json.dumps(reg, ensure_ascii=False, indent=2) + "\n").encode("utf-8"))
        compact_sz = len((json.dumps(reg, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8"))
        self.assertGreater(pretty_sz, compact_sz)
        # Fits pretty
        self.assertIn("\n  ", idx.serialize_registry_json(reg, max_bytes=pretty_sz))
        # Falls back to compact when pretty exceeds cap
        out_compact = idx.serialize_registry_json(reg, max_bytes=pretty_sz - 1)
        self.assertLessEqual(len(out_compact.encode("utf-8")), compact_sz)
        # Fails cleanly when even compact exceeds cap
        with self.assertRaises(idx.ValidationError):
            idx.serialize_registry_json(reg, max_bytes=compact_sz - 1)


if __name__ == "__main__":
    unittest.main()
