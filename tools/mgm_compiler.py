#!/usr/bin/env python3
"""MochiVM v1 `.mgm` compiler, assembler, validator & disassembler (zero external dependencies).

Exact binary specification matches `core/games/mochi_vm.cpp` and `platform/sim_web/index.html` 1:1.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import re
import struct
import sys
import zlib
from typing import Dict, List, Tuple

MGM_MAGIC = b"MGM1"
MGM_HEADER_BYTES = 32
MGM_MAX_BYTES = 8192
MGM_VERSION_1 = 1
MGM_VM_API_V1 = 1
MGM_FLAG_USES_PET_SPRITE = 0x01
MGM_MAX_SPRITES = 8
MGM_MIN_PALETTE = 2
MGM_MAX_PALETTE = 32
MGM_MIN_ICON_DIM = 8
MGM_MAX_ICON_DIM = 16
MGM_MAX_SPRITE_DIM = 24
MGM_MAX_CODE_BYTES = 3072
MGM_MAX_CONST_BYTES = 512
MGM_MAX_SPRITE_DATA_BYTES = 3584

RESERVED_GAME_IDS = {"guess_lr"}
STRICT_ID_RE = re.compile(r"\A[a-z0-9_-]{1,15}\Z")
LABEL_CHAR_RE = re.compile(r"\A[A-Z0-9 /-]{1,5}\Z")

OPCODES: Dict[str, Tuple[int, str]] = {
    "HALT":     (0x00, "none"),
    "PUSH_I8":  (0x01, "i8"),
    "PUSH_I16": (0x02, "i16"),
    "PUSH_I32": (0x03, "i32"),
    "POP":      (0x04, "none"),
    "DUP":      (0x05, "none"),
    "SWAP":     (0x06, "none"),
    "OVER":     (0x07, "none"),
    "ADD":      (0x10, "none"),
    "SUB":      (0x11, "none"),
    "MUL":      (0x12, "none"),
    "DIV":      (0x13, "none"),
    "MOD":      (0x14, "none"),
    "NEG":      (0x15, "none"),
    "ABS":      (0x16, "none"),
    "AND":      (0x18, "none"),
    "OR":       (0x19, "none"),
    "XOR":      (0x1A, "none"),
    "SHL":      (0x1B, "none"),
    "SHR":      (0x1C, "none"),
    "EQ":       (0x20, "none"),
    "NEQ":      (0x21, "none"),
    "LT":       (0x22, "none"),
    "LE":       (0x23, "none"),
    "GT":       (0x24, "none"),
    "GE":       (0x25, "none"),
    "LOAD":     (0x30, "none"),
    "STORE":    (0x31, "none"),
    "LOAD_I":   (0x32, "u8"),
    "STORE_I":  (0x33, "u8"),
    "JMP":      (0x40, "u16_label"),
    "JZ":       (0x41, "u16_label"),
    "JNZ":      (0x42, "u16_label"),
    "CALL":     (0x43, "u16_label"),
    "RET":      (0x44, "none"),
    "SYS":      (0x50, "sys"),
}

OP_BY_BYTE: Dict[int, Tuple[str, str]] = {code: (name, fmt) for name, (code, fmt) in OPCODES.items()}

SYSCALLS: Dict[str, int] = {
    "INPUT":       0x01,
    "TOUCH_X":     0x02,
    "TOUCH_Y":     0x03,
    "ELAPSED_MS":  0x04,
    "RAND":        0x05,
    "PIXEL":       0x11,
    "RECT":        0x12,
    "TEXT":        0x13,
    "DRAW_SPRITE": 0x14,
    "DRAW_PET":    0x15,
    "SFX":         0x20,
    "FINISH":      0x30,
}

SYS_BY_BYTE: Dict[int, str] = {v: k for k, v in SYSCALLS.items()}

OPERAND_SIZES = {"none": 0, "i8": 1, "u8": 1, "sys": 1, "i16": 2, "u16_label": 2, "i32": 4}


def rgb888_to_565(hex_str: str) -> int:
    s = hex_str.strip().lstrip("#")
    if len(s) != 6:
        raise ValueError(f"Expected 6-hex RGB color, got {hex_str!r}")
    r = int(s[0:2], 16)
    g = int(s[2:4], 16)
    b = int(s[4:6], 16)
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def compute_mgm_crc32(data: bytes) -> int:
    crc = zlib.crc32(data[:28], 0)
    crc = zlib.crc32(data[32:], crc)
    return crc & 0xFFFFFFFF


def parse_ascii_grid(rows: List[str], char_map: Dict[str, int], min_dim: int, max_dim: int) -> Tuple[int, int, bytes]:
    if not rows:
        raise ValueError("Grid cannot be empty")
    h = len(rows)
    w = len(rows[0])
    if not (min_dim <= w <= max_dim and min_dim <= h <= max_dim):
        raise ValueError(f"Grid {w}x{h} out of range {min_dim}..{max_dim}")
    out = bytearray()
    for r in rows:
        if len(r) != w:
            raise ValueError("Inconsistent grid row widths")
        for ch in r:
            if ch not in char_map:
                raise ValueError(f"Unknown grid char {ch!r}")
            out.append(char_map[ch])
    return w, h, bytes(out)


def assemble(
    lines: List[str],
    vars_map: Dict[str, int] | None = None,
    const_map: Dict[str, Tuple[int, int]] | None = None,
) -> Tuple[bytes, Dict[str, int]]:
    """Two-pass MochiVM assembler supporting labels, `PUSH <int>`, `@var` slots, and `$const` offsets/lengths."""
    vars_map = vars_map or {}
    const_map = const_map or {}

    def resolve_int(tok: str) -> int:
        if tok.startswith("@"):
            name = tok[1:]
            if name not in vars_map:
                raise ValueError(f"Unknown var @{name}")
            return vars_map[name]
        if tok.startswith("$off:"):
            name = tok[5:]
            if name not in const_map:
                raise ValueError(f"Unknown const {name}")
            return const_map[name][0]
        if tok.startswith("$len:"):
            name = tok[5:]
            if name not in const_map:
                raise ValueError(f"Unknown const {name}")
            return const_map[name][1]
        return int(tok, 0)

    parsed: List[Tuple[str, str | None]] = []
    labels: Dict[str, int] = {}
    pc = 0

    for raw in lines:
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        if line.endswith(":"):
            lbl = line[:-1].strip()
            if lbl in labels:
                raise ValueError(f"Duplicate label: {lbl}")
            labels[lbl] = pc
            continue
        parts = line.split()
        mnem = parts[0].upper()
        arg = parts[1] if len(parts) > 1 else None
        if len(parts) > 2:
            raise ValueError(f"Too many operands in {raw!r}")

        # Convenience pseudo-op: PUSH chooses smallest signed immediate encoding
        if mnem == "PUSH":
            if arg is None:
                raise ValueError(f"PUSH requires an immediate in {raw!r}")
            val = resolve_int(arg)
            if -128 <= val <= 127:
                mnem = "PUSH_I8"
            elif -32768 <= val <= 32767:
                mnem = "PUSH_I16"
            else:
                mnem = "PUSH_I32"
            arg = str(val)

        if mnem not in OPCODES:
            raise ValueError(f"Unknown mnemonic {mnem!r} in {raw!r}")
        _, fmt = OPCODES[mnem]
        if fmt == "none" and arg is not None:
            raise ValueError(f"Unexpected operand for {mnem} in {raw!r}")
        if fmt != "none" and arg is None:
            raise ValueError(f"Missing operand for {mnem} in {raw!r}")
        parsed.append((mnem, arg))
        pc += 1 + OPERAND_SIZES[fmt]

    code = bytearray()
    for mnem, arg in parsed:
        op_byte, fmt = OPCODES[mnem]
        code.append(op_byte)
        if fmt == "none":
            continue
        assert arg is not None
        if fmt == "i8":
            v = resolve_int(arg)
            code.extend(struct.pack("<b", v))
        elif fmt == "u8":
            v = resolve_int(arg)
            code.extend(struct.pack("<B", v))
        elif fmt == "i16":
            v = resolve_int(arg)
            code.extend(struct.pack("<h", v))
        elif fmt == "i32":
            v = resolve_int(arg)
            code.extend(struct.pack("<i", v))
        elif fmt == "sys":
            key = arg.upper()
            if key in SYSCALLS:
                code.append(SYSCALLS[key])
            else:
                code.append(int(arg, 0))
        elif fmt == "u16_label":
            if arg in labels:
                target = labels[arg]
            else:
                target = int(arg, 0)
            code.extend(struct.pack("<H", target))
    return bytes(code), labels


def pack_mgm_binary(
    *,
    label: str,
    flags: int,
    palette_rgb565: List[int],
    icon_w: int,
    icon_h: int,
    icon_pixels: bytes,
    sprites: List[Tuple[int, int, bytes]],
    const_pool: bytes,
    bytecode: bytes,
    entry_init: int,
    entry_tick: int,
) -> bytes:
    label_up = label.upper()
    if not LABEL_CHAR_RE.fullmatch(label_up) or not label_up.strip():
        raise ValueError(f"Invalid label {label!r} (1..5 [A-Z0-9 /-])")
    if flags & ~MGM_FLAG_USES_PET_SPRITE:
        raise ValueError(f"Invalid flags 0x{flags:02x}")
    if not (MGM_MIN_PALETTE <= len(palette_rgb565) <= MGM_MAX_PALETTE):
        raise ValueError("palette_size must be 2..32")
    if not (MGM_MIN_ICON_DIM <= icon_w <= MGM_MAX_ICON_DIM and MGM_MIN_ICON_DIM <= icon_h <= MGM_MAX_ICON_DIM):
        raise ValueError("icon dimensions must be 8..16")
    if len(icon_pixels) != icon_w * icon_h:
        raise ValueError("icon_pixels size mismatch")
    if len(sprites) > MGM_MAX_SPRITES:
        raise ValueError("Too many sprites (max 8)")
    if not (1 <= len(bytecode) <= MGM_MAX_CODE_BYTES):
        raise ValueError("code_size must be 1..3072")
    if len(const_pool) > MGM_MAX_CONST_BYTES:
        raise ValueError("const_size > 512")

    sprite_tbl = bytearray()
    sprite_data = bytearray()
    for sw, sh, spx in sprites:
        if not (1 <= sw <= MGM_MAX_SPRITE_DIM and 1 <= sh <= MGM_MAX_SPRITE_DIM):
            raise ValueError(f"Sprite dim {sw}x{sh} out of 1..24")
        if len(spx) != sw * sh:
            raise ValueError("Sprite pixel count mismatch")
        offset = len(sprite_data)
        sprite_tbl.extend(struct.pack("<BBH", sw, sh, offset))
        sprite_data.extend(spx)
    if len(sprite_data) > MGM_MAX_SPRITE_DATA_BYTES:
        raise ValueError("sprite_data_size > 3584")

    label_bytes = label_up.encode("ascii").ljust(6, b"\x00")
    pal_bytes = b"".join(struct.pack("<H", c & 0xFFFF) for c in palette_rgb565)

    header_no_crc = struct.pack(
        "<4sBBBBBBBBHHHH6sH",
        MGM_MAGIC,
        MGM_VERSION_1,
        MGM_VM_API_V1,
        flags,
        len(sprites),
        len(palette_rgb565),
        icon_w,
        icon_h,
        0,  # reserved
        entry_init,
        entry_tick,
        len(bytecode),
        len(const_pool),
        label_bytes,
        len(sprite_data),
    )
    assert len(header_no_crc) == 28

    payload = pal_bytes + icon_pixels + bytes(sprite_tbl) + bytes(sprite_data) + const_pool + bytecode
    draft = header_no_crc + struct.pack("<I", 0) + payload
    crc = compute_mgm_crc32(draft)
    blob = header_no_crc + struct.pack("<I", crc) + payload
    if len(blob) > MGM_MAX_BYTES:
        raise ValueError(f"Resulting .mgm ({len(blob)} B) exceeds {MGM_MAX_BYTES} B")
    return blob


def validate_mgm_bytes(data: bytes, game_id: str | None = None) -> dict:
    if game_id is not None:
        if not STRICT_ID_RE.fullmatch(game_id) or game_id in RESERVED_GAME_IDS:
            raise ValueError(f"Invalid or reserved game_id: {game_id!r}")
    if len(data) < MGM_HEADER_BYTES or len(data) > MGM_MAX_BYTES:
        raise ValueError(f"File length {len(data)} out of 32..8192")
    if data[:4] != MGM_MAGIC:
        raise ValueError("Bad magic (expected MGM1)")
    (
        _magic, ver, api_ver, flags, sprite_count, pal_size, icon_w, icon_h, reserved,
        entry_init, entry_tick, code_size, const_size, raw_label, sprite_data_size, stored_crc
    ) = struct.unpack("<4sBBBBBBBBHHHH6sHI", data[:32])

    if ver != MGM_VERSION_1:
        raise ValueError(f"Unsupported version {ver}")
    if api_ver != MGM_VM_API_V1:
        raise ValueError(f"Unsupported vm_api_version {api_ver}")
    if flags & ~MGM_FLAG_USES_PET_SPRITE:
        raise ValueError("Unknown flags set")
    if reserved != 0:
        raise ValueError("Reserved byte must be 0")
    if sprite_count > MGM_MAX_SPRITES:
        raise ValueError("sprite_count > 8")
    if not (MGM_MIN_PALETTE <= pal_size <= MGM_MAX_PALETTE):
        raise ValueError("palette_size must be 2..32")
    if not (MGM_MIN_ICON_DIM <= icon_w <= MGM_MAX_ICON_DIM and MGM_MIN_ICON_DIM <= icon_h <= MGM_MAX_ICON_DIM):
        raise ValueError("icon dimensions out of 8..16")
    if raw_label[5] != 0:
        raise ValueError("label byte 5 must be NUL")

    # Strict zero-padded tail check
    seen_nul = False
    chars = []
    for b in raw_label:
        if b == 0:
            seen_nul = True
            continue
        if seen_nul:
            raise ValueError("label must have zero-padded tail")
        ch = chr(b)
        if not LABEL_CHAR_RE.fullmatch(ch):
            raise ValueError(f"illegal label char {ch!r}")
        chars.append(ch)
    label = "".join(chars)
    if not label.strip():
        raise ValueError("label cannot be blank")

    if not (1 <= code_size <= MGM_MAX_CODE_BYTES):
        raise ValueError("code_size must be 1..3072")
    if const_size > MGM_MAX_CONST_BYTES:
        raise ValueError("const_size > 512")
    if sprite_data_size > MGM_MAX_SPRITE_DATA_BYTES:
        raise ValueError("sprite_data_size > 3584")

    expected = 32 + pal_size * 2 + icon_w * icon_h + sprite_count * 4 + sprite_data_size + const_size + code_size
    if len(data) != expected:
        raise ValueError(f"Exact length mismatch: expected {expected}, got {len(data)}")
    calc_crc = compute_mgm_crc32(data)
    if calc_crc != stored_crc:
        raise ValueError(f"CRC32 mismatch: expected 0x{calc_crc:08x}, stored 0x{stored_crc:08x}")

    off = 32 + pal_size * 2
    icon_bytes = data[off:off + icon_w * icon_h]
    off += icon_w * icon_h
    icon_limit = min(pal_size, 16)
    if any(b >= icon_limit for b in icon_bytes):
        raise ValueError("Icon pixel index exceeds min(palette_size, 16)")
    if not any(b != 0 for b in icon_bytes):
        raise ValueError("Icon is blank")

    ranges = []
    for _ in range(sprite_count):
        sw, sh, soff = struct.unpack("<BBH", data[off:off + 4])
        off += 4
        if not (1 <= sw <= MGM_MAX_SPRITE_DIM and 1 <= sh <= MGM_MAX_SPRITE_DIM):
            raise ValueError("Sprite dimension out of 1..24")
        send = soff + sw * sh
        if send > sprite_data_size:
            raise ValueError("Sprite range exceeds sprite_data_size")
        ranges.append((soff, send))
    ranges.sort()
    for i in range(1, len(ranges)):
        if ranges[i][0] < ranges[i - 1][1]:
            raise ValueError("Overlapping sprite pixel ranges")

    sprite_px = data[off:off + sprite_data_size]
    off += sprite_data_size
    if any(b >= pal_size for b in sprite_px):
        raise ValueError("Sprite pixel >= palette_size")

    off += const_size
    code = data[off:off + code_size]

    # Static bytecode verification
    boundary = bytearray(code_size)
    pc = 0
    while pc < code_size:
        boundary[pc] = 1
        op = code[pc]
        if op not in OP_BY_BYTE:
            raise ValueError(f"Unknown opcode 0x{op:02x} at pc={pc}")
        _name, fmt = OP_BY_BYTE[op]
        oplen = OPERAND_SIZES[fmt]
        if pc + 1 + oplen > code_size:
            raise ValueError(f"Truncated instruction at pc={pc}")
        if op == 0x50 and code[pc + 1] not in SYS_BY_BYTE:
            raise ValueError(f"Unknown syscall 0x{code[pc + 1]:02x} at pc={pc}")
        pc += 1 + oplen

    if entry_init >= code_size or not boundary[entry_init]:
        raise ValueError("entry_init not on valid instruction boundary")
    if entry_tick >= code_size or not boundary[entry_tick]:
        raise ValueError("entry_tick not on valid instruction boundary")

    pc = 0
    while pc < code_size:
        op = code[pc]
        _name, fmt = OP_BY_BYTE[op]
        oplen = OPERAND_SIZES[fmt]
        if fmt == "u16_label":
            target = struct.unpack("<H", code[pc + 1:pc + 3])[0]
            if target >= code_size or not boundary[target]:
                raise ValueError(f"Invalid branch/call target {target} at pc={pc}")
        pc += 1 + oplen

    return {
        "version": ver,
        "vm_api_version": api_ver,
        "flags": flags,
        "label": label,
        "sprite_count": sprite_count,
        "palette_size": pal_size,
        "icon_w": icon_w,
        "icon_h": icon_h,
        "entry_init": entry_init,
        "entry_tick": entry_tick,
        "code_size": code_size,
        "const_size": const_size,
        "sprite_data_size": sprite_data_size,
        "size": len(data),
    }


def compile_spec(spec: dict) -> bytes:
    palette = [rgb888_to_565(c) for c in spec["palette"]]
    palette[0] = 0
    char_map: Dict[str, int] = spec["char_map"]
    icon_w, icon_h, icon_pixels = parse_ascii_grid(spec["icon"], char_map, MGM_MIN_ICON_DIM, MGM_MAX_ICON_DIM)

    sprites: List[Tuple[int, int, bytes]] = []
    for sp in spec.get("sprites", []):
        sw, sh, spx = parse_ascii_grid(sp, char_map, 1, MGM_MAX_SPRITE_DIM)
        sprites.append((sw, sh, spx))

    const_pool = bytearray()
    const_map: Dict[str, Tuple[int, int]] = {}
    for k, text in spec.get("consts", {}).items():
        b = text.encode("ascii")
        const_map[k] = (len(const_pool), len(b))
        const_pool.extend(b)

    vars_map: Dict[str, int] = {k: int(v) for k, v in spec.get("vars", {}).items()}
    code, labels = assemble(spec["code"], vars_map=vars_map, const_map=const_map)

    init_lbl = spec.get("entry_init", "init")
    tick_lbl = spec.get("entry_tick", "tick")
    if init_lbl not in labels or tick_lbl not in labels:
        raise ValueError(f"Missing entry labels {init_lbl!r} or {tick_lbl!r}")

    flags = MGM_FLAG_USES_PET_SPRITE if spec.get("uses_pet_sprite", False) else 0
    blob = pack_mgm_binary(
        label=spec["label"],
        flags=flags,
        palette_rgb565=palette,
        icon_w=icon_w,
        icon_h=icon_h,
        icon_pixels=icon_pixels,
        sprites=sprites,
        const_pool=bytes(const_pool),
        bytecode=code,
        entry_init=labels[init_lbl],
        entry_tick=labels[tick_lbl],
    )
    validate_mgm_bytes(blob, spec.get("id"))
    return blob


def main(argv: List[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="MochiVM v1 .mgm compiler & validator")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_comp = sub.add_parser("compile", help="Compile a .mgm.json spec into a binary .mgm pack")
    p_comp.add_argument("input", type=pathlib.Path)
    p_comp.add_argument("-o", "--output", type=pathlib.Path, required=True)

    p_val = sub.add_parser("validate", help="Strictly validate an existing .mgm binary")
    p_val.add_argument("input", type=pathlib.Path)
    p_val.add_argument("--id", dest="game_id", default=None)

    args = parser.parse_args(argv)
    if args.cmd == "compile":
        spec = json.loads(args.input.read_text(encoding="utf-8"))
        blob = compile_spec(spec)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(blob)
        info = validate_mgm_bytes(blob, spec.get("id"))
        print(f"[PASS] compiled {args.output} ({info['size']} B, label={info['label']}, code={info['code_size']} B, sprites={info['sprite_count']})")
        return 0
    if args.cmd == "validate":
        blob = args.input.read_bytes()
        info = validate_mgm_bytes(blob, args.game_id)
        print(json.dumps(info))
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
