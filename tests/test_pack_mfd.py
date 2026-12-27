import pathlib
import struct
import tempfile
import unittest
import zlib

from tools import pack_mfd


class PackMfdTests(unittest.TestCase):
    def _sample_blob(self, frames: int = 2) -> bytes:
        w, h = 12, 12
        pal = [0x0000, pack_mfd.rgb888_to_rgb565(255, 160, 60), pack_mfd.rgb888_to_rgb565(255, 255, 255)]
        fr_list = []
        for f in range(frames):
            px = bytearray(w * h)
            px[f] = 1
            px[w * h - 1] = 2
            fr_list.append(bytes(px))
        return pack_mfd.pack_mfd(
            category=0,
            hunger_gain=24,
            happy_gain=8,
            energy_gain=2,
            width=w,
            height=h,
            label="RAMEN",
            palette_rgb565=pal,
            frames=fr_list,
        )

    def test_valid_1_2_3_frames_roundtrip(self):
        for n in (1, 2, 3):
            blob = self._sample_blob(frames=n)
            info = pack_mfd.validate_mfd(blob, food_id="ramen")
            self.assertEqual(info["frame_count"], n)
            self.assertEqual(info["label"], "RAMEN")
            self.assertEqual(info["category"], "meal")
            self.assertEqual(info["size"], 24 + 3 * 2 + n * 144)

    def test_rejects_bad_crc_trailing_bytes_flags_and_reserved_id(self):
        blob = bytearray(self._sample_blob(frames=1))
        # Reserved built-in IDs rejected
        for reserved in ("rice", "drink", "meat", "cake"):
            with self.assertRaises(ValueError):
                pack_mfd.validate_mfd(bytes(blob), food_id=reserved)

        # Trailing garbage byte rejected
        with self.assertRaises(ValueError):
            pack_mfd.validate_mfd(bytes(blob) + b"\x00", food_id="ramen")

        # Corrupted CRC rejected
        bad_crc = bytearray(blob)
        bad_crc[-1] ^= 0x01
        with self.assertRaises(ValueError):
            pack_mfd.validate_mfd(bytes(bad_crc), food_id="ramen")

        # Non-zero flags with recomputed CRC still rejected
        bad_flags = bytearray(blob)
        bad_flags[13] = 1
        crc = zlib.crc32(bytes(bad_flags[:20] + bad_flags[24:])) & 0xFFFFFFFF
        struct.pack_into("<I", bad_flags, 20, crc)
        with self.assertRaises(ValueError):
            pack_mfd.validate_mfd(bytes(bad_flags), food_id="ramen")

    def test_rejects_out_of_range_gains_and_blank_frame(self):
        pal = [0, 0xF800]
        px = bytes([1] + [0] * 63)
        with self.assertRaises(ValueError):
            pack_mfd.pack_mfd(
                category=0, hunger_gain=41, happy_gain=0, energy_gain=0,
                width=8, height=8, label="BIG", palette_rgb565=pal, frames=[px],
            )
        with self.assertRaises(ValueError):
            pack_mfd.pack_mfd(
                category=1, hunger_gain=0, happy_gain=0, energy_gain=0,
                width=8, height=8, label="ZERO", palette_rgb565=pal, frames=[px],
            )
        with self.assertRaises(ValueError):
            pack_mfd.pack_mfd(
                category=1, hunger_gain=5, happy_gain=5, energy_gain=0,
                width=8, height=8, label="BLANK", palette_rgb565=pal, frames=[bytes(64)],
            )

    def test_cli_pack_and_validate_ascii_art(self):
        with tempfile.TemporaryDirectory() as td:
            spec_p = pathlib.Path(td) / "sushi.json"
            out_p = pathlib.Path(td) / "sushi.mfd"
            row = "..1111.."
            spec_p.write_text(
                '{"category":"meal","hunger_gain":20,"happy_gain":10,"energy_gain":0,'
                '"width":8,"height":8,"label":"SUSHI","palette":["#000000","#FF5533","#FFFFFF"],'
                f'"frames":[[{",".join([chr(34)+row+chr(34)]*8)}]]}}',
                encoding="utf-8",
            )
            self.assertEqual(pack_mfd.main(["pack", str(spec_p), "-o", str(out_p)]), 0)
            self.assertEqual(pack_mfd.main(["validate", str(out_p)]), 0)

    def test_rejects_trailing_newline_label_and_ragged_ascii_rows(self):
        pal = [0, 0xF800]
        px = bytes([1] + [0] * 63)
        with self.assertRaises(ValueError):
            pack_mfd.pack_mfd(
                category=0, hunger_gain=10, happy_gain=0, energy_gain=0,
                width=8, height=8, label="FOOD\n", palette_rgb565=pal, frames=[px],
            )
        with self.assertRaises(ValueError):
            pack_mfd.validate_mfd(self._sample_blob(frames=1), food_id="ramen\n")
        with tempfile.TemporaryDirectory() as td:
            spec_p = pathlib.Path(td) / "ragged.json"
            out_p = pathlib.Path(td) / "ragged.mfd"
            # 64 chars total across 8 rows, but row 0 has 9 chars and row 1 has 7 chars
            rows = ["..1111...", "..1111.", "..1111..", "..1111..", "..1111..", "..1111..", "..1111..", "..1111.."]
            spec_p.write_text(
                '{"category":"meal","hunger_gain":10,"happy_gain":0,"energy_gain":0,'
                '"width":8,"height":8,"label":"RAG","palette":["#000000","#FF5533"],'
                f'"frames":[[{",".join([chr(34)+r+chr(34) for r in rows])}]]}}',
                encoding="utf-8",
            )
            with self.assertRaises(ValueError):
                pack_mfd.main(["pack", str(spec_p), "-o", str(out_p)])


if __name__ == "__main__":
    unittest.main()
