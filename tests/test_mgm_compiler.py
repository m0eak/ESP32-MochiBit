import json
import os
import pathlib
import re
import subprocess
import tempfile
import unittest

from tools import mgm_compiler


ROOT = pathlib.Path(__file__).resolve().parent.parent


class MgmCompilerAndParityTests(unittest.TestCase):
    def test_compile_and_validate_catch_demo(self):
        spec_path = ROOT / "examples" / "games" / "catch.mgm.json"
        spec = json.loads(spec_path.read_text(encoding="utf-8"))
        blob = mgm_compiler.compile_spec(spec)
        info = mgm_compiler.validate_mgm_bytes(blob, "catch")
        self.assertEqual(info["label"], "CATCH")
        self.assertEqual(info["sprite_count"], 3)
        self.assertLessEqual(info["size"], mgm_compiler.MGM_MAX_BYTES)
        # Ensure checked-in examples/games/catch.mgm matches compiled output byte-for-byte
        self.assertEqual(blob, (ROOT / "examples" / "games" / "catch.mgm").read_bytes())

    def test_static_validator_rejects_corrupt_and_malicious_packs(self):
        spec = json.loads((ROOT / "examples" / "games" / "catch.mgm.json").read_text(encoding="utf-8"))
        good = mgm_compiler.compile_spec(spec)

        # Bad magic
        with self.assertRaises(ValueError):
            mgm_compiler.validate_mgm_bytes(b"BAD1" + good[4:], "catch")
        # Bad CRC
        bad_crc = bytearray(good)
        bad_crc[28] ^= 0x55
        with self.assertRaises(ValueError):
            mgm_compiler.validate_mgm_bytes(bytes(bad_crc), "catch")
        # Trailing bytes
        with self.assertRaises(ValueError):
            mgm_compiler.validate_mgm_bytes(good + b"\x00", "catch")
        # Reserved built-in ID & trailing newline ID (fullmatch parity with C++ & JS)
        with self.assertRaises(ValueError):
            mgm_compiler.validate_mgm_bytes(good, "guess_lr")
        with self.assertRaises(ValueError):
            mgm_compiler.validate_mgm_bytes(good, "catch\n")
        # Invalid mid-instruction branch target
        bad_code = bytes([0x02, 0x01, 0x00, 0x40, 0x01, 0x00, 0x00])  # PUSH_I16 1; JMP 1; HALT
        bad_pack = mgm_compiler.pack_mgm_binary(
            label="BAD", flags=0, palette_rgb565=[0, 0xFFFF],
            icon_w=8, icon_h=8, icon_pixels=bytes([1] * 64),
            sprites=[], const_pool=b"", bytecode=bad_code, entry_init=0, entry_tick=0,
        )
        with self.assertRaises(ValueError):
            mgm_compiler.validate_mgm_bytes(bad_pack, "bad")

    def test_cross_runtime_cpp_vs_sim_web_js_golden_parity(self):
        """Runs the EXACT same .mgm + seed + 60-frame input script through BOTH C++ MochiVM
        (`build/tama_tests --vm-trace`) AND the production JS MochiVM extracted from
        `platform/sim_web/index.html`, asserting 100% bit-for-bit identical canvas CRC32 & outcomes!"""
        cpp_bin = pathlib.Path(os.environ.get("TAMA_TESTS_BIN", str(ROOT / "build" / "tama_tests")))
        if not cpp_bin.exists():
            self.fail(f"{cpp_bin} not found; build PC C++ tests first so C++/JS parity is never silently skipped")

        sim_html = (ROOT / "platform" / "sim_web" / "index.html").read_text(encoding="utf-8")
        vm_m = re.search(r"/\* MOCHI_VM_BEGIN \*/(.*?)/\* MOCHI_VM_END \*/", sim_html, re.S)
        self.assertIsNotNone(vm_m, "MOCHI_VM block missing in sim_web/index.html")
        glyph_m = re.search(r"(const GLYPHS = \{.*?\};.*?const BLANK_GLYPH = \[0,0,0,0,0\];)", sim_html, re.S)
        self.assertIsNotNone(glyph_m)
        canvas_m = re.search(r"(class DotCanvas \{.*?\n  \})\n\n  const THEME_NAMES", sim_html, re.S)
        self.assertIsNotNone(canvas_m)
        tspr_m = re.search(r"(const EMBEDDED_TSPR = \{.*?\n  \};.*?function parseTsprPack\(.*?\n  \})", sim_html, re.S)
        self.assertIsNotNone(tspr_m)

        # Build a second math/edge-case test .mgm exercising int32 wrap, NEG, ABS, SHL, SHR, DIV, MOD
        math_spec = {
            "id": "math_edge",
            "label": "MATH",
            "uses_pet_sprite": False,
            "palette": ["#000000", "#52E8F2", "#FF4C5B"],
            "char_map": {".": 0, "C": 1, "R": 2},
            "icon": ["CCCCCCCC"] * 8,
            "sprites": [],
            "consts": {"ok": "OK"},
            "vars": {"acc": 0},
            "code": [
                "init:",
                "  PUSH -1234567",
                "  STORE_I @acc",
                "  HALT",
                "tick:",
                "  LOAD_I @acc",
                "  PUSH 37",
                "  MUL",
                "  PUSH 13",
                "  SUB",
                "  DUP",
                "  PUSH 3",
                "  SHR",
                "  XOR",
                "  ABS",
                "  PUSH 100000",
                "  MOD",
                "  STORE_I @acc",
                "  ; Draw rect driven by computed acc",
                "  LOAD_I @acc",
                "  PUSH 60",
                "  MOD",
                "  PUSH 20",
                "  PUSH 12",
                "  PUSH 12",
                "  PUSH 17",
                "  SYS RECT",
                "  PUSH 4",
                "  PUSH 14",
                "  PUSH $off:ok",
                "  PUSH $len:ok",
                "  PUSH 6",
                "  SYS TEXT",
                "  PUSH 1",
                "  SYS SFX",
                "  SYS ELAPSED_MS",
                "  PUSH 500",
                "  GE",
                "  JZ keep_going",
                "  LOAD_I @acc",
                "  PUSH 100",
                "  MOD",
                "  PUSH 100",
                "  SYS FINISH",
                "keep_going:",
                "  HALT",
            ],
        }
        math_blob = mgm_compiler.compile_spec(math_spec)

        # Build a third edge-case .mgm testing:
        #   - Frame 0: non-ASCII 0xDF byte in TEXT (single-byte ASCII fold parity vs Unicode ß->SS),
        #     horizontally off-screen clipped sprite (0 billed px), exact 32 draw calls & exact 4096 pixels!
        #   - Frame 1: FINISH followed by runtime trap (div_by_zero) -> MUST settle as Faulted in both C++ & JS!
        edge_consts = b"A\xdfZ"  # 3 bytes: 'A', non-ASCII 0xDF (Latin-1 'ß'), 'Z'
        edge_code = []
        # init (pc=0): HALT
        edge_code += [0x00]
        # tick (pc=1): check var[0]
        tick_pc = len(edge_code)
        # LOAD_I 0; JNZ frame1_pc
        edge_code += [0x32, 0x00, 0x42, 0x00, 0x00]  # patch JNZ target later
        jnz_patch_off = len(edge_code) - 2
        # Frame 0: STORE_I 0 = 1
        edge_code += [0x01, 0x01, 0x33, 0x00]
        # Call 1: TEXT(4, 14, 0, 3, 6) -> y=14..20 (left uncovered so 0xDF ASCII fold affects canvas CRC!), 3*35 = 105 px
        edge_code += [0x01, 4, 0x01, 14, 0x01, 0, 0x01, 3, 0x01, 6, 0x50, 0x13]
        # Call 2: DRAW_SPRITE(0, -10, 20, 0) -> sprite is 2x2 at x=-10 -> 0 billed px, 0 drawn px
        edge_code += [0x01, 0, 0x01, 0xF6, 0x01, 20, 0x01, 0, 0x50, 0x14]
        # Call 3: RECT(0, 22, 80, 49, 5) -> y=22..70 (below TEXT!), 80*49 = 3920 px (total so far: 105 + 3920 = 4025 px)
        edge_code += [0x01, 0, 0x01, 22, 0x01, 80, 0x01, 49, 0x01, 5, 0x50, 0x12]
        # Call 4: RECT(0, 72, 43, 1, 6) -> 43*1 = 43 px (total: 4068 px)
        edge_code += [0x01, 0, 0x01, 72, 0x01, 43, 0x01, 1, 0x01, 6, 0x50, 0x12]
        # Calls 5..32 (28 PIXEL calls -> +28 px = EXACTLY 4096 px & EXACTLY 32 draw calls!)
        for k in range(28):
            edge_code += [0x01, k, 0x01, 75, 0x01, 3, 0x50, 0x11]
        # SFX(0) + HALT
        edge_code += [0x01, 0, 0x50, 0x20, 0x00]
        # Frame 1: FINISH(10, 10) then DIV by 0 -> trap MUST override FINISH!
        frame1_pc = len(edge_code)
        edge_code[jnz_patch_off] = frame1_pc & 0xFF
        edge_code[jnz_patch_off + 1] = (frame1_pc >> 8) & 0xFF
        edge_code += [0x01, 10, 0x01, 10, 0x50, 0x30, 0x01, 5, 0x01, 0, 0x13, 0x00]

        edge_blob = mgm_compiler.pack_mgm_binary(
            label="EDGE",
            flags=0,
            palette_rgb565=[0, 0xFFFF],
            icon_w=8,
            icon_h=8,
            icon_pixels=bytes([1] * 64),
            sprites=[(2, 2, bytes([1, 1, 1, 1]))],
            const_pool=edge_consts,
            bytecode=bytes(edge_code),
            entry_init=0,
            entry_tick=tick_pc,
        )

        node_harness = f"""
const fs = require("fs");
const LOGICAL_W = 80, LOGICAL_H = 80;
const PAL = {{ BG:0, UI_FG:1, UI_DIM:2, ACCENT_CYAN:3, ACCENT_PINK:4, ACCENT_GOLD:5, ACCENT_MINT:6, ACCENT_RED:7, FLOOR:8, POOP_BROWN:9, SPRITE_BASE:16, FOOD_PAL_BASE:64, GAME_PAL_BASE:128 }};
{tspr_m.group(1)}
{glyph_m.group(1)}
{canvas_m.group(1)}
{vm_m.group(1)}

function crc32U8(buf) {{
  let crc = 0xFFFFFFFF;
  for (let i = 0; i < buf.length; i++) {{
    crc ^= buf[i];
    for (let b = 0; b < 8; b++) crc = (crc >>> 1) ^ (0xEDB88320 & -(crc & 1));
  }}
  return (~crc) >>> 0;
}}

const mgmPath = process.argv[2];
const seed = Number(process.argv[3]) >>> 0;
const maxFrames = Number(process.argv[4] || "60");
const bytes = new Uint8Array(fs.readFileSync(mgmPath));
const v = validateMgmBytes("trace", bytes);
if (!v.ok) {{ console.error("JS validate failed:", v.reason); process.exit(3); }}
const mochi = parseTsprPack("mochi", "MOCHI", b64ToBytes(EMBEDDED_TSPR.mochi), true);
const canvas = new DotCanvas();
let frameSfx = [];
const host = {{ canvas, blitter: null, synth: {{ play(name) {{ frameSfx.push(name); }} }}, activePet: mochi, animMs: 0 }};
const vm = new MochiVmGame(v.pack, seed);
vm.init(host);

const stMap = {{ running: 0, finished: 1, aborted: 2, faulted: 3 }};
const outArr = [];
for (let frame = 0; frame < maxFrames; frame++) {{
  frameSfx = [];
  const input = {{
    dtMs: 50,
    elapsedMs: (frame + 1) * 50,
    left: (frame % 7 === 1),
    right: (frame % 7 === 3),
    ok: (frame % 11 === 5),
    touchDown: (frame % 9 === 4),
    touchX: (frame % 9 === 4) ? ((frame * 13) % 76 + 2) : 0,
    touchY: (frame % 9 === 4) ? 40 : 0,
  }};
  const out = vm.tick(input, host);
  canvas.clear(PAL.BG);
  vm.render(host);
  outArr.push({{
    f: frame,
    crc: crc32U8(canvas.px),
    st: stMap[out.status],
    sc: out.score || 0,
    ms: out.maxScore || 100,
    tr: out.faultReason || "",
    sfx: frameSfx
  }});
  if (out.status !== "running") break;
}}
process.stdout.write(JSON.stringify(outArr));
"""

        with tempfile.TemporaryDirectory() as td:
            js_path = pathlib.Path(td) / "parity.js"
            js_path.write_text(node_harness, encoding="utf-8")
            math_path = pathlib.Path(td) / "math_edge.mgm"
            math_path.write_bytes(math_blob)
            edge_path = pathlib.Path(td) / "edge_bounds.mgm"
            edge_path.write_bytes(edge_blob)

            for mgm_file, seed, max_frames, expect_final_st in [
                (ROOT / "examples" / "games" / "catch.mgm", "1234567", "420", 1),
                (math_path, "9876543", "60", 1),
                (edge_path, "424242", "10", 3),
            ]:
                cpp_out = subprocess.check_output([str(cpp_bin), "--vm-trace", str(mgm_file), seed, max_frames], text=True)
                js_out = subprocess.check_output(["node", str(js_path), str(mgm_file), seed, max_frames], text=True)
                cpp_frames = json.loads(cpp_out)
                js_frames = json.loads(js_out)
                self.assertEqual(len(cpp_frames), len(js_frames), f"Frame count mismatch for {mgm_file.name}")
                self.assertEqual(cpp_frames[-1]["st"], expect_final_st, f"Unexpected final status for {mgm_file.name}: {cpp_frames[-1]}")
                if mgm_file.name == "edge_bounds.mgm":
                    # Must run EXACTLY 2 frames: frame 0 Running at exact 32-draw/4096-px budget with 0xDF ASCII fold
                    # visible + Beep SFX, and frame 1 Faulted specifically on div_by_zero after FINISH!
                    self.assertEqual(len(cpp_frames), 2, f"edge_bounds must execute 2 frames, got: {cpp_frames}")
                    self.assertEqual(cpp_frames[0]["st"], 0, f"edge_bounds frame 0 must be Running: {cpp_frames[0]}")
                    self.assertEqual(cpp_frames[0]["tr"], "", f"edge_bounds frame 0 must not trap: {cpp_frames[0]}")
                    self.assertEqual(cpp_frames[0]["sfx"], ["Beep"], f"edge_bounds frame 0 SFX mismatch: {cpp_frames[0]}")
                    self.assertEqual(cpp_frames[1]["st"], 3, f"edge_bounds frame 1 must be Faulted: {cpp_frames[1]}")
                    self.assertEqual(cpp_frames[1]["tr"], "div_by_zero", f"edge_bounds frame 1 trap mismatch: {cpp_frames[1]}")
                for cf, jf in zip(cpp_frames, js_frames):
                    self.assertEqual(cf, jf, f"C++ vs JS divergence on {mgm_file.name} frame {cf['f']}: cpp={cf} js={jf}")


if __name__ == "__main__":
    unittest.main()
