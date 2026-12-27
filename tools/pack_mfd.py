#!/usr/bin/env python3
"""
ESP32-MochiBit .mfd v1 Food Plugin Packager & Validator.

Binary format (.mfd v1, little-endian, max valid payload 824 B):
  Offset  Size  Field
  0       4     magic           "MFD1"
  4       1     version         1
  5       1     category        0 = Meal, 1 = Snack
  6       1     hunger_gain     0..40
  7       1     happy_gain      0..25
  8       1     energy_gain     0..15  (sum > 0)
  9       1     width           8..16
  10      1     height          8..16
  11      1     frame_count     1..3
  12      1     palette_size    2..16  (index 0 = transparent)
  13      1     flags           0
  14      6     label           1..5 uppercase ASCII [A-Z0-9 /-], zero-padded tail
  20      4     crc32           IEEE 802.3 CRC32 over header[0..19] || palette || frames
  24      2*P   palette_rgb565  P * u16 LE
  24+2*P  F*W*H pixels          each byte < P, each frame has >= 1 non-zero pixel
"""
from __future__ import annotations

import argparse
import json
import pathlib
import re
import struct
import sys
import zlib
from typing import Sequence

MFD_MAGIC = b"MFD1"
MFD_VERSION = 1
MFD_HEADER_BYTES = 24
MFD_MAX_CONTAINER_BYTES = 2048
RESERVED_FOOD_IDS = frozenset({"rice", "drink", "meat", "cake"})
SLUG_RE = re.compile(r"\A[a-z0-9_-]{1,15}\Z")
LABEL_RE = re.compile(r"\A[A-Z0-9 /-]{1,5}\Z")


def rgb888_to_rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def parse_color_rgb565(val: int | str | Sequence[int]) -> int:
    if isinstance(val, int):
        if not (0 <= val <= 0xFFFF):
            raise ValueError(f"RGB565 integer out of range: {val}")
        return val
    if isinstance(val, str):
        s = val.strip().lstrip("#")
        if len(s) != 6:
            raise ValueError(f"Expected #RRGGBB hex color, got {val!r}")
        return rgb888_to_rgb565(int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16))
    if isinstance(val, (list, tuple)) and len(val) == 3:
        return rgb888_to_rgb565(int(val[0]), int(val[1]), int(val[2]))
    raise ValueError(f"Unsupported color specification: {val!r}")


def pack_mfd(
    *,
    category: int,
    hunger_gain: int,
    happy_gain: int,
    energy_gain: int,
    width: int,
    height: int,
    label: str,
    palette_rgb565: Sequence[int],
    frames: Sequence[bytes | bytearray | Sequence[int]],
) -> bytes:
    if category not in (0, 1):
        raise ValueError("category must be 0 (Meal) or 1 (Snack)")
    if not (0 <= hunger_gain <= 40 and 0 <= happy_gain <= 25 and 0 <= energy_gain <= 15):
        raise ValueError("gains out of range (hunger 0..40, happy 0..25, energy 0..15)")
    if hunger_gain + happy_gain + energy_gain <= 0:
        raise ValueError("at least one gain must be > 0")
    if not (8 <= width <= 16 and 8 <= height <= 16):
        raise ValueError("width and height must be in 8..16")
    if not (1 <= len(frames) <= 3):
        raise ValueError("frame_count must be 1..3")
    if not (2 <= len(palette_rgb565) <= 16):
        raise ValueError("palette_size must be 2..16")
    if not LABEL_RE.match(label) or not label.strip():
        raise ValueError("label must be 1..5 uppercase ASCII [A-Z0-9 /-] with non-space content")

    label_bytes = label.encode("ascii").ljust(6, b"\x00")
    pal_bytes = b"".join(struct.pack("<H", int(c) & 0xFFFF) for c in palette_rgb565)
    frame_pixels = width * height
    frame_chunks = []
    for fi, fr in enumerate(frames):
        fb = bytes(fr)
        if len(fb) != frame_pixels:
            raise ValueError(f"frame {fi} length {len(fb)} != {frame_pixels}")
        if any(px >= len(palette_rgb565) for px in fb):
            raise ValueError(f"frame {fi} contains pixel index >= palette_size")
        if not any(px != 0 for px in fb):
            raise ValueError(f"frame {fi} is completely blank")
        frame_chunks.append(fb)

    payload = pal_bytes + b"".join(frame_chunks)
    hdr_prefix = struct.pack(
        "<4sBBBBBBBBBB6s",
        MFD_MAGIC,
        MFD_VERSION,
        category,
        hunger_gain,
        happy_gain,
        energy_gain,
        width,
        height,
        len(frames),
        len(palette_rgb565),
        0,  # flags
        label_bytes,
    )
    crc = zlib.crc32(hdr_prefix + payload) & 0xFFFFFFFF
    blob = hdr_prefix + struct.pack("<I", crc) + payload
    validate_mfd(blob)
    return blob


def validate_mfd(data: bytes, food_id: str | None = None) -> dict:
    if food_id is not None:
        if not SLUG_RE.match(food_id):
            raise ValueError(f"invalid food id {food_id!r}")
        if food_id in RESERVED_FOOD_IDS:
            raise ValueError(f"reserved built-in food id {food_id!r}")
    if len(data) < MFD_HEADER_BYTES or len(data) > MFD_MAX_CONTAINER_BYTES:
        raise ValueError(f"invalid .mfd size: {len(data)}")
    magic, ver, cat, hunger, happy, energy, w, h, fcnt, psize, flags, raw_label, stored_crc = struct.unpack(
        "<4sBBBBBBBBBB6sI", data[:MFD_HEADER_BYTES]
    )
    if magic != MFD_MAGIC:
        raise ValueError("bad magic (expected MFD1)")
    if ver != MFD_VERSION:
        raise ValueError(f"unsupported version {ver}")
    if cat not in (0, 1):
        raise ValueError(f"invalid category {cat}")
    if hunger > 40 or happy > 25 or energy > 15 or (hunger + happy + energy) == 0:
        raise ValueError("invalid nutrition gains")
    if not (8 <= w <= 16 and 8 <= h <= 16):
        raise ValueError(f"invalid dimensions {w}x{h}")
    if not (1 <= fcnt <= 3):
        raise ValueError(f"invalid frame_count {fcnt}")
    if not (2 <= psize <= 16):
        raise ValueError(f"invalid palette_size {psize}")
    if flags != 0:
        raise ValueError(f"non-zero flags {flags}")
    if raw_label[5] != 0:
        raise ValueError("label missing NUL terminator")
    nul_idx = raw_label.index(0)
    if any(b != 0 for b in raw_label[nul_idx:]):
        raise ValueError("label tail not zero-padded")
    label = raw_label[:nul_idx].decode("ascii", errors="strict")
    if not LABEL_RE.match(label) or not label.strip():
        raise ValueError(f"invalid label {label!r}")

    expected_len = MFD_HEADER_BYTES + psize * 2 + fcnt * w * h
    if len(data) != expected_len:
        raise ValueError(f"length mismatch: got {len(data)}, expected {expected_len}")
    actual_crc = zlib.crc32(data[:20] + data[MFD_HEADER_BYTES:]) & 0xFFFFFFFF
    if stored_crc != actual_crc:
        raise ValueError(f"CRC32 mismatch: stored=0x{stored_crc:08x} actual=0x{actual_crc:08x}")

    px_off = MFD_HEADER_BYTES + psize * 2
    fp = w * h
    for fi in range(fcnt):
        fr = data[px_off + fi * fp : px_off + (fi + 1) * fp]
        if any(b >= psize for b in fr):
            raise ValueError(f"frame {fi} pixel >= palette_size")
        if not any(b != 0 for b in fr):
            raise ValueError(f"frame {fi} is blank")

    return {
        "version": ver,
        "category": "snack" if cat == 1 else "meal",
        "hunger_gain": hunger,
        "happy_gain": happy,
        "energy_gain": energy,
        "width": w,
        "height": h,
        "frame_count": fcnt,
        "palette_size": psize,
        "label": label,
        "size": len(data),
    }


def main(argv: Sequence[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Pack or validate ESP32-MochiBit .mfd v1 food plugins")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_pack = sub.add_parser("pack", help="Pack JSON food spec into .mfd v1")
    p_pack.add_argument("spec_json", type=pathlib.Path)
    p_pack.add_argument("-o", "--out", type=pathlib.Path, required=True)

    p_val = sub.add_parser("validate", help="Validate an existing .mfd file")
    p_val.add_argument("mfd_file", type=pathlib.Path)

    args = ap.parse_args(argv)
    if args.cmd == "validate":
        data = args.mfd_file.read_bytes()
        info = validate_mfd(data, food_id=args.mfd_file.stem.lower())
        print(json.dumps(info, ensure_ascii=False))
        return 0

    spec = json.loads(args.spec_json.read_text(encoding="utf-8"))
    cat_raw = spec.get("category", "meal")
    cat = 1 if (cat_raw == 1 or str(cat_raw).lower() == "snack") else 0
    pal = [parse_color_rgb565(c) for c in spec["palette"]]
    width = int(spec["width"])
    height = int(spec["height"])
    frames_raw = spec["frames"]
    frames = []
    for fi, fr in enumerate(frames_raw):
        if isinstance(fr, list) and fr and isinstance(fr[0], str):
            # ASCII pixel art rows: '.' or ' ' = 0, '1'..'9' = 1..9, 'a'..'f'/'A'..'F' = 10..15
            if len(fr) != height:
                raise ValueError(f"frame {fi} row count {len(fr)} != height {height}")
            buf = bytearray()
            for ri, row in enumerate(fr):
                if not isinstance(row, str) or len(row) != width:
                    raise ValueError(f"frame {fi} row {ri} width {len(row) if isinstance(row, str) else 'N/A'} != width {width}")
                for ch in row:
                    if ch in (".", " "):
                        buf.append(0)
                    else:
                        buf.append(int(ch, 16))
            frames.append(bytes(buf))
        else:
            frames.append(bytes(int(x) for x in fr))

    blob = pack_mfd(
        category=cat,
        hunger_gain=int(spec.get("hunger_gain", 0)),
        happy_gain=int(spec.get("happy_gain", 0)),
        energy_gain=int(spec.get("energy_gain", 0)),
        width=width,
        height=height,
        label=str(spec["label"]),
        palette_rgb565=pal,
        frames=frames,
    )
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(blob)
    print(f"[PASS] packed {args.out} ({len(blob)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
