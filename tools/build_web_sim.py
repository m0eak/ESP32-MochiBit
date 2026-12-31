#!/usr/bin/env python3
"""Generate bonus sample .tspr pet packs and build the self-contained HTML ESP32-S3 simulator."""

from __future__ import annotations

import base64
import struct
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def rgb888_to_rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def pack_tspr(frames: list[list[int]], width: int, height: int, palette: list[tuple[int, int, int]], fps: int = 4) -> bytes:
    out = bytearray()
    out += struct.pack("<4sHHBBBB", b"TSPR", width, height, len(frames), fps, len(palette), 0)
    for r, g, b in palette:
        out += struct.pack("<H", rgb888_to_rgb565(r, g, b))
    for fr in frames:
        assert len(fr) == width * height
        out += bytes(fr)
    return bytes(out)


def make_grid(w: int = 32, h: int = 32) -> list[list[int]]:
    return [[0] * w for _ in range(h)]


def draw_ellipse(g: list[list[int]], cx: float, cy: float, rx: float, ry: float, col: int) -> None:
    h, w = len(g), len(g[0])
    for y in range(h):
        for x in range(w):
            dx = (x - cx) / rx
            dy = (y - cy) / ry
            if dx * dx + dy * dy <= 1.0:
                g[y][x] = col


def draw_rect(g: list[list[int]], x0: int, y0: int, rw: int, rh: int, col: int) -> None:
    h, w = len(g), len(g[0])
    for y in range(max(0, y0), min(h, y0 + rh)):
        for x in range(max(0, x0), min(w, x0 + rw)):
            g[y][x] = col


def add_outline(g: list[list[int]], outline_col: int) -> list[list[int]]:
    h, w = len(g), len(g[0])
    out = [row[:] for row in g]
    for y in range(h):
        for x in range(w):
            if g[y][x] == 0:
                for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                    ny, nx = y + dy, x + dx
                    if 0 <= ny < h and 0 <= nx < w and g[ny][nx] != 0:
                        out[y][x] = outline_col
                        break
    return out


def flatten(g: list[list[int]]) -> list[int]:
    return [px for row in g for px in row]


def draw_z(g: list[list[int]], x: int, y: int, col: int) -> None:
    for dx in range(4):
        g[y][x + dx] = col
        g[y + 3][x + dx] = col
    g[y + 1][x + 2] = col
    g[y + 2][x + 1] = col


def draw_star(g: list[list[int]], x: int, y: int, col: int) -> None:
    g[y][x] = col
    for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
        if 0 <= y + dy < 32 and 0 <= x + dx < 32:
            g[y + dy][x + dx] = col


def build_poyo_slime_tspr() -> bytes:
    """32x32 4-frame mint-aqua star slime ('POYO')."""
    palette = [
        (0, 0, 0),        # 0 transparent
        (22, 34, 52),     # 1 deep navy outline & eyes
        (78, 226, 198),   # 2 mint body
        (160, 250, 232),  # 3 highlight
        (46, 174, 158),   # 4 shade
        (255, 134, 172),  # 5 pink blush
        (255, 222, 92),   # 6 gold star/crown
        (255, 248, 236),  # 7 white / food
    ]

    def base_body(squish: int = 0, shift_y: int = 0) -> list[list[int]]:
        g = make_grid()
        cy = 20 + shift_y
        rx = 10.5 + squish * 1.2
        ry = 8.2 - squish * 0.9
        draw_ellipse(g, 15.5, cy, rx, ry, 2)
        draw_rect(g, int(16 - rx + 1), cy + int(ry) - 3, int(rx * 2 - 1), 4, 2)
        # Bottom shading
        draw_ellipse(g, 15.5, cy + 4, rx - 1.0, max(2.2, ry - 4.2), 4)
        draw_ellipse(g, 15.5, cy - 1, rx - 1.5, max(3.5, ry - 2.0), 2)
        # Gloss highlight
        draw_rect(g, 10, cy - int(ry) + 3, 3, 2, 3)
        draw_rect(g, 9, cy - int(ry) + 5, 2, 2, 3)
        # Cute little sprout/antenna on top
        draw_rect(g, 15, cy - int(ry) - 3, 2, 3, 6)
        draw_rect(g, 14, cy - int(ry) - 4, 4, 2, 6)
        return add_outline(g, 1)

    # Frame 0: IDLE
    f0 = base_body(squish=0, shift_y=1)
    draw_rect(f0, 11, 19, 2, 3, 1)
    draw_rect(f0, 19, 19, 2, 3, 1)
    f0[19][11] = 7
    f0[19][19] = 7
    draw_rect(f0, 8, 22, 3, 2, 5)
    draw_rect(f0, 21, 22, 3, 2, 5)
    draw_rect(f0, 15, 22, 2, 1, 1)

    # Frame 1: HAPPY (bouncy + sparkles)
    f1 = base_body(squish=-1, shift_y=-2)
    # ^ ^ happy eyes
    for ex in (11, 19):
        f1[17][ex] = 1
        f1[16][ex + 1] = 1
        f1[17][ex + 2] = 1
    draw_rect(f1, 8, 19, 3, 2, 5)
    draw_rect(f1, 21, 19, 3, 2, 5)
    draw_rect(f1, 14, 19, 4, 2, 5)
    draw_star(f1, 5, 7, 6)
    draw_star(f1, 26, 9, 6)

    # Frame 2: EAT (big wide open mouth, food rendered programmatically by engine!)
    f2 = base_body(squish=1, shift_y=1)
    draw_rect(f2, 11, 18, 2, 2, 1)
    draw_rect(f2, 19, 18, 2, 2, 1)
    draw_rect(f2, 8, 21, 3, 2, 5)
    draw_rect(f2, 21, 21, 3, 2, 5)
    draw_rect(f2, 13, 20, 6, 5, 1)
    draw_rect(f2, 14, 22, 4, 2, 5)

    # Frame 3: SLEEP (flat puddle + Zzz)
    f3 = base_body(squish=2, shift_y=2)
    draw_rect(f3, 10, 22, 4, 1, 1)
    draw_rect(f3, 18, 22, 4, 1, 1)
    draw_rect(f3, 8, 24, 2, 1, 5)
    draw_rect(f3, 22, 24, 2, 1, 5)
    draw_z(f3, 23, 7, 6)
    draw_z(f3, 18, 12, 3)

    return pack_tspr([flatten(f0), flatten(f1), flatten(f2), flatten(f3)], 32, 32, palette)


def build_rex_dino_tspr() -> bytes:
    """32x32 4-frame pixel cyber-dino ('REX')."""
    palette = [
        (0, 0, 0),        # 0 transparent
        (24, 22, 38),     # 1 dark outline
        (255, 132, 86),   # 2 coral-orange dino skin
        (255, 192, 128),  # 3 warm highlight
        (255, 240, 196),  # 4 cream belly
        (92, 228, 245),   # 5 cyan back spikes
        (255, 96, 138),   # 6 cheek / tongue
        (255, 250, 244),  # 7 eye glint / meat bone
    ]

    def base_dino(y_off: int = 0) -> list[list[int]]:
        g = make_grid()
        # Head (big cute chibi dino head)
        draw_rect(g, 10, 6 + y_off, 14, 10, 2)
        draw_rect(g, 11, 5 + y_off, 11, 2, 2)
        draw_rect(g, 12, 6 + y_off, 8, 2, 3)
        # Cyan crest spikes
        draw_rect(g, 8, 8 + y_off, 2, 3, 5)
        draw_rect(g, 7, 13 + y_off, 2, 3, 5)
        draw_rect(g, 6, 18 + y_off, 2, 3, 5)
        # Torso & tail
        draw_rect(g, 9, 16 + y_off, 11, 10, 2)
        draw_rect(g, 5, 21 + y_off, 5, 4, 2)
        draw_rect(g, 4, 20 + y_off, 2, 3, 2)
        # Cream belly
        draw_rect(g, 14, 18 + y_off, 5, 7, 4)
        # Tiny arms
        draw_rect(g, 20, 18 + y_off, 3, 2, 2)
        # Feet
        draw_rect(g, 10, 26 + y_off, 4, 3, 2)
        draw_rect(g, 16, 26 + y_off, 4, 3, 2)
        return add_outline(g, 1)

    # Frame 0: IDLE
    f0 = base_dino(0)
    draw_rect(f0, 17, 9, 3, 3, 1)
    f0[9][18] = 7
    draw_rect(f0, 15, 13, 2, 1, 6)
    draw_rect(f0, 21, 13, 2, 1, 1)

    # Frame 1: HAPPY
    f1 = base_dino(-2)
    f1[8][17] = 1; f1[7][18] = 1; f1[8][19] = 1
    draw_rect(f1, 15, 11, 3, 1, 6)
    draw_rect(f1, 20, 11, 3, 2, 6)
    draw_star(f1, 5, 5, 5)
    draw_star(f1, 27, 7, 3)

    # Frame 2: EAT (wide open dino chomp mouth, food rendered programmatically!)
    f2 = base_dino(0)
    draw_rect(f2, 17, 9, 2, 2, 1)
    draw_rect(f2, 19, 11, 5, 5, 1)
    draw_rect(f2, 20, 13, 3, 2, 6)

    # Frame 3: SLEEP
    f3 = base_dino(1)
    draw_rect(f3, 16, 11, 4, 1, 1)
    draw_z(f3, 24, 3, 5)
    draw_z(f3, 20, 8, 3)

    return pack_tspr([flatten(f0), flatten(f1), flatten(f2), flatten(f3)], 32, 32, palette)


HTML_TEMPLATE = r"""<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="UTF-8" />
<meta name="viewport" content="width=device-width, initial-scale=1.0" />
<title>ESP32-MochiBit 固件模拟器</title>
<link rel="icon" href="data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 16 16'%3E%3Crect width='16' height='16' rx='4' fill='%2310141c'/%3E%3Crect x='4' y='5' width='8' height='7' fill='%23fef7ed'/%3E%3Crect x='4' y='3' width='2' height='2' fill='%236cebb2'/%3E%3Crect x='10' y='3' width='2' height='2' fill='%236cebb2'/%3E%3Crect x='6' y='8' width='1' height='2' fill='%231f1d2f'/%3E%3Crect x='9' y='8' width='1' height='2' fill='%231f1d2f'/%3E%3C/svg%3E" />
<style>
  :root {
    --bg: #0c0f14;
    --panel: #141922;
    --panel-2: #1a212d;
    --border: #252e3f;
    --border-hi: #36445d;
    --text: #e8eef7;
    --muted: #8a97ad;
    --cyan: #52e8f2;
    --mint: #6cebb2;
    --gold: #ffd65c;
    --pink: #ff82a8;
    --red: #ff5666;
    --mono: "JetBrains Mono", "Fira Code", ui-monospace, SFMono-Regular, Menlo, monospace;
    --sans: "Inter", -apple-system, BlinkMacSystemFont, "Segoe UI", "PingFang SC", "Microsoft YaHei", sans-serif;
  }

  * { box-sizing: border-box; }
  html, body {
    margin: 0;
    padding: 0;
    background: var(--bg);
    color: var(--text);
    font-family: var(--sans);
    min-height: 100vh;
    -webkit-font-smoothing: antialiased;
  }

  .topbar {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 16px;
    padding: 14px 24px;
    border-bottom: 1px solid var(--border);
    background: #10141c;
    flex-wrap: wrap;
  }
  .brand {
    display: flex;
    align-items: center;
    gap: 12px;
  }
  .brand-dot {
    width: 10px;
    height: 10px;
    border-radius: 2px;
    background: var(--mint);
    box-shadow: 0 0 10px rgba(108, 235, 178, 0.55);
  }
  .brand h1 {
    margin: 0;
    font-size: 15px;
    font-weight: 600;
    letter-spacing: 0.01em;
  }
  .brand-sub {
    font-family: var(--mono);
    font-size: 12px;
    color: var(--muted);
  }
  .topbar-badges {
    display: flex;
    gap: 8px;
    flex-wrap: wrap;
    font-family: var(--mono);
    font-size: 11px;
  }
  .pill {
    padding: 4px 9px;
    border: 1px solid var(--border);
    border-radius: 6px;
    background: var(--panel);
    color: var(--muted);
  }
  .pill strong { color: var(--text); font-weight: 600; }
  .pill.live { border-color: rgba(108, 235, 178, 0.35); color: var(--mint); }

  .layout {
    max-width: 1280px;
    margin: 0 auto;
    padding: 24px;
    display: grid;
    grid-template-columns: minmax(520px, 560px) minmax(360px, 1fr);
    gap: 24px;
    align-items: start;
  }
  @media (max-width: 980px) {
    .layout {
      grid-template-columns: 1fr;
      padding: 16px;
    }
  }

  /* Hardware Device Stage */
  .device-stage {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 14px;
  }

  .device-wrap {
    position: relative;
    display: flex;
    align-items: center;
  }
  .device-wrap.shaking {
    animation: deviceShake 0.36s ease-in-out;
  }
  @keyframes deviceShake {
    0%, 100% { transform: translate(0, 0) rotate(0deg); }
    20% { transform: translate(-8px, -2px) rotate(-1.8deg); }
    40% { transform: translate(8px, 2px) rotate(1.8deg); }
    60% { transform: translate(-6px, 1px) rotate(-1.2deg); }
    80% { transform: translate(6px, -1px) rotate(1.2deg); }
  }

  .chassis {
    background: linear-gradient(160deg, #252b36 0%, #161a22 58%, #10131a 100%);
    padding: 22px 22px 18px;
    border-radius: 44px;
    border: 1px solid #343e4f;
    box-shadow:
      0 26px 60px rgba(0, 0, 0, 0.65),
      inset 0 1px 0 rgba(255, 255, 255, 0.08),
      inset 0 -2px 6px rgba(0, 0, 0, 0.6);
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 10px;
  }

  .bezel-glass {
    position: relative;
    width: 480px;
    height: 480px;
    border-radius: 30px;
    overflow: hidden;
    background: #000;
    border: 2px solid #090b0f;
    box-shadow:
      0 0 0 1px rgba(255, 255, 255, 0.06),
      inset 0 0 0 1px rgba(255, 255, 255, 0.04);
    cursor: pointer;
    user-select: none;
    touch-action: manipulation;
  }
  @media (max-width: 560px) {
    .bezel-glass {
      width: min(86vw, 420px);
      height: min(86vw, 420px);
    }
  }

  #amoled {
    width: 100%;
    height: 100%;
    display: block;
    image-rendering: pixelated;
    image-rendering: crisp-edges;
  }

  .screen-sleep-overlay {
    position: absolute;
    inset: 0;
    background: rgba(0, 0, 0, 0.96);
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 8px;
    opacity: 0;
    pointer-events: none;
    transition: opacity 0.2s ease;
    font-family: var(--mono);
    color: #5b677d;
    font-size: 12px;
  }
  .screen-sleep-overlay.on {
    opacity: 1;
  }

  .touch-ripple {
    position: absolute;
    width: 24px;
    height: 24px;
    border-radius: 50%;
    border: 2px solid rgba(82, 232, 242, 0.85);
    transform: translate(-50%, -50%) scale(0.4);
    opacity: 0;
    pointer-events: none;
  }
  .touch-ripple.pop {
    animation: ripplePop 0.32s ease-out;
  }
  @keyframes ripplePop {
    0% { opacity: 0.9; transform: translate(-50%, -50%) scale(0.4); }
    100% { opacity: 0; transform: translate(-50%, -50%) scale(1.7); }
  }

  .silkscreen {
    width: 100%;
    display: flex;
    justify-content: space-between;
    align-items: center;
    padding: 0 14px;
    font-family: var(--mono);
    font-size: 10px;
    letter-spacing: 0.08em;
    color: #6b768c;
  }

  /* Physical Side Buttons (GPIO18 USER, GPIO0 BOOT, PWR) */
  .side-buttons {
    display: flex;
    flex-direction: column;
    gap: 14px;
    margin-left: -2px;
    z-index: 2;
  }
  .hw-btn {
    writing-mode: vertical-rl;
    text-orientation: mixed;
    padding: 16px 8px;
    min-height: 64px;
    border-radius: 0 8px 8px 0;
    border: 1px solid #3a455a;
    border-left: none;
    background: linear-gradient(180deg, #2b3342, #1b212c);
    color: #c5d1e5;
    font-family: var(--mono);
    font-size: 11px;
    font-weight: 600;
    letter-spacing: 0.14em;
    line-height: 1;
    cursor: pointer;
    box-shadow: 2px 3px 8px rgba(0, 0, 0, 0.45);
    transition: transform 0.08s ease, background 0.12s ease, color 0.12s ease;
  }
  .hw-btn:hover { background: #313b4d; color: #fff; }
  .hw-btn:active { transform: translateX(-2px); }
  .hw-btn.pwr { border-color: rgba(255, 86, 102, 0.45); color: #ff9ca6; }

  .slot-legend {
    width: 100%;
    max-width: 524px;
    display: grid;
    grid-template-columns: repeat(5, 1fr);
    gap: 6px;
    font-size: 11px;
    color: var(--muted);
    text-align: center;
  }
  .slot-chip {
    background: var(--panel);
    border: 1px solid var(--border);
    border-radius: 7px;
    padding: 6px 4px;
    cursor: pointer;
    transition: border-color 0.12s ease, color 0.12s ease;
  }
  .slot-chip:hover {
    border-color: var(--border-hi);
    color: var(--text);
  }
  .slot-chip span {
    display: block;
    font-family: var(--mono);
    font-size: 10px;
    color: var(--cyan);
    margin-bottom: 2px;
  }

  .status-strip {
    width: 100%;
    max-width: 524px;
    display: flex;
    justify-content: space-between;
    flex-wrap: wrap;
    gap: 8px;
    padding: 8px 12px;
    border: 1px solid var(--border);
    border-radius: 8px;
    background: var(--panel);
    font-family: var(--mono);
    font-size: 11px;
    color: var(--muted);
  }
  .status-strip strong { color: var(--text); }

  /* Right Inspector Panel */
  .inspector {
    display: flex;
    flex-direction: column;
    gap: 16px;
  }
  .card {
    background: var(--panel);
    border: 1px solid var(--border);
    border-radius: 12px;
    padding: 16px;
  }
  .card-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 8px;
    margin-bottom: 12px;
  }
  .card-title {
    margin: 0;
    font-size: 13px;
    font-weight: 600;
    color: var(--text);
  }
  .card-tag {
    font-family: var(--mono);
    font-size: 11px;
    color: var(--muted);
  }

  .btn-grid {
    display: grid;
    grid-template-columns: repeat(2, minmax(0, 1fr));
    gap: 8px;
  }
  .btn-grid.three {
    grid-template-columns: repeat(3, minmax(0, 1fr));
  }
  .btn {
    appearance: none;
    border: 1px solid var(--border);
    background: var(--panel-2);
    color: var(--text);
    padding: 8px 10px;
    border-radius: 8px;
    font-size: 12px;
    font-family: var(--sans);
    cursor: pointer;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: 6px;
    transition: border-color 0.12s ease, background 0.12s ease, transform 0.06s ease;
  }
  .btn:hover { border-color: var(--border-hi); background: #212a3a; }
  .btn:active { transform: translateY(1px); }
  .btn.primary {
    border-color: rgba(82, 232, 242, 0.45);
    background: rgba(82, 232, 242, 0.12);
    color: var(--cyan);
  }
  .btn.primary:hover { background: rgba(82, 232, 242, 0.2); }
  .btn.mint {
    border-color: rgba(108, 235, 178, 0.45);
    background: rgba(108, 235, 178, 0.11);
    color: var(--mint);
  }
  .btn.mint:hover { background: rgba(108, 235, 178, 0.2); }
  .btn.warn {
    border-color: rgba(255, 214, 92, 0.4);
    background: rgba(255, 214, 92, 0.08);
    color: var(--gold);
  }
  .btn.danger {
    border-color: rgba(255, 86, 102, 0.4);
    background: rgba(255, 86, 102, 0.08);
    color: #ff909b;
  }
  .btn:disabled {
    opacity: 0.45;
    cursor: not-allowed;
  }

  .sub-label {
    font-size: 11px;
    color: var(--muted);
    margin: 12px 0 6px;
    display: flex;
    justify-content: space-between;
  }

  /* Pet Roster & Hot Update */
  .pet-list {
    display: flex;
    flex-direction: column;
    gap: 8px;
    margin-bottom: 12px;
  }
  .pet-row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 10px;
    padding: 8px 10px;
    border: 1px solid var(--border);
    border-radius: 8px;
    background: #10151e;
  }
  .pet-row.active {
    border-color: rgba(82, 232, 242, 0.55);
    background: rgba(82, 232, 242, 0.06);
  }
  .pet-meta {
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  .pet-name {
    font-family: var(--mono);
    font-size: 12px;
    font-weight: 600;
    color: var(--text);
  }
  .pet-desc {
    font-family: var(--mono);
    font-size: 10px;
    color: var(--muted);
  }
  .pet-actions {
    display: flex;
    gap: 6px;
  }
  .mini-btn {
    padding: 4px 8px;
    font-size: 11px;
    border-radius: 6px;
    border: 1px solid var(--border);
    background: var(--panel-2);
    color: var(--text);
    cursor: pointer;
  }
  .mini-btn:hover { border-color: var(--border-hi); }
  .mini-btn.active-tag {
    border-color: rgba(108, 235, 178, 0.45);
    color: var(--mint);
    background: rgba(108, 235, 178, 0.1);
    cursor: default;
  }

  .dropzone {
    margin-top: 10px;
    border: 1px dashed var(--border-hi);
    border-radius: 8px;
    padding: 12px;
    text-align: center;
    font-size: 12px;
    color: var(--muted);
    background: #10141c;
    cursor: pointer;
    transition: border-color 0.15s ease, background 0.15s ease;
  }
  .dropzone.dragover {
    border-color: var(--cyan);
    background: rgba(82, 232, 242, 0.08);
    color: var(--text);
  }
  .dropzone code {
    font-family: var(--mono);
    color: var(--cyan);
    font-size: 11px;
  }

  .transfer-bar-wrap {
    margin-top: 8px;
    display: none;
    flex-direction: column;
    gap: 4px;
    font-family: var(--mono);
    font-size: 11px;
    color: var(--mint);
  }
  .transfer-bar-wrap.show { display: flex; }
  .bar-track {
    height: 6px;
    border-radius: 4px;
    background: #0b0e14;
    border: 1px solid var(--border);
    overflow: hidden;
  }
  .bar-fill {
    height: 100%;
    width: 0%;
    background: var(--mint);
    transition: width 0.12s linear;
  }

  /* 16MB Flash Partition Bar */
  .flash-bar {
    height: 16px;
    display: flex;
    border-radius: 6px;
    overflow: hidden;
    border: 1px solid var(--border);
    background: #0a0d12;
    margin-bottom: 10px;
  }
  .part-nvs   { width: 2%; background: #ffd65c; }
  .part-ota0  { width: 19%; background: #52e8f2; }
  .part-ota1  { width: 19%; background: #317a9c; }
  .part-pets  { width: 60%; background: #1c2a27; position: relative; }
  .part-pets-used {
    position: absolute;
    left: 0; top: 0; bottom: 0;
    min-width: 2px;
    background: #6cebb2;
    transition: width 0.25s ease;
  }

  .flash-legend {
    display: grid;
    grid-template-columns: repeat(2, minmax(0, 1fr));
    gap: 6px 10px;
    font-family: var(--mono);
    font-size: 11px;
    color: var(--muted);
  }
  .dot-swatch {
    display: inline-block;
    width: 8px;
    height: 8px;
    border-radius: 2px;
    margin-right: 6px;
  }

  .nvs-box {
    margin-top: 12px;
    padding: 10px;
    border-radius: 8px;
    background: #0f131b;
    border: 1px solid var(--border);
    font-family: var(--mono);
    font-size: 11px;
    line-height: 1.6;
    color: var(--muted);
  }
  .nvs-box strong { color: var(--text); }

  .log-toast {
    margin-top: 8px;
    font-family: var(--mono);
    font-size: 11px;
    color: var(--cyan);
    min-height: 16px;
  }

  .mode-switch {
    display: grid;
    grid-template-columns: 1fr 1fr;
    gap: 6px;
    padding: 4px;
    background: #0e121a;
    border: 1px solid var(--border);
    border-radius: 9px;
    margin-bottom: 10px;
  }
  .mode-btn {
    border: 1px solid transparent;
    background: transparent;
    color: var(--muted);
    padding: 7px 8px;
    border-radius: 6px;
    font-size: 12px;
    cursor: pointer;
    font-family: var(--sans);
    transition: all 0.14s ease;
  }
  .mode-btn.active-cozy {
    background: rgba(108, 235, 178, 0.14);
    border-color: rgba(108, 235, 178, 0.45);
    color: var(--mint);
    font-weight: 600;
  }
  .mode-btn.active-hard {
    background: rgba(255, 86, 102, 0.14);
    border-color: rgba(255, 86, 102, 0.45);
    color: #ff909b;
    font-weight: 600;
  }
  .album-list {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
    margin-top: 8px;
  }
  .album-chip {
    padding: 4px 8px;
    border-radius: 6px;
    border: 1px solid var(--border);
    background: #10151e;
    font-family: var(--mono);
    font-size: 10px;
    color: var(--muted);
  }
  .album-chip strong { color: var(--gold); }

  .evo-stepper {
    display: grid;
    grid-template-columns: repeat(4, 1fr);
    gap: 6px;
    margin-bottom: 10px;
  }
  .evo-step {
    padding: 6px 6px;
    border-radius: 7px;
    border: 1px solid var(--border);
    background: #0f131b;
    text-align: center;
    font-family: var(--mono);
    font-size: 10px;
    color: var(--muted);
  }
  .evo-step strong { display: block; font-size: 11px; color: var(--muted); margin-bottom: 1px; }
  .evo-step.done { border-color: rgba(108, 235, 178, 0.3); color: #7fa89a; }
  .evo-step.done strong { color: var(--mint); }
  .evo-step.now { border-color: rgba(82, 232, 242, 0.65); background: rgba(82, 232, 242, 0.1); color: var(--cyan); }
  .evo-step.now strong { color: #fff; }

  .slider-row {
    display: flex;
    align-items: center;
    gap: 10px;
    font-family: var(--mono);
    font-size: 11px;
    color: var(--muted);
    margin-top: 8px;
  }
  .slider-row input[type="range"] { flex: 1; accent-color: var(--mint); }

  /* Pure hardware embed mode (?embed=1) — Waveshare 2.16" white cube + top 3 keys */
  .embed-shake-btn { display: none; }
  html.embed, html.embed body {
    margin: 0;
    padding: 0;
    min-height: 100%;
    height: 100%;
    width: 100%;
    background: transparent;
    overflow: hidden;
  }
  html.embed.embed-standalone, html.embed.embed-standalone body {
    background: #0a0d12;
  }
  html.embed .topbar,
  html.embed .inspector,
  html.embed .slot-legend,
  html.embed .status-strip,
  html.embed .silkscreen {
    display: none !important;
  }
  html.embed .layout {
    max-width: none;
    width: 100%;
    height: 100vh;
    padding: 0;
    margin: 0;
    display: flex;
    align-items: center;
    justify-content: center;
  }
  html.embed .device-stage {
    width: 100%;
    height: 100%;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 18px;
    padding: 28px 16px 18px;
  }
  html.embed .device-wrap {
    position: relative;
    display: block;
    width: min(82vw, 72vh, 390px);
    aspect-ratio: 1 / 1;
    flex: 0 0 auto;
  }
  html.embed .chassis {
    position: relative;
    width: 100%;
    height: 100%;
    padding: 8.5%;
    gap: 0;
    border-radius: 12.2%;
    background: linear-gradient(155deg, #ffffff 0%, #f5f7fa 52%, #e6ebf2 100%);
    border: 1.5px solid #cfd6e0;
    box-shadow:
      0 24px 56px rgba(0, 0, 0, 0.55),
      0 0 64px -12px rgba(108, 235, 178, 0.16),
      inset 0 2px 2px rgba(255, 255, 255, 0.95),
      inset 0 -4px 8px rgba(140, 152, 168, 0.25);
    display: block;
  }
  html.embed .chassis::before {
    content: "";
    position: absolute;
    inset: 4.5%;
    border-radius: 9%;
    background: #0d1015;
    box-shadow:
      inset 0 1px 2px rgba(255, 255, 255, 0.14),
      0 1px 2px rgba(20, 24, 31, 0.2);
    pointer-events: none;
    z-index: 0;
  }
  html.embed .chassis::after {
    content: "";
    position: absolute;
    right: -3.5px;
    top: 42%;
    width: 3px;
    height: 13%;
    border-radius: 0 2px 2px 0;
    background: #c5cedb;
    pointer-events: none;
  }
  html.embed .bezel-glass {
    position: relative;
    z-index: 1;
    width: 100%;
    height: 100%;
    border-radius: 8%;
    border: 0;
    box-shadow: none;
    background: #000;
  }
  html.embed .screen-sleep-overlay {
    background: #000;
    font-size: 11px;
    text-align: center;
    padding: 12px;
  }
  html.embed .side-buttons {
    position: absolute;
    top: 0;
    left: 0;
    right: 0;
    height: 0;
    margin: 0;
    display: block;
    pointer-events: none;
    z-index: 5;
  }
  html.embed .hw-btn {
    position: absolute;
    top: -11px;
    transform: translateX(-50%);
    width: 14.2%;
    min-width: 38px;
    height: 12px;
    min-height: 0;
    padding: 0;
    writing-mode: horizontal-tb;
    font-size: 0;
    line-height: 0;
    color: transparent;
    letter-spacing: 0;
    border-radius: 6px 6px 2px 2px;
    background: linear-gradient(180deg, #ffffff 0%, #edf1f6 70%, #d4dce6 100%);
    border: 1.5px solid #bfc8d6;
    border-bottom: 0;
    box-shadow: 0 -2px 6px rgba(0, 0, 0, 0.28);
    pointer-events: auto;
    transition: transform 110ms ease, border-color 140ms ease, background 140ms ease, box-shadow 140ms ease;
  }
  html.embed .hw-btn:hover {
    border-color: #6cebb2;
    box-shadow: 0 -2px 10px rgba(108, 235, 178, 0.35);
    transform: translateX(-50%) translateY(1px);
  }
  html.embed .hw-btn:active {
    background: linear-gradient(180deg, #e6edf5 0%, #cfd8e4 100%);
    transform: translateX(-50%) translateY(3px);
  }
  html.embed .hw-btn:focus-visible {
    outline: 2px solid #6cebb2;
    outline-offset: 2px;
  }
  html.embed #btnBoot { left: 27%; }
  html.embed #btnPwr  { left: 50%; }
  html.embed #btnUser { left: 73%; }
  html.embed .embed-shake-btn {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    gap: 6px;
    height: 36px;
    padding: 0 18px;
    border-radius: 999px;
    border: 1px solid rgba(232, 238, 247, 0.16);
    background: rgba(20, 26, 36, 0.88);
    color: #c8d3e3;
    font-family: var(--sans);
    font-size: 13px;
    font-weight: 500;
    letter-spacing: 0.01em;
    cursor: pointer;
    transition: border-color 140ms ease, color 140ms ease, background 140ms ease, transform 100ms ease;
  }
  html.embed .embed-shake-btn:hover {
    border-color: rgba(108, 235, 178, 0.5);
    color: #6cebb2;
    background: rgba(26, 34, 46, 0.96);
  }
  html.embed .embed-shake-btn:active {
    transform: translateY(1px);
  }
  html.embed .embed-shake-btn:focus-visible {
    outline: 2px solid #6cebb2;
    outline-offset: 2px;
  }
</style>
<script>
if (new URLSearchParams(location.search).get("embed") === "1") {
  document.documentElement.classList.add("embed");
  if (window.self === window.top) document.documentElement.classList.add("embed-standalone");
}
</script>
</head>
<body>

<header class="topbar">
  <div class="brand">
    <div class="brand-dot"></div>
    <div>
      <h1>ESP32-MochiBit · 固件预演模拟器</h1>
      <div class="brand-sub">Waveshare ESP32-S3-Touch-AMOLED-2.16 (SKU 33969) · 80×80 → 480×480 点阵内核 1:1 复刻</div>
    </div>
  </div>
  <div class="topbar-badges">
    <span class="pill live">● 20 FPS 实时渲染</span>
    <span class="pill">驱动 <strong>CO5300 + CST9220</strong></span>
    <span class="pill">架构 <strong>方案 3 · 双OTA + LittleFS热更新</strong></span>
  </div>
</header>

<main class="layout">
  <!-- LEFT: Hardware Device Bezel -->
  <section class="device-stage">
    <div class="device-wrap" id="deviceWrap">
      <div class="chassis">
        <div class="bezel-glass" id="screenGlass" title="直接点击屏幕交互（模拟 CST9220 电容触控）">
          <canvas id="amoled" width="480" height="480"></canvas>
          <div class="screen-sleep-overlay" id="sleepOverlay">
            <div>AMOLED PANEL OFF</div>
            <div>45s 息屏保护省电中 · 点击屏幕或侧键唤醒</div>
          </div>
          <div class="touch-ripple" id="touchRipple"></div>
        </div>
        <div class="silkscreen">
          <span>WAVESHARE 2.16" AMOLED</span>
          <span id="themeBadge">AMOLED GLOW</span>
          <span>480×480 · 6px DOT</span>
        </div>
      </div>

      <div class="side-buttons">
        <button class="hw-btn" id="btnUser" title="GPIO18 USER 键：切换三套点阵主题 (快捷键 T)">USER</button>
        <button class="hw-btn" id="btnBoot" title="GPIO0 BOOT 键：切换状态页 / 选宠物 (快捷键 S)">BOOT</button>
        <button class="hw-btn pwr" id="btnPwr" title="PWR 键：手动息屏/亮屏 (快捷键 P)">PWR</button>
      </div>
    </div>

    <!-- Bottom 5 touch slot quick guide (also clickable) -->
    <div class="slot-legend">
      <div class="slot-chip" data-slot="0"><span>SLOT 1</span>食物菜单 (2×2)</div>
      <div class="slot-chip" data-slot="1"><span>SLOT 2</span>清洁 / 治疗</div>
      <div class="slot-chip" data-slot="2"><span>SLOT 3</span>小游戏 (2×2)</div>
      <div class="slot-chip" data-slot="3"><span>SLOT 4</span>睡眠关灯</div>
      <div class="slot-chip" data-slot="4"><span>SLOT 5</span>切换主题</div>
    </div>

    <div class="status-strip">
      <span>世代 <strong id="stGen">G1</strong></span>
      <span>阶段 <strong id="stStage">EGG</strong></span>
      <span>模式 <strong id="stMode">COZY</strong></span>
      <span>饥饿 <strong id="stHunger">80</strong></span>
      <span>心情 <strong id="stHappy">80</strong></span>
      <span>健康 <strong id="stHealth">100</strong></span>
      <span>坐标 <strong id="stCoord">--,--</strong></span>
    </div>

    <button class="embed-shake-btn" id="btnEmbedShake" type="button" title="模拟 QMI8658 摇晃（孵蛋 / 互动，快捷键 Space）">摇晃（孵蛋 / 互动）</button>
  </section>

  <!-- RIGHT: Hardware Rig + Option 3 Hot-Update + Flash/NVS Inspector -->
  <section class="inspector">
    <!-- Card 1: Option 3 Pet Pack Hot Update -->
    <div class="card">
      <div class="card-head">
        <h2 class="card-title">方案 3 · 热点传宠（SoftAP / 免刷机热更新）</h2>
        <button class="mini-btn" id="btnToggleAp" style="border-color:rgba(82,232,242,0.45);color:var(--cyan)">开启热点 MOCHI-AP</button>
      </div>

      <div class="pet-list" id="petList"></div>

      <div class="btn-grid">
        <button class="btn mint" id="btnBeamPoyo">无线下发 SHIBA 柴犬 (12帧)</button>
        <button class="btn primary" id="btnBeamRex">无线下发 BUNNY 草莓兔 (12帧)</button>
      </div>

      <div class="dropzone" id="dropzone">
        拖入本地 <code>.tspr</code> 或任意 <code>.png / .jpg</code> 宠物图片（或点击选择文件）<br />
        <span style="font-size:11px;color:#6c7991">选图片时浏览器自动去底、量化 8 色并打包成 32×32 .tspr 热传进手表</span>
        <input type="file" id="fileInput" accept=".tspr,image/png,image/jpeg,image/webp" style="display:none" />
      </div>
      <div class="sub-label" style="margin-top:8px;margin-bottom:0">
        <span>手表端入口：点顶部时钟 → <code>SET&gt;</code> → <code>AP&gt;</code></span>
        <span id="petCountTag">1 只宠物</span>
      </div>

      <div class="transfer-bar-wrap" id="transferWrap">
        <span id="transferText">正在通过局域网 HTTP 写入 /pets/...</span>
        <div class="bar-track"><div class="bar-fill" id="transferFill"></div></div>
      </div>
      <div class="log-toast" id="logToast">提示：点击屏幕中央 5 次或按「摇一摇」即可孵出 Mochi！</div>
    </div>

    <!-- Card 1b: Community Pet Store (GitHub Topic: esp32-mochibit-pet) -->
    <div class="card">
      <div class="card-head">
        <h2 class="card-title">社区宠物商店 · Topic <code>esp32-mochibit-pet</code></h2>
        <button class="mini-btn" id="btnSimStoreScan" style="border-color:rgba(108,235,178,0.45);color:var(--mint)">扫描 GitHub 社区</button>
      </div>
      <div class="sub-label" style="margin-bottom:8px">
        <span>输入任意公开宠物仓库直装，或扫描带 <code>esp32-mochibit-pet</code> 标签的仓库</span>
      </div>
      <div style="display:flex;gap:8px;margin-bottom:8px">
        <input id="simRepoInput" type="text" placeholder="owner/ESP32-MochiBit-Pet-xxx" style="flex:1;padding:7px 10px;border-radius:8px;border:1px solid var(--border);background:#0f141c;color:var(--text);font-family:var(--mono);font-size:12px" />
        <button class="btn primary" id="btnSimRepoPull" style="padding:7px 12px;white-space:nowrap">拉取试玩</button>
      </div>
      <div id="simStoreList" style="font-size:12px;color:var(--muted)">点击「扫描 GitHub 社区」实时拉取社区宠物，或输入 <code>owner/repo</code> 立即校验并装入模拟器。</div>
    </div>

    <!-- Card 2: Hardware Sensors, Mode Toggle & Time Warp -->
    <div class="card">
      <div class="card-head">
        <h2 class="card-title">养成模式、板载外设与时间快进</h2>
        <span class="card-tag" id="ageLabel">0.0h · 分支:--</span>
      </div>

      <div class="mode-switch">
        <button class="mode-btn active-cozy" id="btnModeCozy">模式 A · 温馨毕业 (默认)</button>
        <button class="mode-btn" id="btnModeHard">模式 B · 硬核生死轮回</button>
      </div>

      <div class="evo-stepper" id="evoStepper">
        <div class="evo-step now" data-st="0"><strong>0·EGG</strong>5m / 摇5次</div>
        <div class="evo-step" data-st="1"><strong>1·BABY</strong>幼体·满12h</div>
        <div class="evo-step" data-st="2"><strong>2·CHILD</strong>成长·满48h</div>
        <div class="evo-step" data-st="3"><strong>3·ADULT</strong>成年·120h毕业</div>
      </div>

      <div class="btn-grid three">
        <button class="btn primary" id="btnShake">摇一摇 (IMU)</button>
        <button class="btn" id="btnSteps">+50 步计步</button>
        <button class="btn" id="btnAudio">音量：3/4</button>
      </div>

      <div class="sub-label"><span>PCF85063 硬件时钟（22:00~07:00 真勿扰 · 白天事件自动亮屏）</span><span id="rtcLabel">14:20 UTC+8</span></div>
      <div class="btn-grid three">
        <button class="btn" id="btnTime1h">+1 小时</button>
        <button class="btn" id="btnTime12h">+12 小时</button>
        <button class="btn" id="btnTime72h">+3 天 (72h)</button>
        <button class="btn" id="btnNight">跳至 22:30 勿扰</button>
        <button class="btn" id="btnMorning">跳至 08:00 早晨</button>
        <button class="btn primary" id="btnSyncHostTime">同步本机时间/时区</button>
      </div>

      <div class="sub-label"><span>进化 / 毕业 & 异常状态调试</span><span>可直接在状态页点 COZY/HARD 切模式</span></div>
      <div class="btn-grid three">
        <button class="btn warn" id="btnHatchNow">直接进化下一阶</button>
        <button class="btn mint" id="btnGraduate">毕业留蛋 (满5天)</button>
        <button class="btn" id="btnSpawnPoop">生成便便</button>
      </div>
      <div class="btn-grid" style="margin-top:8px">
        <button class="btn danger" id="btnMakeSick">生病+饥饿 (测硬核)</button>
        <button class="btn primary" id="btnOpenSettings">打开机内设置页</button>
      </div>
      <div class="sub-label" style="margin-top:8px;margin-bottom:0"><span id="btnDndHint">☀ 白天自动亮屏开启</span><span>22:00~07:00 零打扰</span></div>

      <div class="slider-row">
        <span>AXP2101 电量</span>
        <input type="range" id="batSlider" min="5" max="100" value="86" />
        <span id="batVal" style="width:34px;text-align:right">86%</span>
        <label style="display:flex;align-items:center;gap:4px;cursor:pointer">
          <input type="checkbox" id="chgToggle" /> 充电
        </label>
      </div>
    </div>

    <!-- Card 3: 16MB Flash Partition & Dual-Slot NVS Monitor -->
    <div class="card">
      <div class="card-head">
        <h2 class="card-title">16MB Flash 分区 & NVS 双槽 CRC32 存档</h2>
        <button class="mini-btn" id="btnResetNvs" style="color:#ff909b;border-color:rgba(255,86,102,0.35)">重置存档 (新蛋)</button>
      </div>

      <div class="flash-bar">
        <div class="part-nvs" title="nvs: 64KB"></div>
        <div class="part-ota0" title="ota_0: 3MB (当前运行固件)"></div>
        <div class="part-ota1" title="ota_1: 3MB (双槽 OTA 升级/回滚)"></div>
        <div class="part-pets" title="pets: 9.8MB LittleFS 宠物库">
          <div class="part-pets-used" id="petsUsedBar" style="width:0.5%"></div>
        </div>
      </div>

      <div class="flash-legend">
        <div><span class="dot-swatch" style="background:#ffd65c"></span>nvs 64KB (双槽存档)</div>
        <div><span class="dot-swatch" style="background:#52e8f2"></span>ota_0 3MB (运行中)</div>
        <div><span class="dot-swatch" style="background:#317a9c"></span>ota_1 3MB (OTA 备用)</div>
        <div><span class="dot-swatch" style="background:#6cebb2"></span>pets LittleFS (<span id="littlefsUsage">0 KB / 9,875 KB</span>)</div>
      </div>

      <div class="nvs-box" id="nvsBox">
        NVS 状态加载中...
      </div>
      <div class="album-list" id="albumList"></div>
    </div>
  </section>
</main>

<script>
(() => {
  // =========================================================================
  // 1. Embedded REAL binary .tspr assets (generated by tools/asset_pipeline.py & build_web_sim.py)
  // =========================================================================
  const EMBEDDED_TSPR = {
    mochi: "__MOCHI_TSPR_B64__",
    poyo:  "__POYO_TSPR_B64__",
    rex:   "__REX_TSPR_B64__"
  };

  function b64ToBytes(b64) {
    const bin = atob(b64);
    const arr = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) arr[i] = bin.charCodeAt(i);
    return arr;
  }

  // Exact binary parser & validator matching core/assets/pet_registry.cpp 1:1
  const MAX_TSPR_BYTES = 12 + 32 * 2 + 16 * 48 * 48; // 36,940 bytes
  const MAX_EXTERNAL_PETS = 32;

  function validateTsprBytes(bytes) {
    if (!bytes || bytes.length < 12) return { ok: false, reason: "文件过短（不足 12 字节头）" };
    if (bytes.length > MAX_TSPR_BYTES) return { ok: false, reason: `文件超出上限（最大 ${MAX_TSPR_BYTES} 字节）` };
    if (bytes[0] !== 84 || bytes[1] !== 83 || bytes[2] !== 80 || bytes[3] !== 82) {
      return { ok: false, reason: "魔数错误（文件头必须为 TSPR）" };
    }
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const width = dv.getUint16(4, true);
    const height = dv.getUint16(6, true);
    const frameCount = bytes[8];
    const fps = bytes[9] || 4;
    const palSize = bytes[10];
    if (width === 0 || height === 0 || width > 48 || height > 48) {
      return { ok: false, reason: `画布尺寸 ${width}×${height} 超出范围（需 1..48）` };
    }
    if (frameCount !== 4 && frameCount !== 12) {
      return { ok: false, reason: `帧数 ${frameCount} 不合规（必须为 4 帧轻便包或 12 帧三阶完整包）` };
    }
    if (palSize < 2 || palSize > 32) {
      return { ok: false, reason: `调色板槽数 ${palSize} 超出范围（需 2..32，含 0 号透明槽）` };
    }
    const palBytes = palSize * 2;
    const framePixels = width * height;
    const expected = 12 + palBytes + frameCount * framePixels;
    if (bytes.length !== expected) {
      return { ok: false, reason: `文件长度 ${bytes.length}B 与头部声明不匹配（应精确为 ${expected}B）` };
    }
    const palette565 = new Uint16Array(palSize);
    for (let i = 0; i < palSize; i++) {
      palette565[i] = dv.getUint16(12 + i * 2, true);
    }
    const frames = [];
    let off = 12 + palBytes;
    for (let f = 0; f < frameCount; f++) {
      const fr = bytes.slice(off, off + framePixels);
      let hasVisible = false;
      for (let p = 0; p < fr.length; p++) {
        if (fr[p] >= palSize) {
          return { ok: false, reason: `第 ${f} 帧含越界调色板索引 ${fr[p]}（上限 ${palSize - 1}）` };
        }
        if (fr[p] !== 0) hasVisible = true;
      }
      if (!hasVisible) {
        return { ok: false, reason: `第 ${f} 帧为全透明空白帧（导入后该动作会让宠物消失）` };
      }
      frames.push(fr);
      off += framePixels;
    }
    return { ok: true, width, height, fps, palette565, frames };
  }

  function parseTsprPack(id, displayName, bytes, builtIn = false) {
    const v = validateTsprBytes(bytes);
    if (!v.ok) return null;
    const cleanId = id.toLowerCase().replace(/[^a-z0-9_-]/g, "").slice(0, 15);
    if (!cleanId) return null;
    return {
      id: cleanId,
      name: (displayName || cleanId).toUpperCase().replace(/[^A-Z0-9 -]/g, "").slice(0, 8) || cleanId.toUpperCase().slice(0, 8),
      width: v.width,
      height: v.height,
      fps: v.fps,
      builtIn,
      byteSize: bytes.length,
      palette565: v.palette565,
      frames: v.frames,
      rawB64: null
    };
  }

  // =========================================================================
  // 2. Exact C++ Rendering Core: BitmapFont (5x7), DotCanvas (80x80), DotBlitter (480x480)
  // =========================================================================
  const LOGICAL_W = 80;
  const LOGICAL_H = 80;
  const DOT_SCALE = 6;
  const PHYS_W = 480;
  const PHYS_H = 480;

  const PAL = {
    BG: 0, UI_FG: 1, UI_DIM: 2, ACCENT_CYAN: 3, ACCENT_PINK: 4,
    ACCENT_GOLD: 5, ACCENT_MINT: 6, ACCENT_RED: 7, FLOOR: 8, POOP_BROWN: 9,
    SPRITE_BASE: 16
  };

  const GLYPHS = {
    "0":[0x3E,0x51,0x49,0x45,0x3E], "1":[0x00,0x42,0x7F,0x40,0x00],
    "2":[0x42,0x61,0x51,0x49,0x46], "3":[0x21,0x41,0x45,0x4B,0x31],
    "4":[0x18,0x14,0x12,0x7F,0x10], "5":[0x27,0x45,0x45,0x45,0x39],
    "6":[0x3C,0x4A,0x49,0x49,0x30], "7":[0x01,0x71,0x09,0x05,0x03],
    "8":[0x36,0x49,0x49,0x49,0x36], "9":[0x06,0x49,0x49,0x29,0x1E],
    ":":[0x00,0x36,0x36,0x00,0x00], "%":[0x23,0x13,0x08,0x64,0x62],
    "/":[0x20,0x10,0x08,0x04,0x02], "-":[0x08,0x08,0x08,0x08,0x08],
    "+":[0x08,0x08,0x3E,0x08,0x08], "!":[0x00,0x00,0x5F,0x00,0x00],
    "?":[0x02,0x01,0x51,0x09,0x06], "<":[0x08,0x14,0x22,0x41,0x00],
    ">":[0x00,0x41,0x22,0x14,0x08], ".":[0x00,0x60,0x60,0x00,0x00],
    "A":[0x7E,0x11,0x11,0x11,0x7E], "B":[0x7F,0x49,0x49,0x49,0x36],
    "C":[0x3E,0x41,0x41,0x41,0x22], "D":[0x7F,0x41,0x41,0x22,0x1C],
    "E":[0x7F,0x49,0x49,0x49,0x41], "F":[0x7F,0x09,0x09,0x09,0x01],
    "G":[0x3E,0x41,0x49,0x49,0x7A], "H":[0x7F,0x08,0x08,0x08,0x7F],
    "I":[0x00,0x41,0x7F,0x41,0x00], "J":[0x20,0x40,0x41,0x3F,0x01],
    "K":[0x7F,0x08,0x14,0x22,0x41], "L":[0x7F,0x40,0x40,0x40,0x40],
    "M":[0x7F,0x02,0x0C,0x02,0x7F], "N":[0x7F,0x04,0x08,0x10,0x7F],
    "O":[0x3E,0x41,0x41,0x41,0x3E], "P":[0x7F,0x09,0x09,0x09,0x06],
    "Q":[0x3E,0x41,0x51,0x21,0x5E], "R":[0x7F,0x09,0x19,0x29,0x46],
    "S":[0x46,0x49,0x49,0x49,0x31], "T":[0x01,0x01,0x7F,0x01,0x01],
    "U":[0x3F,0x40,0x40,0x40,0x3F], "V":[0x1F,0x20,0x40,0x20,0x1F],
    "W":[0x3F,0x40,0x38,0x40,0x3F], "X":[0x63,0x14,0x08,0x14,0x63],
    "Y":[0x07,0x08,0x70,0x08,0x07], "Z":[0x61,0x51,0x49,0x45,0x43]
  };
  const BLANK_GLYPH = [0,0,0,0,0];

  const ICONS = {
    heart: [0x6C, 0xFE, 0xFE, 0x7C, 0x38, 0x10],
    food:  [0x10, 0x38, 0x7C, 0xFE, 0xFE, 0x7C, 0x00],
    clean: [0x18, 0x24, 0x42, 0x7E, 0xFF, 0x7E, 0x3C],
    syringe: [0x02, 0x05, 0x1A, 0x34, 0x68, 0x40, 0x80],
    game:  [0x00, 0x7E, 0xFF, 0xD7, 0xFF, 0xC3, 0x00],
    sleep: [0x1C, 0x38, 0x70, 0x70, 0x78, 0x3E, 0x1C],
    theme: [0x38, 0x44, 0x92, 0xAA, 0x92, 0x44, 0x38],
    poopA: [0x30, 0x3C, 0x7E, 0x7E, 0xFF, 0x7E],
    poopB: [0x0C, 0x3C, 0x7E, 0x7E, 0xFF, 0x7E],
    spark: [0x20, 0x20, 0xF8, 0x20, 0x20]
  };

  function rgb565(r, g, b) {
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
  }
  function scale565(c, num, den) {
    const r = Math.floor(((c >> 11) & 0x1F) * num / den);
    const g = Math.floor(((c >> 5) & 0x3F) * num / den);
    const b = Math.floor((c & 0x1F) * num / den);
    return (r << 11) | (g << 5) | b;
  }
  function luma565(c) {
    const r = Math.floor(((c >> 11) & 0x1F) * 255 / 31);
    const g = Math.floor(((c >> 5) & 0x3F) * 255 / 63);
    const b = Math.floor((c & 0x1F) * 255 / 31);
    return (r * 77 + g * 150 + b * 29) >> 8;
  }
  function rgb565ToRgba32(c) {
    const r = Math.floor(((c >> 11) & 0x1F) * 255 / 31);
    const g = Math.floor(((c >> 5) & 0x3F) * 255 / 63);
    const b = Math.floor((c & 0x1F) * 255 / 31);
    return (255 << 24) | (b << 16) | (g << 8) | r; // Little-endian RGBA
  }

  class DotCanvas {
    constructor() { this.px = new Uint8Array(LOGICAL_W * LOGICAL_H); }
    clear(c = PAL.BG) { this.px.fill(c); }
    setPixel(x, y, c) {
      if (x < 0 || x >= LOGICAL_W || y < 0 || y >= LOGICAL_H) return;
      this.px[y * LOGICAL_W + x] = c;
    }
    fillRect(x, y, w, h, c) {
      for (let dy = 0; dy < h; dy++)
        for (let dx = 0; dx < w; dx++)
          this.setPixel(x + dx, y + dy, c);
    }
    drawHLine(x, y, w, c, step = 1) {
      for (let dx = 0; dx < w; dx += step) this.setPixel(x + dx, y, c);
    }
    drawRect(x, y, w, h, c) {
      this.drawHLine(x, y, w, c);
      this.drawHLine(x, y + h - 1, w, c);
      for (let dy = 0; dy < h; dy++) {
        this.setPixel(x, y + dy, c);
        this.setPixel(x + w - 1, y + dy, c);
      }
    }
    drawText(x, y, text, c) {
      let cx = x;
      const up = String(text).toUpperCase();
      for (let i = 0; i < up.length; i++) {
        const g = GLYPHS[up[i]] || BLANK_GLYPH;
        for (let col = 0; col < 5; col++) {
          const bits = g[col];
          for (let row = 0; row < 7; row++) {
            if (bits & (1 << row)) this.setPixel(cx + col, y + row, c);
          }
        }
        cx += 6;
      }
    }
    drawSprite(dstX, dstY, src, sw, sh, palOffset = PAL.SPRITE_BASE, flipX = false) {
      for (let sy = 0; sy < sh; sy++) {
        const py = dstY + sy;
        if (py < 0 || py >= LOGICAL_H) continue;
        for (let sx = 0; sx < sw; sx++) {
          const idx = src[sy * sw + (flipX ? (sw - 1 - sx) : sx)];
          if (idx === 0) continue;
          const px = dstX + sx;
          if (px < 0 || px >= LOGICAL_W) continue;
          this.px[py * LOGICAL_W + px] = palOffset + idx;
        }
      }
    }
    drawSpriteScaled(dstX, dstY, src, sw, sh, dstW, dstH, palOffset = PAL.SPRITE_BASE, flipX = false) {
      if (dstW <= 0 || dstH <= 0 || sw <= 0 || sh <= 0) return;
      for (let dy = 0; dy < dstH; dy++) {
        const py = dstY + dy;
        if (py < 0 || py >= LOGICAL_H) continue;
        const sy = Math.floor((dy * sh) / dstH);
        for (let dx = 0; dx < dstW; dx++) {
          const px = dstX + dx;
          if (px < 0 || px >= LOGICAL_W) continue;
          const sxRaw = Math.floor((dx * sw) / dstW);
          const sx = flipX ? (sw - 1 - sxRaw) : sxRaw;
          const idx = src[sy * sw + sx];
          if (idx === 0) continue;
          this.px[py * LOGICAL_W + px] = palOffset + idx;
        }
      }
    }
    drawIcon1Bit(dstX, dstY, rows, w, h, c) {
      for (let sy = 0; sy < h; sy++) {
        const bits = rows[sy];
        for (let sx = 0; sx < w; sx++) {
          if (bits & (0x80 >> sx)) this.setPixel(dstX + sx, dstY + sy, c);
        }
      }
    }
  }

  const THEME_NAMES = ["RETRO LCD", "AMOLED GLOW", "COLOR GRID"];

  class DotBlitter {
    constructor() {
      this.theme = 1; // AmoledGlow
      this.mainLut = new Uint32Array(256);
      this.gapLut = new Uint32Array(256);
      this.shadowLut = new Uint32Array(256);
    }
    configure(theme, spritePal565) {
      this.theme = theme;
      const base = new Uint16Array(256);
      if (theme === 0) {
        base[PAL.BG]          = rgb565(168, 184, 140);
        base[PAL.UI_FG]       = rgb565(28, 38, 24);
        base[PAL.UI_DIM]      = rgb565(96, 112, 82);
        base[PAL.ACCENT_CYAN] = rgb565(34, 48, 30);
        base[PAL.ACCENT_PINK] = rgb565(52, 66, 44);
        base[PAL.ACCENT_GOLD] = rgb565(40, 52, 34);
        base[PAL.ACCENT_MINT] = rgb565(64, 80, 54);
        base[PAL.ACCENT_RED]  = rgb565(22, 30, 18);
        base[PAL.FLOOR]       = rgb565(68, 84, 58);
        base[PAL.POOP_BROWN]  = rgb565(32, 42, 26);
        for (let i = 1; i < spritePal565.length; i++) {
          base[PAL.SPRITE_BASE + i] = luma565(spritePal565[i]) < 145
            ? rgb565(26, 36, 22) : rgb565(76, 92, 64);
        }
      } else if (theme === 1) {
        base[PAL.BG]          = rgb565(0, 0, 0);
        base[PAL.UI_FG]       = rgb565(225, 248, 242);
        base[PAL.UI_DIM]      = rgb565(56, 72, 82);
        base[PAL.ACCENT_CYAN] = rgb565(82, 232, 242);
        base[PAL.ACCENT_PINK] = rgb565(255, 130, 168);
        base[PAL.ACCENT_GOLD] = rgb565(255, 214, 92);
        base[PAL.ACCENT_MINT] = rgb565(108, 235, 178);
        base[PAL.ACCENT_RED]  = rgb565(255, 86, 102);
        base[PAL.FLOOR]       = rgb565(42, 92, 92);
        base[PAL.POOP_BROWN]  = rgb565(184, 122, 72);
        for (let i = 1; i < spritePal565.length; i++) base[PAL.SPRITE_BASE + i] = spritePal565[i];
      } else {
        base[PAL.BG]          = rgb565(28, 34, 52);
        base[PAL.UI_FG]       = rgb565(245, 244, 236);
        base[PAL.UI_DIM]      = rgb565(92, 104, 134);
        base[PAL.ACCENT_CYAN] = rgb565(94, 226, 248);
        base[PAL.ACCENT_PINK] = rgb565(255, 138, 172);
        base[PAL.ACCENT_GOLD] = rgb565(255, 214, 98);
        base[PAL.ACCENT_MINT] = rgb565(112, 232, 176);
        base[PAL.ACCENT_RED]  = rgb565(245, 84, 98);
        base[PAL.FLOOR]       = rgb565(58, 68, 98);
        base[PAL.POOP_BROWN]  = rgb565(172, 114, 68);
        for (let i = 1; i < spritePal565.length; i++) base[PAL.SPRITE_BASE + i] = spritePal565[i];
      }

      const lcdBg = rgb565(168, 184, 140);
      const lcdGhost = rgb565(157, 173, 130);
      const lcdShadow = rgb565(138, 154, 114);
      const amoledGrid = rgb565(6, 8, 10);

      for (let i = 0; i < 256; i++) {
        let m = base[i], g = 0, s = 0;
        if (theme === 0) {
          if (i === PAL.BG) { m = lcdGhost; g = lcdBg; s = lcdBg; }
          else { g = lcdBg; s = lcdShadow; }
        } else if (theme === 1) {
          if (i === PAL.BG) { m = amoledGrid; g = 0; s = 0; }
          else { g = 0; s = 0; }
        } else {
          g = scale565(m, 78, 100);
          s = g;
        }
        this.mainLut[i] = rgb565ToRgba32(m);
        this.gapLut[i] = rgb565ToRgba32(g);
        this.shadowLut[i] = rgb565ToRgba32(s);
      }
    }

    blit(canvas, outU32) {
      const src = canvas.px;
      const lcdShadow = this.theme === 0;
      const rowTop = new Uint32Array(PHYS_W);
      const rowMid = new Uint32Array(PHYS_W);
      const rowGap = new Uint32Array(PHYS_W);

      for (let ly = 0; ly < LOGICAL_H; ly++) {
        const rowOff = ly * LOGICAL_W;
        let p = 0;
        for (let lx = 0; lx < LOGICAL_W; lx++) {
          const idx = src[rowOff + lx];
          const cm = this.mainLut[idx];
          const cg = this.gapLut[idx];
          const cs = this.shadowLut[idx];

          rowTop[p] = cm; rowTop[p+1] = cm; rowTop[p+2] = cm; rowTop[p+3] = cm; rowTop[p+4] = cm; rowTop[p+5] = cg;
          const re = (lcdShadow && idx !== PAL.BG) ? cs : cg;
          rowMid[p] = cm; rowMid[p+1] = cm; rowMid[p+2] = cm; rowMid[p+3] = cm; rowMid[p+4] = cm; rowMid[p+5] = re;
          if (lcdShadow && idx !== PAL.BG) {
            rowGap[p] = cg; rowGap[p+1] = cs; rowGap[p+2] = cs; rowGap[p+3] = cs; rowGap[p+4] = cs; rowGap[p+5] = cs;
          } else {
            rowGap[p] = cg; rowGap[p+1] = cg; rowGap[p+2] = cg; rowGap[p+3] = cg; rowGap[p+4] = cg; rowGap[p+5] = cg;
          }
          p += DOT_SCALE;
        }
        const by = ly * DOT_SCALE;
        outU32.set(rowTop, (by + 0) * PHYS_W);
        for (let sy = 1; sy < DOT_SCALE - 1; sy++) outU32.set(rowMid, (by + sy) * PHYS_W);
        outU32.set(rowGap, (by + DOT_SCALE - 1) * PHYS_W);
      }
    }
  }

  // =========================================================================
  // 3. Web Audio 8-bit Square-Wave Synthesizer (exact frequencies from chiptune_synth.hpp)
  // =========================================================================
  class WebChiptune {
    constructor() {
      this.ctx = null;
      this.volumeLevel = 3;
      this.muted = false;
      this.volume = 0.22;
      this.activeOscs = [];
      const unlock = () => { this.ensureCtx(); };
      window.addEventListener("pointerdown", unlock, { passive: true });
      window.addEventListener("keydown", unlock, { passive: true });
    }
    setVolumeLevel(lv) {
      const clamped = Math.max(0, Math.min(4, lv | 0));
      const gains = [0, 0.06, 0.13, 0.22, 0.34];
      this.volumeLevel = clamped;
      this.muted = (clamped === 0);
      this.volume = gains[clamped];
      if (this.muted) this.stopAll();
    }
    ensureCtx() {
      if (!this.ctx) {
        const AC = window.AudioContext || window.webkitAudioContext;
        if (AC) this.ctx = new AC();
      }
      if (this.ctx && this.ctx.state === "suspended") {
        return this.ctx.resume().catch(() => {});
      }
      return Promise.resolve();
    }
    stopAll() {
      for (const osc of this.activeOscs) {
        try { osc.stop(); } catch {}
      }
      this.activeOscs = [];
    }
    scheduleNow(sfx) {
      if (!this.ctx || this.ctx.state !== "running") return;
      this.stopAll();
      const SEQS = {
        Beep:          [[1046, 60]],
        Feed:          [[622, 65], [466, 95]],
        Happy:         [[659, 80], [784, 80], [1046, 150]],
        // Clean Phase 1: soft water-flush sweep ONLY (no premature celebration!)
        Flush:         [[880, 65], [740, 65], [622, 70], [523, 80], [440, 90]],
        // Clean Phase 2: cheerful 3-jump melody triggered AFTER flush finishes (synced to 3x 600ms hops!)
        CleanCheer:    [
          [659, 95], [880, 145], [0, 340],
          [740, 95], [988, 145], [0, 340],
          [784, 100], [1046, 120], [1318, 260]
        ],
        Alert:         [[988, 100], [0, 70], [988, 100]],
        Refuse:        [[392, 95], [0, 65], [294, 150]],
        // Evolution Phase 1: Classic "Di - Di - Di" 3 short warning beeps (~1.05s)
        EvolveAlert:   [
          [1318, 95], [0, 265],
          [1318, 95], [0, 265],
          [1318, 110]
        ],
        // Evolution Phase 2: Accelerating morph arpeggio (~1.75s) synced with old<->flash<->new
        EvolveMorph:   [
          [440, 110], [554, 110], [440, 110], [587, 110],
          [523, 95],  [659, 95],  [523, 95],  [740, 95],
          [659, 80],  [880, 80],  [740, 80],  [988, 80],
          [880, 70],  [1175, 70], [988, 70],  [1318, 110]
        ],
        // Evolution Phase 3: Grand triumphant fanfare (~1.45s) on final reveal!
        EvolveFanfare: [
          [523, 110], [659, 110], [784, 110], [1046, 220], [0, 70],
          [784, 100], [988, 100], [1175, 110], [1568, 420]
        ]
      };
      const seq = SEQS[sfx] || SEQS.Beep;
      const vol = (sfx === "Flush") ? this.volume * 0.65 : this.volume;
      let t = this.ctx.currentTime + 0.015;
      for (const [freq, durMs] of seq) {
        const dur = durMs / 1000;
        if (freq > 0) {
          const osc = this.ctx.createOscillator();
          const gain = this.ctx.createGain();
          osc.type = "square";
          osc.frequency.setValueAtTime(freq, t);
          const rel = Math.min(0.014, dur * 0.25);
          gain.gain.setValueAtTime(0.0001, t);
          gain.gain.linearRampToValueAtTime(vol, t + 0.004);
          gain.gain.setValueAtTime(vol, t + Math.max(0.005, dur - rel));
          gain.gain.linearRampToValueAtTime(0.0001, t + dur);
          osc.connect(gain);
          gain.connect(this.ctx.destination);
          osc.start(t);
          osc.stop(t + dur + 0.005);
          this.activeOscs.push(osc);
          osc.onended = () => {
            const idx = this.activeOscs.indexOf(osc);
            if (idx >= 0) this.activeOscs.splice(idx, 1);
          };
        }
        t += dur + 0.006;
      }
    }
    play(sfx) {
      if (this.muted) return;
      const p = this.ensureCtx();
      if (!this.ctx) return;
      if (this.ctx.state === "running") {
        this.scheduleNow(sfx);
      } else {
        p.then(() => this.scheduleNow(sfx));
      }
    }
  }

  // =========================================================================
  // 4. Exact PetState + Dual-Slot CRC32 NVS + Multi-Pet Registry
  // =========================================================================
  const STAGES = ["EGG", "BABY", "CHILD", "ADULT", "ANGEL"];
  const BRANCH_NAMES = ["未分支", "皇冠优等", "元气星派", "佛系宅宠"];
  const GRADUATE_READY_SEC = 120 * 3600;
  const HARDCORE_OLD_SEC = 240 * 3600;
  const clamp = (v, lo = 0, hi = 100) => Math.max(lo, Math.min(hi, v));

  // 2x2 Paginated Food & Mini-Game Catalogs (1:1 with core/engine/pet_state.hpp)
  // Slot order per page: [0=TL, 1=TR, 2=BL, 3=BR] -> Col 0 = Meals, Col 1 = Snacks
  const FOOD_CATALOG = [
    { id: "onigiri",   label: "RICE",  cn: "饭团", category: "meal",  hungerGain: 22, happyGain: 4,  energyGain: 0 },
    { id: "drink",     label: "DRINK", cn: "饮料", category: "snack", hungerGain: 6,  happyGain: 14, energyGain: 6 },
    { id: "drumstick", label: "MEAT",  cn: "鸡腿", category: "meal",  hungerGain: 34, happyGain: 6,  energyGain: 0 },
    { id: "cake",      label: "CAKE",  cn: "蛋糕", category: "snack", hungerGain: 10, happyGain: 20, energyGain: 0 },
  ];
  const GAME_CATALOG = [
    { id: "guess_lr", label: "L / R", cn: "猜左右", enabled: true },
  ];

  function crc32Str(str) {
    let crc = 0xFFFFFFFF;
    for (let i = 0; i < str.length; i++) {
      crc ^= str.charCodeAt(i) & 0xFF;
      for (let b = 0; b < 8; b++) {
        crc = (crc >>> 1) ^ (0xEDB88320 & -(crc & 1));
      }
    }
    return ((~crc) >>> 0).toString(16).toUpperCase().padStart(8, "0");
  }

  class PetState {
    constructor(epochSec, inheritedSteps = 0) {
      this.hunger = 80;
      this.happiness = 80;
      this.hygiene = 100;
      this.energy = 85;
      this.health = 100;
      this.poopCount = 0;
      this.stage = 0; // Egg
      this.sleeping = 0;
      this.sick = 0;
      this.careMistakes = 0;
      this.branch = 0;
      this.ageSec = 0;
      this.totalSteps = inheritedSteps;
      this.lastTickEpoch = epochSec;
      this.rng = 0x54414D41;
    }
    isAngel() { return this.stage === 4; }
    canGraduate() { return this.stage === 3 && this.ageSec >= GRADUATE_READY_SEC && !this.sick; }
    nextRand() {
      let x = (this.rng || 0x54414D41) >>> 0;
      x = (x ^ (x << 13)) >>> 0;
      x = (x ^ (x >>> 17)) >>> 0;
      x = (x ^ (x << 5)) >>> 0;
      this.rng = x;
      return x;
    }
    advanceTime(nowEpoch, localHour, localMin, mode = 0) {
      const res = { minutesSimulated: 0, evolved: false, becameAngel: false, attentionEvent: false };
      if (!this.lastTickEpoch) { this.lastTickEpoch = nowEpoch; return res; }
      if (nowEpoch <= this.lastTickEpoch) return res;
      const totalMin = Math.floor((nowEpoch - this.lastTickEpoch) / 60);
      if (totalMin === 0) return res;
      this.lastTickEpoch += totalMin * 60;
      if (this.stage === 4) return res;
      const minutes = Math.min(totalMin, 72 * 60);
      res.minutesSimulated = minutes;
      const nowMod = (localHour % 24) * 60 + (localMin % 60);
      const startMod = (nowMod - (minutes % 1440) + 1440) % 1440;
      for (let m = 0; m < minutes; m++) {
        const curMod = (startMod + m) % 1440;
        const curHour = Math.floor(curMod / 60);
        const isNight = curHour >= 22 || curHour < 7;
        const prevPoop = this.poopCount, prevSick = this.sick, prevHunger = this.hunger;
        if (this.stepMinute(isNight, mode)) {
          res.becameAngel = true;
          break;
        }
        if (!isNight && this.checkEvolution()) res.evolved = true;
        if (!isNight && !this.sleeping && this.stage !== 0) {
          if ((this.sick && !prevSick) ||
              (this.poopCount >= 2 && this.poopCount > prevPoop) ||
              (this.hunger < 25 && prevHunger >= 25)) {
            res.attentionEvent = true;
          }
        }
      }
      return res;
    }
    stepMinute(isNight, mode = 0) {
      this.ageSec += 60;
      if (this.stage === 0 || this.stage === 4) return false;
      if (isNight) {
        this.sleeping = 1;
        if (Math.floor(this.ageSec / 60) % 4 === 0) this.energy = clamp(this.energy + 2);
        return false;
      }
      if (this.sleeping && this.energy >= 85) this.sleeping = 0;
      const mt = Math.floor(this.ageSec / 60);
      if (this.sleeping) {
        if (mt % 4 === 0) this.energy = clamp(this.energy + 2);
        return false;
      }
      if (mt % 6 === 0) this.hunger = clamp(this.hunger - 1);
      if (mt % 8 === 0) this.happiness = clamp(this.happiness - 1);
      if (mt % 10 === 0) this.energy = clamp(this.energy - 1);
      if (mt % 90 === 0 && this.hunger > 25 && this.poopCount < 4) {
        if (this.nextRand() % 100 < 70) {
          this.poopCount++;
          this.hygiene = clamp(this.hygiene - 15);
        }
      }
      if (this.poopCount > 0 && mt % 15 === 0) {
        this.hygiene = clamp(this.hygiene - this.poopCount * 2);
        if (this.hygiene < 30 && this.nextRand() % 100 < 15) this.sick = 1;
      }
      const floor = mode === 1 ? 0 : 10;
      if (this.sick || this.hunger === 0) {
        if (mt % 15 === 0) {
          const drain = (this.sick && this.hunger === 0) ? 3 : 2;
          this.health = clamp(this.health - drain, floor, 100);
          if (this.health <= 30 && this.careMistakes < 255) this.careMistakes++;
        }
      } else if (this.hunger > 50 && this.hygiene > 60 && mt % 20 === 0) {
        this.health = clamp(this.health + 1);
      }
      if (mode === 1 && this.ageSec >= HARDCORE_OLD_SEC && mt % 60 === 0) {
        this.health = clamp(this.health - 2, 0, 100);
      }
      if (mode === 1 && this.health === 0) {
        this.stage = 4; // Angel
        this.sleeping = 0;
        this.sick = 0;
        this.poopCount = 0;
        return true;
      }
      return false;
    }
    checkEvolution() {
      if (this.stage === 0 && this.ageSec >= 300) { this.stage = 1; return true; }
      if (this.stage === 1 && this.ageSec >= 12 * 3600) { this.stage = 2; return true; }
      if (this.stage === 2 && this.ageSec >= 48 * 3600) {
        this.stage = 3;
        this.branch = this.careMistakes <= 2 ? 1 : (this.careMistakes <= 6 ? 2 : 3);
        return true;
      }
      return false;
    }
    feedItem(item) {
      if (this.stage === 0 || this.stage === 4 || this.sleeping) return "refused_state";
      if (item.category === "meal" && this.hunger >= 100) return "refused_full";
      if (item.category === "snack" && this.hunger >= 100 && this.happiness >= 100) return "refused_full";
      this.hunger = clamp(this.hunger + item.hungerGain);
      this.happiness = clamp(this.happiness + item.happyGain);
      this.energy = clamp(this.energy + item.energyGain);
      return "accepted";
    }
    feed() {
      return this.feedItem(FOOD_CATALOG[0]) === "accepted";
    }
    clean() {
      if (this.stage === 0 || this.stage === 4 || this.sleeping || this.poopCount === 0) return false;
      this.poopCount = 0;
      this.hygiene = 100;
      this.happiness = clamp(this.happiness + 8);
      return true;
    }
    playWin() {
      if (this.stage === 0 || this.stage === 4 || this.sleeping || this.energy < 10) return false;
      this.happiness = clamp(this.happiness + 18);
      this.energy = clamp(this.energy - 8);
      this.hunger = clamp(this.hunger - 4);
      return true;
    }
    heal() {
      if (this.stage === 4 || (!this.sick && this.health >= 95)) return false;
      this.sick = 0;
      this.health = clamp(this.health + 30);
      return true;
    }
    toggleSleep() {
      if (this.stage === 0 || this.stage === 4) return false;
      this.sleeping = this.sleeping ? 0 : 1;
      return true;
    }
    onShake() {
      if (this.stage === 4) return false;
      if (this.stage === 0) {
        this.ageSec += 60;
        this.checkEvolution();
        return true;
      }
      if (this.sleeping) return false;
      this.happiness = clamp(this.happiness + 6);
      return true;
    }
    addSteps(steps) {
      if (steps <= 0) return false;
      const prev = Math.floor(this.totalSteps / 50);
      this.totalSteps += steps;
      const next = Math.floor(this.totalSteps / 50);
      if (!this.sleeping && this.stage !== 0 && this.stage !== 4 && next > prev) {
        this.happiness = clamp(this.happiness + Math.min(next - prev, 10));
      }
      return true;
    }
    moodHearts() {
      if (this.stage === 4) return 0;
      const avg = Math.floor((this.hunger + this.happiness + this.health) / 3);
      if (avg >= 80) return 4;
      if (avg >= 60) return 3;
      if (avg >= 35) return 2;
      if (avg >= 15) return 1;
      return 0;
    }
  }

  // =========================================================================
  // 5. Application Runtime (1:1 with core/app.cpp + Interactive Web Rig)
  // =========================================================================
  const NVS_KEY = "esp32_tama_nvs_v4";
  const LITTLEFS_KEY = "esp32_tama_littlefs_v1";

  const canvasEl = document.getElementById("amoled");
  const ctx2d = canvasEl.getContext("2d", { alpha: false });
  const imgData = ctx2d.createImageData(PHYS_W, PHYS_H);
  const imgU32 = new Uint32Array(imgData.data.buffer);

  const dotCanvas = new DotCanvas();
  const blitter = new DotBlitter();
  const synth = new WebChiptune();

  // Simulated RTC starts at 14:20 daytime UTC+8 for immediate playability
  let simEpoch = 1765981200; // base epoch
  let simHourMinOffsetMin = 14 * 60 + 20;
  let tzOffsetMin = 480; // Default UTC+8 (Beijing), synced via browser / POST /api/time
  let lastAlertEpoch = 0;
  let batteryPct = 86;
  let charging = false;

  // Pet Registry (slot 0 is always built-in MOCHI)
  const mochiPack = parseTsprPack("mochi", "MOCHI", b64ToBytes(EMBEDDED_TSPR.mochi), true);
  const packs = [mochiPack];
  let activePackIdx = 0;

  let pet = new PetState(simEpoch);
  let lifecycleMode = 0; // 0=Cozy (Mode A default), 1=Hardcore (Mode B)
  let setupDone = false;
  let wifiPortalOn = false;
  let wifiRxFlashMs = 0;
  let wifiFlashDeleted = false;
  let editHour = 14, editMinute = 20, editTzMin = 480;
  let generation = 1;
  let graduatedCount = 0;
  let angelCount = 0;
  let album = []; // Hall of fame memorial records
  const EVOLVE_TOTAL_MS = 4600, EVOLVE_ALERT_MS = 1100, EVOLVE_MORPH_MS = 2900;
  const CLEAN_TOTAL_MS = 2820, CLEAN_FLUSH_MS = 900, CLEAN_CHEER_START = 1020;
  const FEED_TOTAL_MS = 2850, FEED_DROP_MS = 350, FEED_BITE_PERIOD = 600, FEED_BITES_END_MS = 2150;
  const REFUSE_TOTAL_MS = 1120;
  const GRAD_DEPART_MS = 3400;

  let scene = 3; // 0=MainRoom, 1=StatsOverlay, 2=MiniGame, 3=Settings, 4=WifiSync, 5=Graduation, 6=FoodMenu, 7=GameMenu
  let animMs = 0;
  let actionTimerMs = 0;
  let feedAnimMs = 0;
  let feedSoundStep = 0;
  let feedingFoodId = "onigiri";
  let refuseAnimMs = 0;
  let foodPage = 0;
  let gamePage = 0;
  let evolveAnimMs = 0;
  let evolvePhaseTriggered = 0;
  let evolvePrevStage = 0;
  let cleanAnimMs = 0;
  let cleanCheerTriggered = false;
  let cleanWipedPoops = 0;
  let gradPhase = 0;       // 0=waiting for player farewell tap, 1=walking off & leaving egg
  let gradAnimMs = 0;
  let gradNoticed = false;
  let activeAnim = 0; // 0=Idle, 1=Happy, 2=Eat, 3=Sleep
  let petX = 24, petDir = 1, petFlip = false, wanderMs = 0;
  let mgRound = 0, mgWins = 0, mgFeedback = 0, mgFeedbackMs = 0;

  let saveSeq = 0;
  let activeSaveSlot = 0;
  let lastCrcHex = "--------";
  let dirtySave = false;
  let idleScreenMs = 0;
  let nightSleepDelayMs = 0;
  let displayOn = true;
  const NIGHT_AUTO_SLEEP_MS = 5000;
  const SCREEN_TIMEOUT_MS = 45000;

  function activePack() { return packs[activePackIdx] || packs[0]; }

  function getClock() {
    const mins = ((simHourMinOffsetMin % 1440) + 1440) % 1440;
    return { hour: Math.floor(mins / 60), minute: mins % 60 };
  }

  function toast(msg) {
    document.getElementById("logToast").textContent = msg;
  }

  function applyTheme(themeId) {
    blitter.configure(themeId, activePack().palette565);
    document.getElementById("themeBadge").textContent = THEME_NAMES[themeId];
  }

  function persistLittleFS() {
    const ext = packs.filter(p => !p.builtIn).map(p => ({ id: p.id, name: p.name, b64: p.rawB64 }));
    try { localStorage.setItem(LITTLEFS_KEY, JSON.stringify(ext)); } catch {}
  }

  function loadLittleFS() {
    try {
      const raw = localStorage.getItem(LITTLEFS_KEY);
      if (!raw) return;
      const arr = JSON.parse(raw);
      for (const item of arr) {
        const pack = parseTsprPack(item.id, item.name, b64ToBytes(item.b64), false);
        if (pack) {
          pack.rawB64 = item.b64;
          packs.push(pack);
        }
      }
    } catch {}
  }

  function saveNow() {
    saveSeq++;
    const nextSlot = activeSaveSlot ^ 1;
    const payload = {
      magic: "TAMA",
      version: 5,
      seq: saveSeq,
      themeId: blitter.theme,
      muted: synth.volumeLevel === 0 ? 1 : (synth.volumeLevel === 3 ? 0 : synth.volumeLevel + 1),
      lifecycleMode,
      setupDone: setupDone ? 1 : 0,
      tzOffsetMin,
      generation,
      graduatedCount,
      angelCount,
      album,
      speciesId: activePack().id,
      simEpoch,
      simHourMinOffsetMin,
      pet: { ...pet }
    };
    const json = JSON.stringify(payload);
    const crc = crc32Str(json);
    activeSaveSlot = nextSlot;
    lastCrcHex = crc;
    dirtySave = false;
    try {
      const nvs = JSON.parse(localStorage.getItem(NVS_KEY) || "{}");
      nvs["slot" + nextSlot] = { payload, crc };
      localStorage.setItem(NVS_KEY, JSON.stringify(nvs));
    } catch {}
    renderInspectorUI();
  }

  function loadNvs() {
    try {
      const nvs = JSON.parse(localStorage.getItem(NVS_KEY) || "{}");
      const s0 = nvs.slot0 && crc32Str(JSON.stringify(nvs.slot0.payload)) === nvs.slot0.crc ? nvs.slot0 : null;
      const s1 = nvs.slot1 && crc32Str(JSON.stringify(nvs.slot1.payload)) === nvs.slot1.crc ? nvs.slot1 : null;
      let chosen = null, slotIdx = 0;
      if (s0 && s1) {
        if (s1.payload.seq > s0.payload.seq) { chosen = s1; slotIdx = 1; }
        else { chosen = s0; slotIdx = 0; }
      } else if (s0) { chosen = s0; slotIdx = 0; }
      else if (s1) { chosen = s1; slotIdx = 1; }

      if (chosen) {
        const p = chosen.payload;
        saveSeq = p.seq || 0;
        activeSaveSlot = slotIdx;
        lastCrcHex = chosen.crc;
        simEpoch = p.simEpoch || simEpoch;
        simHourMinOffsetMin = p.simHourMinOffsetMin ?? simHourMinOffsetMin;
        lifecycleMode = p.lifecycleMode === 1 ? 1 : 0;
        setupDone = !!p.setupDone;
        tzOffsetMin = typeof p.tzOffsetMin === "number" ? p.tzOffsetMin : 480;
        generation = p.generation || 1;
        graduatedCount = p.graduatedCount || 0;
        angelCount = p.angelCount || 0;
        album = Array.isArray(p.album) ? p.album : [];
        Object.assign(pet, p.pet);
        const rawM = p.muted ?? 0;
        const lv = (rawM === 1) ? 0 : (rawM === 2 ? 1 : (rawM === 3 ? 2 : ((rawM === 0 || rawM === 4) ? 3 : 4)));
        synth.setVolumeLevel(lv);
        const foundIdx = packs.findIndex(pk => pk.id === p.speciesId);
        activePackIdx = foundIdx >= 0 ? foundIdx : 0;
        applyTheme((p.themeId ?? 1) % 3);
        document.getElementById("btnAudio").textContent = lv === 0 ? "音量：静音" : `音量：${lv}/4`;
        if (!setupDone) {
          const clk = getClock();
          editHour = clk.hour; editMinute = clk.minute; editTzMin = tzOffsetMin;
          scene = 3;
        } else {
          scene = 0;
        }
        return;
      }
    } catch {}
    // Brand-new first boot: pre-fill browser local time & timezone cleanly, open Settings onboarding!
    const d = new Date();
    tzOffsetMin = -d.getTimezoneOffset();
    simEpoch = Math.floor(d.getTime() / 1000);
    simHourMinOffsetMin = d.getHours() * 60 + d.getMinutes();
    pet.lastTickEpoch = simEpoch;
    editHour = d.getHours();
    editMinute = d.getMinutes();
    editTzMin = tzOffsetMin;
    setupDone = false;
    scene = 3;
    applyTheme(1);
    toast("首次开机引导：可直接在屏幕点 HR/MN/TZ 手动校时，或直接点 START! 领蛋开玩");
    saveNow();
  }

  function openSettings() {
    ensureScreenAwake();
    const clk = getClock();
    editHour = clk.hour;
    editMinute = clk.minute;
    editTzMin = tzOffsetMin;
    scene = 3;
    synth.play("Beep");
    toast("机内设置页：点 HR/MN/TZ 左右手动调整时间与时区，点 COZY/HARD 与 SFX 切换，点 SAVE 保存");
  }

  function completeSetup() {
    const clk = getClock();
    const curMin = clk.hour * 60 + clk.minute;
    const newMin = (editHour % 24) * 60 + (editMinute % 60);
    simEpoch += (newMin - curMin) * 60;
    simHourMinOffsetMin = newMin;
    tzOffsetMin = editTzMin;
    setupDone = true;
    pet.lastTickEpoch = simEpoch;
    if (pet.stage > 0 && pet.stage < 4) {
      pet.sleeping = (editHour >= 22 || editHour < 7) ? 1 : 0;
    }
    scene = 0;
    synth.play("Happy");
    toast(`设置已保存到 NVS 与 RTC：${String(editHour).padStart(2,"0")}:${String(editMinute).padStart(2,"0")} (${formatTz(tzOffsetMin)})`);
    saveNow();
  }

  function setLifecycleMode(mode) {
    lifecycleMode = mode === 1 ? 1 : 0;
    synth.play("Beep");
    toast(lifecycleMode === 0
      ? "已切到 模式 A（温馨模式）：健康最低保底 10，成年满 5 天解锁毕业留蛋"
      : "已切到 模式 B（硬核模式）：长期不治会病逝或 10 天寿终飞升，变小天使后重领新蛋");
    saveNow();
  }

  function rollRandomNextGenPet() {
    if (packs.length <= 1) return false;
    const candidates = [];
    for (let i = 0; i < packs.length; i++) {
      if (i !== activePackIdx) candidates.push(i);
    }
    activePackIdx = candidates[Math.floor(Math.random() * candidates.length)];
    applyTheme(blitter.theme);
    return true;
  }

  function clearCeremonies() {
    feedAnimMs = 0;
    feedSoundStep = 0;
    refuseAnimMs = 0;
    cleanAnimMs = 0;
    cleanWipedPoops = 0;
    cleanCheerTriggered = false;
    evolveAnimMs = 0;
    evolvePhaseTriggered = 0;
  }

  function hasActiveCeremony() {
    return evolveAnimMs > 0 || feedAnimMs > 0 || cleanAnimMs > 0 || refuseAnimMs > 0;
  }

  function beginGraduationFarewell() {
    if (!pet.canGraduate() || pet.sleeping || evolveAnimMs > 0) {
      synth.play("Alert");
      toast(evolveAnimMs > 0
        ? "正在进化中，等进化结束再送别哦！"
        : (pet.sleeping
          ? "宠物正在睡觉，等它醒来再欢送毕业哦！"
          : (pet.stage < 3
            ? "需先进化到 ADULT 完全体并累计满 5 天（120h）才可毕业留蛋！"
            : (pet.sick ? "宠物生病中，先治好再欢送毕业哦！" : `还差 ${Math.max(1, Math.ceil((GRADUATE_READY_SEC - pet.ageSec)/3600))} 小时解锁毕业（可点 +3天 快速体验）`))));
      return false;
    }
    ensureScreenAwake();
    clearCeremonies();
    scene = 5;
    gradPhase = 0;
    gradAnimMs = 0;
    synth.play("Happy");
    toast(`${activePack().name} 已背好小行囊准备出发旅行啦！请点一下手表屏幕送它一程，它会为你留下一颗新蛋～`);
    renderInspectorUI();
    return true;
  }

  function graduateToNewEgg() {
    if (!pet.canGraduate()) {
      return false;
    }
    const prevName = activePack().name;
    album.unshift({
      gen: generation,
      name: prevName,
      branch: BRANCH_NAMES[pet.branch] || "元气星派",
      hours: Math.floor(pet.ageSec / 3600),
      outcome: "毕业旅行"
    });
    if (album.length > 8) album.pop();
    graduatedCount++;
    generation++;
    const rolledNew = rollRandomNextGenPet();
    pet = new PetState(simEpoch, pet.totalSteps);
    clearCeremonies();
    scene = 0;
    gradPhase = 0;
    gradAnimMs = 0;
    gradNoticed = false;
    activeAnim = 0;
    actionTimerMs = 0;
    synth.play("Evolve");
    if (rolledNew) {
      toast(`第 ${generation - 1} 代（${prevName}）已踏上旅途！留下的新蛋随机抽中了「${activePack().name}」，摇一摇 5 次就能孵出新伙伴！`);
    } else {
      toast(`第 ${generation - 1} 代已踏上旅途并留下一颗新蛋！提示：在右上角下发 SHIBA/BUNNY 或上传更多宠物后，毕业留蛋就会随机生出别的宠物～`);
    }
    saveNow();
    return true;
  }

  function adoptEggAfterAngel() {
    if (!pet.isAngel()) return false;
    generation++;
    const rolledNew = rollRandomNextGenPet();
    pet = new PetState(simEpoch, pet.totalSteps);
    clearCeremonies();
    scene = 0;
    activeAnim = 0;
    actionTimerMs = 0;
    synth.play("Happy");
    toast(rolledNew
      ? `已领养第 ${generation} 代新蛋！随机抽中了「${activePack().name}」，点屏幕或摇一摇 5 次即可孵化`
      : `已领养第 ${generation} 代新蛋！点屏幕或摇一摇 5 次即可孵化`);
    saveNow();
    return true;
  }

  function selectPetByIndex(idx) {
    if (idx < 0 || idx >= packs.length) return;
    activePackIdx = idx;
    applyTheme(blitter.theme);
    synth.play("Happy");
    if (pet.stage === 0) {
      toast(`已切换到 ${activePack().name}（孵出蛋后立即可见外观，也可点右侧「一键孵化」）`);
    } else {
      toast(`已免重启切换为宠物：${activePack().name} (${activePack().width}×${activePack().height})`);
    }
    saveNow();
  }

  function installPackHot(id, name, bytes, b64Str) {
    const check = validateTsprBytes(bytes);
    if (!check.ok) {
      synth.play("Alert");
      toast(`拒绝导入：${check.reason}`);
      return false;
    }
    const parsed = parseTsprPack(id, name, bytes, false);
    if (!parsed) {
      synth.play("Alert");
      toast("拒绝导入：宠物 ID 不合法（需 1~15 位小写英文/数字/_/-）");
      return false;
    }
    // Never let an external upload overwrite built-in fallback "mochi" (otherwise it can't be deleted!)
    if (parsed.id === "mochi") {
      parsed.id = "mochi_ext";
      parsed.name = "MOCHI2";
    }
    parsed.rawB64 = b64Str;
    const existing = packs.findIndex(p => p.id === parsed.id);
    if (existing < 0 && packs.length >= MAX_EXTERNAL_PETS + 1) {
      synth.play("Alert");
      toast(`拒绝导入：最多同时加载 ${MAX_EXTERNAL_PETS} 只外置宠物，请先删除不需要的宠物`);
      return false;
    }
    if (existing >= 0) {
      parsed.builtIn = packs[existing].builtIn;
      packs[existing] = parsed;
      if (existing === activePackIdx) {
        applyTheme(blitter.theme);
      }
    } else {
      packs.push(parsed);
    }
    persistLittleFS();
    // Auto-wake & celebrate
    displayOn = true;
    idleScreenMs = 0;
    document.getElementById("sleepOverlay").classList.remove("on");
    if (pet.stage > 0 && !pet.sleeping) {
      activeAnim = 1;
      actionTimerMs = 1800;
    }
    if (wifiPortalOn) {
      wifiFlashDeleted = false;
      wifiRxFlashMs = 2000;
      synth.play("Happy");
    } else {
      synth.play("EvolveFanfare");
    }
    saveNow();
    renderInspectorUI();
    return parsed.id;
  }

  function enterWifiPortal() {
    ensureScreenAwake();
    wifiPortalOn = true;
    scene = 4;
    synth.play("Beep");
    toast("手表已开启 SoftAP 热点（MOCHI-AP / 192.168.4.1），现在可在右侧直接上传 .tspr 或 PNG/JPG 图片！");
    renderInspectorUI();
  }

  function exitWifiPortal() {
    wifiPortalOn = false;
    wifiRxFlashMs = 0;
    scene = 0;
    synth.play("Beep");
    toast("已关闭手表 Wi-Fi 热点恢复省电待机，回到主房间");
    renderInspectorUI();
  }

  function removePack(id) {
    const idx = packs.findIndex(p => p.id === id);
    if (idx <= 0) return; // cannot remove built-in mochi
    const removed = packs[idx];
    const activeId = packs[activePackIdx] ? packs[activePackIdx].id : "mochi";
    packs.splice(idx, 1);
    const nextIdx = packs.findIndex(p => p.id === activeId);
    activePackIdx = (nextIdx >= 0) ? nextIdx : 0;
    persistLittleFS();
    applyTheme(blitter.theme);
    if (wifiPortalOn) {
      wifiFlashDeleted = true;
      wifiRxFlashMs = 2000;
    }
    synth.play("Beep");
    toast(`已通过热点 DELETE /api/pets/${removed.id} 删除 ${removed.name}，当前回退到 ${activePack().name}`);
    saveNow();
  }

  // Simulated Wi-Fi HTTP upload animation into LittleFS
  function beamPackWithProgress(id, name, b64Str) {
    const wrap = document.getElementById("transferWrap");
    const fill = document.getElementById("transferFill");
    const txt = document.getElementById("transferText");
    const bytes = b64ToBytes(b64Str);
    wrap.classList.add("show");
    fill.style.width = "10%";
    txt.textContent = `Wi-Fi 传包 -> /pets/${id}.tspr (${(bytes.length / 1024).toFixed(1)} KB)...`;
    setTimeout(() => { fill.style.width = "58%"; }, 110);
    setTimeout(() => { fill.style.width = "100%"; }, 240);
    setTimeout(() => {
      wrap.classList.remove("show");
      fill.style.width = "0%";
      const savedId = installPackHot(id, name, bytes, b64Str);
      if (savedId) {
        toast(`已安装 /pets/${savedId}.tspr (${(bytes.length/1024).toFixed(1)}KB) 到宠物库（当前宠物不变，可在列表手动切换）`);
      }
    }, 390);
  }

  // =========================================================================
  // 6. Scene Rendering (1:1 with core/app.cpp)
  // =========================================================================
  const BOTTOM_BAR_Y = 66;
  const TOP_BAR_H = 12;

  function renderFrame() {
    dotCanvas.clear(PAL.BG);
    // HUD Top
    const clk = getClock();
    const hh = String(clk.hour).padStart(2, "0");
    const mm = String(clk.minute).padStart(2, "0");
    dotCanvas.drawText(4, 3, `${hh}:${mm}`, PAL.ACCENT_CYAN);

    // Battery
    const bx = 35;
    dotCanvas.drawRect(bx, 3, 11, 7, PAL.UI_FG);
    dotCanvas.fillRect(bx + 11, 5, 1, 3, PAL.UI_FG);
    const bars = Math.min(7, Math.floor((batteryPct + 12) / 15));
    if (bars > 0) {
      const col = charging ? PAL.ACCENT_MINT : (batteryPct < 20 ? PAL.ACCENT_RED : PAL.ACCENT_GOLD);
      dotCanvas.fillRect(bx + 2, 5, bars, 3, col);
    }

    // 4 Mood Hearts
    const hearts = pet.moodHearts();
    for (let i = 0; i < 4; i++) {
      dotCanvas.drawIcon1Bit(49 + i * 7, 3, ICONS.heart, 7, 6, i < hearts ? PAL.ACCENT_PINK : PAL.UI_DIM);
    }
    dotCanvas.drawHLine(4, 12, LOGICAL_W - 8, PAL.UI_DIM, 2);

    // Main Scene
    if (scene === 0) drawMainRoom();
    else if (scene === 1) drawStatsOverlay();
    else if (scene === 2) drawMiniGame();
    else if (scene === 3) drawSettings();
    else if (scene === 4) drawWifiSync();
    else if (scene === 5) drawGraduation();
    else if (scene === 6) drawFoodMenu();
    else drawGameMenu();

    // HUD Bottom (skipped on FoodMenu/GameMenu which render their own < BACK > pagination bar)
    if (scene !== 6 && scene !== 7) {
      dotCanvas.drawHLine(4, 65, LOGICAL_W - 8, PAL.UI_DIM, 2);
      const slotIcons = [
        [ICONS.food,  PAL.ACCENT_GOLD],
        [pet.sick ? ICONS.syringe : ICONS.clean, pet.sick ? PAL.ACCENT_RED : PAL.ACCENT_CYAN],
        [ICONS.game,  PAL.ACCENT_MINT],
        [ICONS.sleep, pet.sleeping ? PAL.ACCENT_GOLD : PAL.ACCENT_PINK],
        [ICONS.theme, PAL.UI_FG]
      ];
      for (let i = 0; i < 5; i++) {
        const ix = 2 + i * 16;
        dotCanvas.drawRect(ix, 68, 12, 10, PAL.UI_DIM);
        dotCanvas.drawIcon1Bit(ix + 2, 70, slotIcons[i][0], 8, 7, slotIcons[i][1]);
      }
    }

    blitter.blit(dotCanvas, imgU32);
    ctx2d.putImageData(imgData, 0, 0);
  }

  function drawBabyBlob(x, y, mouthOpen = false, flipX = false) {
    const pal565 = activePack().palette565;
    let body = PAL.UI_FG, bestLuma = 0;
    for (let i = 1; i < pal565.length; i++) {
      const lum = luma565(pal565[i]);
      if (lum > bestLuma) { bestLuma = lum; body = PAL.SPRITE_BASE + i; }
    }
    const hi = PAL.ACCENT_MINT;
    dotCanvas.fillRect(x + 3, y + 1, 8, 2, body);
    dotCanvas.fillRect(x + 1, y + 3, 12, 7, body);
    dotCanvas.fillRect(x + 2, y + 10, 10, 2, body);
    dotCanvas.fillRect(x + 2, y, 2, 2, hi);
    dotCanvas.fillRect(x + 10, y, 2, 2, hi);
    const faceDx = flipX ? -1 : 0;
    if (pet.sleeping) {
      dotCanvas.drawHLine(x + 3, y + 6, 3, PAL.BG);
      dotCanvas.drawHLine(x + 8, y + 6, 3, PAL.BG);
      dotCanvas.drawText(x + 14, y - 3, "Z", PAL.ACCENT_CYAN);
    } else {
      dotCanvas.fillRect(x + 3 + faceDx, y + 5, 2, 2, PAL.BG);
      dotCanvas.fillRect(x + 9 + faceDx, y + 5, 2, 2, PAL.BG);
      dotCanvas.fillRect(x + 2 + faceDx, y + 8, 2, 1, PAL.ACCENT_PINK);
      dotCanvas.fillRect(x + 10 + faceDx, y + 8, 2, 1, PAL.ACCENT_PINK);
      if (mouthOpen) {
        dotCanvas.fillRect(x + 5 + faceDx, y + 7, 4, 4, PAL.BG);
        dotCanvas.fillRect(x + 6 + faceDx, y + 8, 2, 2, PAL.ACCENT_PINK);
      }
    }
  }

  function drawFoodItem(foodId, x, y, portionsLeft, showCrumbs, crumbT) {
    if (foodId === "onigiri") {
      drawOnigiri(x, y, portionsLeft, showCrumbs, crumbT);
      return;
    }
    if (foodId === "drumstick") {
      if (portionsLeft >= 3) {
        dotCanvas.fillRect(x + 1, y + 1, 4, 1, PAL.POOP_BROWN);
        dotCanvas.fillRect(x + 0, y + 2, 6, 4, PAL.POOP_BROWN);
        dotCanvas.fillRect(x + 1, y + 6, 4, 1, PAL.POOP_BROWN);
        dotCanvas.fillRect(x + 1, y + 2, 2, 2, PAL.ACCENT_GOLD);
        dotCanvas.fillRect(x + 6, y + 3, 2, 2, PAL.UI_FG);
        dotCanvas.setPixel(x + 8, y + 2, PAL.UI_FG);
        dotCanvas.setPixel(x + 8, y + 5, PAL.UI_FG);
      } else if (portionsLeft === 2) {
        dotCanvas.fillRect(x + 2, y + 2, 4, 4, PAL.POOP_BROWN);
        dotCanvas.setPixel(x + 3, y + 3, PAL.ACCENT_GOLD);
        dotCanvas.fillRect(x + 6, y + 3, 2, 2, PAL.UI_FG);
        dotCanvas.setPixel(x + 8, y + 2, PAL.UI_FG);
        dotCanvas.setPixel(x + 8, y + 5, PAL.UI_FG);
      } else if (portionsLeft === 1) {
        dotCanvas.fillRect(x + 4, y + 3, 4, 2, PAL.UI_FG);
        dotCanvas.setPixel(x + 8, y + 2, PAL.UI_FG);
        dotCanvas.setPixel(x + 8, y + 5, PAL.UI_FG);
      }
    } else if (foodId === "drink") {
      if (portionsLeft >= 1) {
        dotCanvas.setPixel(x + 6, y + 0, PAL.ACCENT_PINK);
        dotCanvas.setPixel(x + 5, y + 1, PAL.ACCENT_PINK);
        dotCanvas.setPixel(x + 5, y + 2, PAL.ACCENT_PINK);
        dotCanvas.drawHLine(x + 1, y + 2, 7, PAL.ACCENT_CYAN);
        dotCanvas.fillRect(x + 2, y + 3, 1, 5, PAL.ACCENT_CYAN);
        dotCanvas.fillRect(x + 6, y + 3, 1, 5, PAL.ACCENT_CYAN);
        dotCanvas.drawHLine(x + 2, y + 7, 5, PAL.ACCENT_CYAN);
        if (portionsLeft >= 3) {
          dotCanvas.fillRect(x + 3, y + 3, 3, 4, PAL.ACCENT_MINT);
          dotCanvas.setPixel(x + 4, y + 4, PAL.UI_FG);
        } else if (portionsLeft === 2) {
          dotCanvas.fillRect(x + 3, y + 5, 3, 2, PAL.ACCENT_MINT);
        } else {
          dotCanvas.fillRect(x + 3, y + 6, 3, 1, PAL.ACCENT_GOLD);
        }
      }
    } else if (foodId === "cake") {
      if (portionsLeft >= 3) {
        dotCanvas.fillRect(x + 3, y + 0, 3, 2, PAL.ACCENT_RED);
        dotCanvas.setPixel(x + 4, y + 0, PAL.ACCENT_MINT);
        dotCanvas.fillRect(x + 1, y + 2, 7, 2, PAL.ACCENT_PINK);
        dotCanvas.fillRect(x + 0, y + 4, 9, 4, PAL.UI_FG);
        dotCanvas.drawHLine(x + 0, y + 6, 9, PAL.ACCENT_GOLD);
      } else if (portionsLeft === 2) {
        dotCanvas.fillRect(x + 2, y + 3, 6, 2, PAL.ACCENT_PINK);
        dotCanvas.fillRect(x + 1, y + 5, 7, 3, PAL.UI_FG);
        dotCanvas.drawHLine(x + 1, y + 6, 7, PAL.ACCENT_GOLD);
      } else if (portionsLeft === 1) {
        dotCanvas.fillRect(x + 2, y + 5, 5, 3, PAL.UI_FG);
        dotCanvas.drawHLine(x + 2, y + 6, 5, PAL.ACCENT_PINK);
      }
    }
    if (showCrumbs) {
      dotCanvas.setPixel(x + 1 - crumbT, y + 2 - crumbT, PAL.ACCENT_GOLD);
      dotCanvas.setPixel(x + 7 + crumbT, y + 1 - crumbT, PAL.UI_FG);
      dotCanvas.setPixel(x + 4, y - crumbT, PAL.ACCENT_PINK);
    }
  }

  function drawOnigiri(x, y, portionsLeft, showCrumbs, crumbT) {
    if (portionsLeft >= 3) {
      dotCanvas.fillRect(x + 3, y + 0, 3, 1, PAL.UI_FG);
      dotCanvas.fillRect(x + 2, y + 1, 5, 2, PAL.UI_FG);
      dotCanvas.fillRect(x + 1, y + 3, 7, 2, PAL.UI_FG);
      dotCanvas.fillRect(x + 0, y + 5, 9, 3, PAL.UI_FG);
      dotCanvas.fillRect(x + 2, y + 5, 5, 3, PAL.FLOOR);
      dotCanvas.setPixel(x + 4, y + 2, PAL.ACCENT_GOLD);
    } else if (portionsLeft === 2) {
      dotCanvas.fillRect(x + 1, y + 3, 7, 2, PAL.UI_FG);
      dotCanvas.fillRect(x + 0, y + 5, 9, 3, PAL.UI_FG);
      dotCanvas.fillRect(x + 2, y + 5, 5, 3, PAL.FLOOR);
    } else if (portionsLeft === 1) {
      dotCanvas.fillRect(x + 2, y + 5, 5, 3, PAL.UI_FG);
      dotCanvas.fillRect(x + 3, y + 6, 3, 2, PAL.FLOOR);
    }
    if (showCrumbs) {
      dotCanvas.setPixel(x + 1 - crumbT, y + 2 - crumbT, PAL.ACCENT_GOLD);
      dotCanvas.setPixel(x + 7 + crumbT, y + 1 - crumbT, PAL.UI_FG);
      dotCanvas.setPixel(x + 4, y - crumbT, PAL.ACCENT_PINK);
    }
  }

  function spriteBounds(src, sw, sh) {
    let sx0 = sw, sx1 = 0, sy0 = sh, sy1 = 0;
    for (let sy = 0; sy < sh; sy++) {
      for (let sx = 0; sx < sw; sx++) {
        if (src[sy * sw + sx] !== 0) {
          if (sx < sx0) sx0 = sx;
          if (sx > sx1) sx1 = sx;
          if (sy < sy0) sy0 = sy;
          if (sy > sy1) sy1 = sy;
        }
      }
    }
    return sx0 <= sx1 ? { sx0, sx1, sy0, sy1 } : { sx0: 0, sx1: sw - 1, sy0: 0, sy1: sh - 1 };
  }

  function startFeedCeremony(foodId = "onigiri") {
    feedingFoodId = foodId;
    refuseAnimMs = 0;
    cleanAnimMs = 0;
    cleanWipedPoops = 0;
    cleanCheerTriggered = false;
    feedAnimMs = FEED_TOTAL_MS;
    feedSoundStep = 0;
    activeAnim = 2;
    actionTimerMs = FEED_TOTAL_MS;
    synth.play("Beep");
  }

  function startRefuseCeremony() {
    feedAnimMs = 0;
    feedSoundStep = 0;
    cleanAnimMs = 0;
    cleanWipedPoops = 0;
    cleanCheerTriggered = false;
    refuseAnimMs = REFUSE_TOTAL_MS;
    activeAnim = 4;
    actionTimerMs = REFUSE_TOTAL_MS;
    synth.play("Refuse");
  }

  function startCleanCeremony(wipedPoops) {
    feedAnimMs = 0;
    feedSoundStep = 0;
    refuseAnimMs = 0;
    cleanWipedPoops = wipedPoops;
    cleanAnimMs = CLEAN_TOTAL_MS;
    cleanCheerTriggered = false;
    activeAnim = 0;
    actionTimerMs = CLEAN_TOTAL_MS;
    // Phase 1: gentle water flush ONLY; joyful cheer & 3x jumps begin AFTER flush finishes!
    synth.play("Flush");
  }

  function startEvolutionCeremony(prevStage) {
    ensureScreenAwake();
    scene = 0;
    feedAnimMs = 0;
    feedSoundStep = 0;
    refuseAnimMs = 0;
    cleanAnimMs = 0;
    cleanWipedPoops = 0;
    cleanCheerTriggered = false;
    evolvePrevStage = prevStage;
    evolveAnimMs = EVOLVE_TOTAL_MS;
    evolvePhaseTriggered = 1;
    // Phase 1: Classic "Di - Di - Di" 3 short warning beeps!
    synth.play("EvolveAlert");
  }

  function drawEggSprite(wobble) {
    const floorY = 61, ex = 32 + wobble, ey = floorY - 20;
    dotCanvas.fillRect(ex + 4, ey + 0, 8, 2, PAL.UI_FG);
    dotCanvas.fillRect(ex + 2, ey + 2, 12, 3, PAL.UI_FG);
    dotCanvas.fillRect(ex + 1, ey + 5, 14, 9, PAL.UI_FG);
    dotCanvas.fillRect(ex + 2, ey + 14, 12, 3, PAL.UI_FG);
    dotCanvas.fillRect(ex + 4, ey + 17, 8, 1, PAL.UI_FG);
    dotCanvas.fillRect(ex + 4, ey + 6, 3, 3, PAL.ACCENT_MINT);
    dotCanvas.fillRect(ex + 10, ey + 10, 3, 3, PAL.ACCENT_PINK);
    dotCanvas.fillRect(ex + 6, ey + 13, 2, 2, PAL.ACCENT_GOLD);
  }

  function drawStageAccessory(st, minX, maxX, minY, maxY) {
    const cx = Math.floor((minX + maxX) / 2);
    const midY = Math.floor((minY + maxY) / 2);
    const wingFlap = ((Math.floor(animMs / 280) & 1) ? -1 : 0);

    if (st === 1) {
      dotCanvas.fillRect(cx, minY - 2, 1, 2, PAL.ACCENT_MINT);
      dotCanvas.fillRect(cx - 2, minY - 3, 2, 2, PAL.ACCENT_MINT);
      dotCanvas.fillRect(cx + 1, minY - 3, 2, 2, PAL.ACCENT_MINT);
    } else if (st === 2) {
      // Cute compact cyan ribbon bow (no hospital-like "+" cross!)
      dotCanvas.fillRect(cx - 3, minY - 4, 2, 3, PAL.ACCENT_CYAN);
      dotCanvas.fillRect(cx + 2, minY - 4, 2, 3, PAL.ACCENT_CYAN);
      dotCanvas.fillRect(cx - 1, minY - 3, 3, 1, PAL.ACCENT_GOLD);
    } else if (st === 3) {
      if (pet.branch === 1 || pet.canGraduate()) {
        dotCanvas.fillRect(cx - 5, minY - 3, 11, 3, PAL.ACCENT_GOLD);
        dotCanvas.fillRect(cx - 5, minY - 5, 2, 2, PAL.ACCENT_GOLD);
        dotCanvas.fillRect(cx - 1, minY - 6, 3, 3, PAL.ACCENT_GOLD);
        dotCanvas.fillRect(cx + 4, minY - 5, 2, 2, PAL.ACCENT_GOLD);
        dotCanvas.setPixel(cx, minY - 2, PAL.ACCENT_PINK);
        dotCanvas.fillRect(minX - 6, midY - 3 + wingFlap, 5, 3, PAL.ACCENT_GOLD);
        dotCanvas.fillRect(minX - 4, midY + wingFlap, 4, 2, PAL.UI_FG);
        dotCanvas.fillRect(maxX + 2, midY - 3 + wingFlap, 5, 3, PAL.ACCENT_GOLD);
        dotCanvas.fillRect(maxX + 1, midY + wingFlap, 4, 2, PAL.UI_FG);
      } else if (pet.branch === 3) {
        dotCanvas.fillRect(cx - 5, minY - 4, 4, 3, PAL.ACCENT_PINK);
        dotCanvas.fillRect(cx + 2, minY - 4, 4, 3, PAL.ACCENT_PINK);
        dotCanvas.fillRect(cx - 1, minY - 3, 3, 2, PAL.ACCENT_GOLD);
        dotCanvas.drawIcon1Bit(minX - 8, midY - 2 + wingFlap, ICONS.heart, 7, 6, PAL.ACCENT_PINK);
        dotCanvas.drawIcon1Bit(maxX + 2, midY - 2 - wingFlap, ICONS.heart, 7, 6, PAL.ACCENT_PINK);
      } else {
        dotCanvas.drawIcon1Bit(cx - 2, minY - 6, ICONS.spark, 5, 5, PAL.ACCENT_GOLD);
        dotCanvas.fillRect(minX - 6, midY - 4 + wingFlap, 5, 3, PAL.ACCENT_CYAN);
        dotCanvas.fillRect(minX - 5, midY - 1 + wingFlap, 4, 2, PAL.ACCENT_MINT);
        dotCanvas.fillRect(maxX + 2, midY - 4 + wingFlap, 5, 3, PAL.ACCENT_CYAN);
        dotCanvas.fillRect(maxX + 2, midY - 1 + wingFlap, 4, 2, PAL.ACCENT_MINT);
      }
    }
  }

  function drawPetAtStage(st, frameIdx, bobY, xOff = 0, babyMouthOpen = false, flipOverride = false, useFlipOverride = false) {
    const floorY = 61;
    if (st === 0) {
      const wb = ((Math.floor(animMs / 120) & 1) ? -1 : 1);
      drawEggSprite(wb);
      return { bMinX: 32 + wb, bMaxX: 47 + wb, bMinY: floorY - 20, bMaxY: floorY - 2 };
    }
    const effFlip = useFlipOverride ? flipOverride : petFlip;
    const pack = activePack();
    const hasFull3Stage = pack.frames.length >= 12;
    const stageFrameIdx = hasFull3Stage
      ? ((st === 1 ? 0 : (st === 2 ? 4 : 8)) + (frameIdx % 4))
      : frameIdx;
    const frame = pack.frames[stageFrameIdx % pack.frames.length];
    const baseX = petX + xOff;
    let bMinX = baseX, bMaxX = baseX + pack.width - 1;
    let bMinY = floorY - pack.height + bobY, bMaxY = floorY - 1 + bobY;

    if (!hasFull3Stage && st === 1) {
      const bx = baseX + 9, by = floorY - 12 + bobY;
      drawBabyBlob(bx, by, babyMouthOpen, effFlip);
      bMinX = bx; bMaxX = bx + 13; bMinY = by; bMaxY = by + 11;
    } else if (!hasFull3Stage && st === 2) {
      const cw = Math.max(1, Math.floor((pack.width * 72) / 100));
      const ch = Math.max(1, Math.floor((pack.height * 72) / 100));
      const cx = baseX + Math.floor((pack.width - cw) / 2);
      const cy = floorY - ch + bobY;
      dotCanvas.drawSpriteScaled(cx, cy, frame, pack.width, pack.height, cw, ch, PAL.SPRITE_BASE, effFlip);
      const sb = spriteBounds(frame, pack.width, pack.height);
      bMinX = cx + Math.floor((sb.sx0 * cw) / pack.width);
      bMaxX = cx + Math.floor((sb.sx1 * cw) / pack.width);
      bMinY = cy + Math.floor((sb.sy0 * ch) / pack.height);
      bMaxY = cy + Math.floor((sb.sy1 * ch) / pack.height);
    } else {
      const petY = floorY - pack.height + bobY;
      dotCanvas.drawSprite(baseX, petY, frame, pack.width, pack.height, PAL.SPRITE_BASE, effFlip);
      const sb = spriteBounds(frame, pack.width, pack.height);
      bMinX = baseX + sb.sx0; bMaxX = baseX + sb.sx1;
      bMinY = petY + sb.sy0; bMaxY = petY + sb.sy1;
    }
    if (pet.sleeping) {
      const zp = Math.floor(animMs / 650) % 3;
      dotCanvas.drawText(bMaxX - 2, bMinY - 7 - zp, "Z", PAL.ACCENT_CYAN);
    } else {
      drawStageAccessory(st, bMinX, bMaxX, bMinY, bMaxY);
    }
    return { bMinX, bMaxX, bMinY, bMaxY };
  }

  function drawMainRoom() {
    const floorY = 61;
    dotCanvas.drawHLine(6, floorY, LOGICAL_W - 12, PAL.FLOOR, 2);

    // 3-phase Evolution Ceremony (4.6s): Di-Di-Di -> accelerating morph flash -> grand reveal!
    if (evolveAnimMs > 0) {
      const elapsed = EVOLVE_TOTAL_MS - evolveAnimMs;
      if (elapsed < EVOLVE_ALERT_MS) {
        const beat = elapsed % 360;
        const beepOn = beat < 130;
        const b = drawPetAtStage(evolvePrevStage, 0, beepOn ? -1 : 0);
        dotCanvas.drawText(10, 15, "EVOLVING..", PAL.ACCENT_GOLD);
        if (beepOn) {
          dotCanvas.drawText(b.bMaxX + 4, b.bMinY - 2, "!", PAL.ACCENT_GOLD);
          dotCanvas.drawIcon1Bit(b.bMinX - 8, b.bMinY, ICONS.spark, 5, 5, PAL.ACCENT_CYAN);
        }
      } else if (elapsed < EVOLVE_MORPH_MS) {
        const mEl = elapsed - EVOLVE_ALERT_MS;
        const period = mEl < 900 ? 180 : 95;
        const step = Math.floor(mEl / period) % 3;
        if (step === 0) {
          drawPetAtStage(evolvePrevStage, 0, 0);
        } else if (step === 1) {
          dotCanvas.fillRect(31, 33, 18, 18, PAL.UI_FG);
          dotCanvas.fillRect(28, 36, 24, 12, PAL.ACCENT_GOLD);
          dotCanvas.fillRect(34, 30, 12, 24, PAL.ACCENT_CYAN);
        } else {
          drawPetAtStage(pet.stage, 1, -2);
        }
        const r = mEl < 900 ? 20 : 14;
        const ph = Math.floor(mEl / 120) & 3;
        dotCanvas.drawIcon1Bit(38 - r + ph * 2, 26 + ph, ICONS.spark, 5, 5, PAL.ACCENT_GOLD);
        dotCanvas.drawIcon1Bit(38 + r - ph * 2, 48 - ph, ICONS.spark, 5, 5, PAL.ACCENT_CYAN);
        dotCanvas.drawIcon1Bit(38 - r + ph, 48 - ph * 2, ICONS.spark, 5, 5, PAL.ACCENT_PINK);
        dotCanvas.drawIcon1Bit(38 + r - ph, 26 + ph * 2, ICONS.spark, 5, 5, PAL.ACCENT_MINT);
      } else {
        const fEl = elapsed - EVOLVE_MORPH_MS;
        const hop = ((Math.floor(fEl / 240) & 1) ? -5 : 0);
        const b = drawPetAtStage(pet.stage, 1, hop);
        const lbl = pet.stage === 3 ? "EVO>ADULT!" : (pet.stage === 2 ? "EVO>CHILD!" : "EVO>BABY!");
        dotCanvas.drawText(10, 15, lbl, PAL.ACCENT_GOLD);
        dotCanvas.drawIcon1Bit(b.bMinX - 9, b.bMinY - 2, ICONS.spark, 5, 5, PAL.ACCENT_GOLD);
        dotCanvas.drawIcon1Bit(b.bMaxX + 4, b.bMinY - 2, ICONS.spark, 5, 5, PAL.ACCENT_CYAN);
      }
      return;
    }

    if (pet.isAngel()) {
      const fy = ((Math.floor(animMs / 450) & 1) ? -2 : 0);
      const cx = 40, cy = 34 + fy;
      dotCanvas.drawHLine(cx - 5, cy - 10, 11, PAL.ACCENT_GOLD);
      dotCanvas.drawHLine(cx - 4, cy - 9, 9, PAL.ACCENT_GOLD);
      dotCanvas.fillRect(cx - 12, cy - 3, 5, 3, PAL.ACCENT_CYAN);
      dotCanvas.fillRect(cx - 10, cy, 4, 2, PAL.ACCENT_CYAN);
      dotCanvas.fillRect(cx + 8, cy - 3, 5, 3, PAL.ACCENT_CYAN);
      dotCanvas.fillRect(cx + 7, cy, 4, 2, PAL.ACCENT_CYAN);
      dotCanvas.fillRect(cx - 5, cy - 5, 11, 10, PAL.UI_FG);
      dotCanvas.fillRect(cx - 4, cy - 6, 9, 12, PAL.UI_FG);
      dotCanvas.setPixel(cx - 2, cy - 1, PAL.BG);
      dotCanvas.setPixel(cx + 2, cy - 1, PAL.BG);
      dotCanvas.drawText(6, 51, "BYE! TAP EGG", PAL.ACCENT_GOLD);
      return;
    }

    if (pet.stage === 0) {
      const phase = Math.floor(animMs / 350) % 4;
      const wobble = phase === 1 ? -1 : (phase === 3 ? 1 : 0);
      drawEggSprite(wobble);
      dotCanvas.drawText(14, 18, "SHAKE EGG!", PAL.ACCENT_GOLD);
      return;
    }

    let frameIdx = 0, bobY = 0, leanX = 0, babyMouthOpen = false, tripleJumpPeak = false, feedHappyFinish = false;
    let useFlipOverride = false, flipOverride = petFlip;
    if (cleanAnimMs > 0) {
      const elapsed = CLEAN_TOTAL_MS - cleanAnimMs;
      if (elapsed < CLEAN_CHEER_START) {
        frameIdx = 0;
        bobY = 0;
      } else {
        frameIdx = 1;
        const ph = (elapsed - CLEAN_CHEER_START) % 600;
        if (ph < 90) bobY = 1;
        else if (ph < 300) { bobY = -6; tripleJumpPeak = true; }
        else if (ph < 430) bobY = -3;
        else bobY = 0;
      }
    } else if (refuseAnimMs > 0) {
      // Head-shake refusal: horizontal mirror flip + gentle +/-2px shake on IDLE (0 new .tspr frames!)
      const elapsed = REFUSE_TOTAL_MS - refuseAnimMs;
      const alt = (Math.floor(elapsed / 160) & 1) !== 0;
      frameIdx = 0;
      bobY = 0;
      leanX = alt ? -2 : 2;
      useFlipOverride = true;
      flipOverride = alt ? !petFlip : petFlip;
    } else if (feedAnimMs > 0) {
      const elapsed = FEED_TOTAL_MS - feedAnimMs;
      const faceDir = petFlip ? -1 : 1;
      if (elapsed < FEED_DROP_MS) {
        frameIdx = 0;
        bobY = 0;
      } else if (elapsed < FEED_BITES_END_MS) {
        const ph = (elapsed - FEED_DROP_MS) % FEED_BITE_PERIOD;
        if (ph < 260) {
          frameIdx = 2;  // WIDE OPEN MOUTH ("啊呜!")
          leanX = faceDir;
          bobY = -1;
          babyMouthOpen = true;
        } else {
          frameIdx = 0;  // Chomp & chew!
          leanX = 0;
          bobY = ph < 380 ? 1 : 0;
        }
      } else {
        frameIdx = 1;
        const fEl = elapsed - FEED_BITES_END_MS;
        bobY = fEl < 320 ? -4 : 0;
        feedHappyFinish = fEl < 450;
      }
    } else if (pet.sleeping) {
      frameIdx = 3;
    } else if (activeAnim === 1) {
      frameIdx = 1;
      bobY = ((Math.floor(animMs / 240) & 1) ? -4 : 0);
    } else {
      frameIdx = 0;
      bobY = ((Math.floor(animMs / 650) & 1) ? -1 : 0);
    }

    const { bMinX, bMaxX, bMinY } = drawPetAtStage(pet.stage, frameIdx, bobY, leanX, babyMouthOpen, flipOverride, useFlipOverride);

    if (refuseAnimMs > 0) {
      dotCanvas.drawText(26, 15, "FULL!", PAL.ACCENT_RED);
      const xx = (bMaxX + 9 < LOGICAL_W - 2) ? (bMaxX + 3) : (bMinX - 8);
      const xy = Math.max(16, bMinY - 2);
      dotCanvas.drawText(xx, xy, "X", PAL.ACCENT_RED);
    }

    if (feedAnimMs > 0) {
      const elapsed = FEED_TOTAL_MS - feedAnimMs;
      let foodX = petFlip ? (bMinX - 13) : (bMaxX + 4);
      if (foodX < 6) foodX = bMaxX + 4;
      if (foodX > 64) foodX = bMinX - 13;
      if (elapsed < FEED_DROP_MS) {
        const foodY = 22 + Math.floor((elapsed * (floorY - 9 - 22)) / FEED_DROP_MS);
        drawFoodItem(feedingFoodId, foodX, foodY, 3, false, 0);
      } else if (elapsed < FEED_BITES_END_MS) {
        const biteIdx = Math.floor((elapsed - FEED_DROP_MS) / FEED_BITE_PERIOD);
        const ph = (elapsed - FEED_DROP_MS) % FEED_BITE_PERIOD;
        const chomped = ph >= 260;
        const portions = 3 - biteIdx - (chomped ? 1 : 0);
        const showCrumbs = chomped && ph < 460;
        const crumbT = showCrumbs ? Math.floor((ph - 260) / 50) : 0;
        drawFoodItem(feedingFoodId, foodX, floorY - 9, portions, showCrumbs, crumbT);
      }
    }
    if (feedHappyFinish) {
      dotCanvas.drawIcon1Bit(bMinX - 8, bMinY - 2, ICONS.spark, 5, 5, PAL.ACCENT_GOLD);
      dotCanvas.drawIcon1Bit(bMaxX + 3, bMinY - 2, ICONS.heart, 7, 6, PAL.ACCENT_PINK);
    }

    if (!pet.sleeping && cleanAnimMs === 0 && refuseAnimMs === 0 && pet.moodHearts() >= 3) {
      const sp = Math.floor(animMs / 420) % 3;
      dotCanvas.drawIcon1Bit(bMinX - 8, bMinY + 4 - sp, ICONS.spark, 5, 5, PAL.ACCENT_GOLD);
      dotCanvas.drawIcon1Bit(bMaxX + 4, bMinY + 8 + sp, ICONS.spark, 5, 5, PAL.ACCENT_CYAN);
    }
    if (cleanAnimMs > 0 && (CLEAN_TOTAL_MS - cleanAnimMs) < CLEAN_FLUSH_MS) {
      // Unhurried 900ms shimmering flush water wave sweeping right -> left!
      const elapsed = CLEAN_TOTAL_MS - cleanAnimMs;
      const waveX = 76 - Math.floor((elapsed * 72) / CLEAN_FLUSH_MS);
      if (67 < waveX - 2) {
        const cnt = Math.min(4, cleanWipedPoops);
        for (let i = 0; i < cnt; i++) {
          dotCanvas.drawIcon1Bit(67, floorY - 7 - i * 9, ICONS.poopA, 8, 6, PAL.POOP_BROWN);
        }
      }
      for (let y = 16; y <= 60; y++) {
        const wb = ((Math.floor(y / 4) + Math.floor(elapsed / 75)) & 1) ? 1 : 0;
        dotCanvas.fillRect(waveX + wb, y, 2, 1, PAL.ACCENT_CYAN);
        if (y % 3 === 0) dotCanvas.setPixel(waveX + 3 + wb, y, PAL.UI_FG);
        if (y % 7 === 0) dotCanvas.fillRect(waveX + 5, y, 2, 2, PAL.ACCENT_CYAN);
      }
    } else if (cleanAnimMs === 0 && pet.poopCount > 0) {
      // Vertical poop stack on right edge with gentle synchronized wiggle-dance!
      const sway = (Math.floor(animMs / 550) & 1) !== 0;
      const bmp = sway ? ICONS.poopB : ICONS.poopA;
      const px = 67 + (sway ? 1 : 0);
      const cnt = Math.min(4, pet.poopCount);
      for (let i = 0; i < cnt; i++) {
        dotCanvas.drawIcon1Bit(px, floorY - 7 - i * 9, bmp, 8, 6, PAL.POOP_BROWN);
      }
      const topY = floorY - 7 - (cnt - 1) * 9;
      dotCanvas.setPixel(69 + (sway ? 1 : 0), topY - 2, PAL.UI_DIM);
      dotCanvas.setPixel(72 - (sway ? 1 : 0), topY - 3, PAL.UI_DIM);
    }
    if (tripleJumpPeak) {
      dotCanvas.drawIcon1Bit(bMinX - 9, bMinY - 3, ICONS.heart, 7, 6, PAL.ACCENT_PINK);
      dotCanvas.drawIcon1Bit(bMaxX + 3, bMinY - 3, ICONS.heart, 7, 6, PAL.ACCENT_PINK);
    }
    if (pet.sick) {
      dotCanvas.drawText(68, 15, "!", PAL.ACCENT_RED);
    } else if (pet.canGraduate() && !pet.sleeping && feedAnimMs === 0 && cleanAnimMs === 0 && refuseAnimMs === 0) {
      const blink = (Math.floor(animMs / 550) & 1) !== 0;
      const col = blink ? PAL.ACCENT_GOLD : PAL.ACCENT_MINT;
      dotCanvas.drawRect(20, 14, 40, 9, col);
      dotCanvas.drawText(25, 15, "TRIP!", col);
    }
  }

  function drawStatsOverlay() {
    const drawBar = (y, label, val, col) => {
      dotCanvas.drawText(4, y, label, PAL.UI_FG);
      dotCanvas.drawRect(32, y, 42, 7, PAL.UI_DIM);
      const fill = Math.floor(val * 38 / 100);
      if (fill > 0) dotCanvas.fillRect(34, y + 2, fill, 3, col);
    };
    drawBar(15, "FOOD", pet.hunger, PAL.ACCENT_GOLD);
    drawBar(23, "MOOD", pet.happiness, PAL.ACCENT_PINK);
    drawBar(31, "CLN ", pet.hygiene, PAL.ACCENT_CYAN);
    drawBar(39, "ENRG", pet.energy, PAL.ACCENT_MINT);

    const isHard = lifecycleMode === 1;
    dotCanvas.drawText(4, 48, `${isHard ? "HARD" : "COZY"} G${generation % 100}`, isHard ? PAL.ACCENT_RED : PAL.ACCENT_MINT);
    if (pet.canGraduate() && !pet.sleeping && evolveAnimMs === 0) {
      dotCanvas.drawText(50, 48, "GRAD", PAL.ACCENT_GOLD);
    } else {
      dotCanvas.drawText(50, 48, "SET>", PAL.ACCENT_CYAN);
    }

    if (packs.length > 1) {
      const label = `<${activePack().name.slice(0, 6)} ${activePackIdx + 1}/${packs.length}>`;
      dotCanvas.drawText(4, 57, label, PAL.ACCENT_CYAN);
    } else {
      dotCanvas.drawText(4, 57, `STP:${pet.totalSteps % 99999}`, PAL.UI_DIM);
    }
  }

  function drawSettings() {
    const hStr = String(editHour % 24).padStart(2, "0");
    const mStr = String(editMinute % 60).padStart(2, "0");
    const tzH = Math.trunc(editTzMin / 60);
    const tzStr = (tzH >= 0 ? "+" : "-") + String(Math.abs(tzH)).padStart(2, "0");

    dotCanvas.drawText(4, 15, `HR  <${hStr}>`, PAL.ACCENT_CYAN);
    dotCanvas.drawText(4, 25, `MN  <${mStr}>`, PAL.ACCENT_CYAN);
    dotCanvas.drawText(4, 35, `TZ <${tzStr}>`, PAL.ACCENT_GOLD);

    const isHard = lifecycleMode === 1;
    dotCanvas.drawText(4, 45, isHard ? "HARD" : "COZY", isHard ? PAL.ACCENT_RED : PAL.ACCENT_MINT);
    const volCols = [PAL.UI_DIM, PAL.ACCENT_CYAN, PAL.ACCENT_MINT, PAL.ACCENT_GOLD, PAL.ACCENT_PINK];
    dotCanvas.drawText(42, 45, `VOL:${synth.volumeLevel}`, volCols[synth.volumeLevel] || PAL.ACCENT_GOLD);

    if (!setupDone) {
      dotCanvas.drawRect(14, 54, 52, 10, PAL.ACCENT_MINT);
      dotCanvas.drawText(20, 56, "START!", PAL.ACCENT_MINT);
    } else {
      dotCanvas.drawRect(4, 54, 36, 10, PAL.ACCENT_MINT);
      dotCanvas.drawText(10, 56, "SAVE", PAL.ACCENT_MINT);
      dotCanvas.drawRect(44, 54, 32, 10, PAL.ACCENT_CYAN);
      dotCanvas.drawText(50, 56, "AP>", PAL.ACCENT_CYAN);
    }
  }

  function drawWifiSync() {
    const pulse = Math.floor(animMs / 350) % 3;
    dotCanvas.drawText(4, 15, "WIFI AP ON", PAL.ACCENT_MINT);
    dotCanvas.fillRect(70, 19, 2, 2, PAL.ACCENT_CYAN);
    if (pulse >= 1) dotCanvas.drawHLine(68, 17, 6, PAL.ACCENT_CYAN);
    if (pulse >= 2) dotCanvas.drawHLine(66, 15, 10, PAL.ACCENT_GOLD);

    dotCanvas.drawText(4, 25, "ID:MOCHI-AP", PAL.UI_FG);
    dotCanvas.drawText(4, 34, "192.168.4.1", PAL.ACCENT_GOLD);

    if (wifiRxFlashMs > 0) {
      if (wifiFlashDeleted) {
        dotCanvas.drawText(4, 44, "PET REMOVED", PAL.ACCENT_RED);
      } else {
        dotCanvas.drawText(4, 44, "PET ADDED!", PAL.ACCENT_PINK);
      }
    } else {
      dotCanvas.drawText(4, 44, `PETS:${packs.length} WAIT`, PAL.ACCENT_CYAN);
    }

    dotCanvas.drawRect(10, 54, 60, 10, PAL.ACCENT_RED);
    dotCanvas.drawText(16, 56, "EXIT AP", PAL.ACCENT_RED);
  }

  function drawGraduation() {
    const floorY = 61;

    const drawPack = (px, py) => {
      dotCanvas.fillRect(px + 1, py, 5, 6, PAL.POOP_BROWN);
      dotCanvas.fillRect(px + 2, py + 1, 3, 2, PAL.ACCENT_GOLD);
      dotCanvas.drawHLine(px, py + 2, 7, PAL.UI_FG);
      dotCanvas.setPixel(px + 3, py - 1, PAL.ACCENT_GOLD);
    };

    const savedX = petX, savedFlip = petFlip;
    petX = 24;
    petFlip = false;

    if (gradPhase === 0) {
      const blink = (Math.floor(animMs / 450) & 1) !== 0;
      dotCanvas.drawText(16, 14, "BYE BYE!", PAL.ACCENT_GOLD);
      dotCanvas.drawHLine(6, 52, LOGICAL_W - 12, PAL.FLOOR, 2);
      const b = drawPetAtStage(pet.stage, 1, blink ? -9 : -7, 0, false);
      drawPack(b.bMaxX + 2, 45);
      dotCanvas.drawIcon1Bit(b.bMinX - 9, b.bMinY + (blink ? -2 : 0), ICONS.heart, 7, 6, PAL.ACCENT_PINK);
      dotCanvas.drawIcon1Bit(b.bMaxX + 3, b.bMinY - 2, ICONS.spark, 5, 5, PAL.ACCENT_CYAN);
      const boxCol = blink ? PAL.ACCENT_MINT : PAL.ACCENT_CYAN;
      dotCanvas.drawRect(12, 55, 56, 9, boxCol);
      dotCanvas.drawText(16, 56, "TAP SEND", boxCol);
    } else {
      dotCanvas.drawHLine(6, floorY, LOGICAL_W - 12, PAL.FLOOR, 2);
      const elapsed = Math.max(0, GRAD_DEPART_MS - gradAnimMs);
      if (elapsed < 900) {
        dotCanvas.drawText(16, 14, "SEE YOU!", PAL.ACCENT_PINK);
        const hop = (Math.floor(elapsed / 220) & 1) ? -3 : 0;
        const b = drawPetAtStage(pet.stage, 1, hop, 0, false);
        drawPack(b.bMaxX + 2, floorY - 12 + hop);
        if (elapsed >= 550) {
          drawEggSprite(0);
          dotCanvas.drawIcon1Bit(25, 36, ICONS.spark, 5, 5, PAL.ACCENT_GOLD);
        }
        dotCanvas.drawIcon1Bit(14, 24, ICONS.heart, 7, 6, PAL.ACCENT_PINK);
        dotCanvas.drawIcon1Bit(60, 24, ICONS.heart, 7, 6, PAL.ACCENT_PINK);
      } else if (elapsed < 2700) {
        dotCanvas.drawText(16, 14, "SEE YOU!", PAL.ACCENT_GOLD);
        drawEggSprite(0);
        const walkT = elapsed - 900;
        const xOff = Math.floor((walkT * 62) / 1800);
        const stepBob = (Math.floor(walkT / 160) & 1) ? -2 : 0;
        const b = drawPetAtStage(pet.stage, 1, stepBob, xOff, false);
        if (b.bMaxX + 2 < LOGICAL_W - 6) {
          drawPack(b.bMaxX + 2, floorY - 12 + stepBob);
        }
        if (xOff > 12 && xOff < 50) {
          dotCanvas.drawIcon1Bit(24 + xOff - 6, 36 + stepBob, ICONS.spark, 5, 5, PAL.ACCENT_CYAN);
        }
      } else {
        dotCanvas.drawText(16, 15, "NEW EGG!", PAL.ACCENT_MINT);
        const wob = (Math.floor(elapsed / 220) & 1) ? 1 : -1;
        drawEggSprite(wob);
        dotCanvas.drawIcon1Bit(22, 34, ICONS.spark, 5, 5, PAL.ACCENT_GOLD);
        dotCanvas.drawIcon1Bit(54, 34, ICONS.spark, 5, 5, PAL.ACCENT_PINK);
      }
    }

    petX = savedX;
    petFlip = savedFlip;
  }

  function drawGridMenuChrome(title, page, pageCount) {
    dotCanvas.drawText(4, 14, title, PAL.ACCENT_GOLD);
    const pStr = `${page + 1}/${Math.max(1, pageCount)}`;
    const pw = pStr.length * 6 - 1;
    dotCanvas.drawText(LOGICAL_W - 4 - pw, 14, pStr, pageCount > 1 ? PAL.ACCENT_CYAN : PAL.UI_DIM);
    dotCanvas.drawHLine(4, 65, LOGICAL_W - 8, PAL.UI_DIM, 2);

    const navCol = pageCount > 1 ? PAL.ACCENT_CYAN : PAL.UI_DIM;
    dotCanvas.drawRect(4, 67, 18, 11, navCol);
    dotCanvas.drawText(10, 69, "<", navCol);
    dotCanvas.drawRect(25, 67, 30, 11, PAL.UI_FG);
    dotCanvas.drawText(28, 69, "BACK", PAL.UI_FG);
    dotCanvas.drawRect(58, 67, 18, 11, navCol);
    dotCanvas.drawText(64, 69, ">", navCol);
  }

  function drawFoodMenu() {
    const pages = Math.max(1, Math.ceil(FOOD_CATALOG.length / 4));
    if (foodPage >= pages) foodPage = 0;
    drawGridMenuChrome("FOOD", foodPage, pages);
    const cellX = [4, 41, 4, 41];
    const cellY = [22, 22, 44, 44];
    for (let slot = 0; slot < 4; slot++) {
      const cx = cellX[slot], cy = cellY[slot];
      const idx = foodPage * 4 + slot;
      if (idx < FOOD_CATALOG.length) {
        const item = FOOD_CATALOG[idx];
        const isSnack = item.category === "snack";
        dotCanvas.drawRect(cx, cy, 35, 20, isSnack ? PAL.ACCENT_PINK : PAL.ACCENT_GOLD);
        drawFoodItem(item.id, cx + 13, cy + 2, 3, false, 0);
        const tw = item.label.length * 6 - 1;
        dotCanvas.drawText(cx + Math.floor((35 - tw) / 2), cy + 11, item.label, isSnack ? PAL.ACCENT_PINK : PAL.ACCENT_GOLD);
      } else {
        dotCanvas.drawRect(cx, cy, 35, 20, PAL.UI_DIM);
        dotCanvas.drawText(cx + 9, cy + 7, "---", PAL.UI_DIM);
      }
    }
  }

  function drawGameMenu() {
    const pages = Math.max(1, Math.ceil(GAME_CATALOG.length / 4));
    if (gamePage >= pages) gamePage = 0;
    drawGridMenuChrome("GAME", gamePage, pages);
    const cellX = [4, 41, 4, 41];
    const cellY = [22, 22, 44, 44];
    for (let slot = 0; slot < 4; slot++) {
      const cx = cellX[slot], cy = cellY[slot];
      const idx = gamePage * 4 + slot;
      if (idx < GAME_CATALOG.length && GAME_CATALOG[idx].enabled) {
        const item = GAME_CATALOG[idx];
        dotCanvas.drawRect(cx, cy, 35, 20, PAL.ACCENT_MINT);
        dotCanvas.drawIcon1Bit(cx + 13, cy + 2, ICONS.game, 8, 7, PAL.ACCENT_MINT);
        const tw = item.label.length * 6 - 1;
        dotCanvas.drawText(cx + Math.floor((35 - tw) / 2), cy + 11, item.label, PAL.ACCENT_MINT);
      } else {
        dotCanvas.drawRect(cx, cy, 35, 20, PAL.UI_DIM);
        dotCanvas.drawText(cx + 6, cy + 7, "SOON", PAL.UI_DIM);
      }
    }
  }

  function drawMiniGame() {
    dotCanvas.drawText(16, 16, "L OR R ?", PAL.ACCENT_GOLD);
    const pack = activePack();
    const frame = pack.frames[(mgFeedback > 0 ? 1 : 0) % pack.frames.length];
    dotCanvas.drawSprite(24, 27, frame, pack.width, pack.height, PAL.SPRITE_BASE, petFlip);
    if (mgFeedback > 0) dotCanvas.drawText(28, 57, "NICE!", PAL.ACCENT_MINT);
    else if (mgFeedback < 0) dotCanvas.drawText(28, 57, "MISS!", PAL.ACCENT_RED);
    else {
      dotCanvas.drawText(8, 57, "< L", PAL.ACCENT_CYAN);
      dotCanvas.drawText(54, 57, "R >", PAL.ACCENT_PINK);
    }
  }

  // =========================================================================
  // 7. Input Handling (Touch, Side Buttons, Shake, Time Warp)
  // =========================================================================
  function wakeIfSleeping() {
    idleScreenMs = 0;
    if (!displayOn) {
      displayOn = true;
      document.getElementById("sleepOverlay").classList.remove("on");
      toast("AMOLED 屏幕已唤醒（防误触拦截首次点击）");
      return true;
    }
    return false;
  }

  function handleTouchLogical(lx, ly) {
    if (wakeIfSleeping()) return;

    if (scene === 5) {
      if (gradPhase === 0) {
        if (ly >= TOP_BAR_H && ly < BOTTOM_BAR_Y) {
          if (!pet.canGraduate() || pet.sleeping) {
            scene = 0;
            synth.play("Alert");
            toast("宠物当前入睡或生病，先返回主房间哦");
            return;
          }
          gradPhase = 1;
          gradAnimMs = GRAD_DEPART_MS;
          idleScreenMs = 0;
          synth.play("EvolveFanfare");
          toast(`挥手道别！${activePack().name} 放下新蛋，背着小行囊开心出发啦～`);
        } else if (ly >= BOTTOM_BAR_Y) {
          scene = 0;
          synth.play("Beep");
          toast("先再多陪它一会儿吧～随时点顶部 TRIP! 都能送别");
        }
      }
      return;
    }

    if (scene === 4) {
      if (ly >= 52) exitWifiPortal();
      return;
    }

    if (scene === 3) {
      if (ly >= 14 && ly <= 23) {
        editHour = (editHour + (lx < 42 ? 23 : 1)) % 24;
        synth.play("Beep");
        return;
      }
      if (ly >= 24 && ly <= 33) {
        const delta = lx < 26 ? -5 : (lx < 42 ? -1 : (lx < 58 ? 1 : 5));
        editMinute = (editMinute + delta + 60) % 60;
        synth.play("Beep");
        return;
      }
      if (ly >= 34 && ly <= 43) {
        let nextTz = editTzMin + (lx < 42 ? -60 : 60);
        if (nextTz < -720) nextTz = 840;
        if (nextTz > 840) nextTz = -720;
        editTzMin = nextTz;
        synth.play("Beep");
        return;
      }
      if (ly >= 44 && ly <= 53) {
        if (lx < 42) {
          setLifecycleMode(lifecycleMode === 0 ? 1 : 0);
        } else {
          const nextLv = (synth.volumeLevel + 1) % 5;
          synth.setVolumeLevel(nextLv);
          document.getElementById("btnAudio").textContent = nextLv === 0 ? "音量：静音" : `音量：${nextLv}/4`;
          if (nextLv > 0) synth.play("Beep");
          saveNow();
        }
        return;
      }
      if (ly >= 54) {
        if (setupDone && lx >= 44) enterWifiPortal();
        else completeSetup();
        return;
      }
      return;
    }

    if (scene === 1) {
      if (ly < TOP_BAR_H) {
        openSettings();
        return;
      }
      if (ly >= 47 && ly <= 55) {
        if (lx >= 44) {
          if (pet.canGraduate() && !pet.sleeping && evolveAnimMs === 0) beginGraduationFarewell();
          else openSettings();
          return;
        }
        setLifecycleMode(lifecycleMode === 0 ? 1 : 0);
        return;
      }
      if (ly >= 56 && ly < BOTTOM_BAR_Y && packs.length > 1) {
        const next = (activePackIdx + (lx < LOGICAL_W / 2 ? packs.length - 1 : 1)) % packs.length;
        selectPetByIndex(next);
        return;
      }
      scene = 0;
      synth.play("Beep");
      return;
    }

    if (scene === 6 || scene === 7) {
      const isFood = scene === 6;
      const pages = isFood
        ? Math.max(1, Math.ceil(FOOD_CATALOG.length / 4))
        : Math.max(1, Math.ceil(GAME_CATALOG.length / 4));
      if (ly < TOP_BAR_H) {
        scene = 0;
        synth.play("Beep");
        return;
      }
      if (ly >= 65) {
        if (lx < 23) {
          if (pages > 1) {
            if (isFood) foodPage = (foodPage + pages - 1) % pages;
            else gamePage = (gamePage + pages - 1) % pages;
          }
          synth.play("Beep");
        } else if (lx > 56) {
          if (pages > 1) {
            if (isFood) foodPage = (foodPage + 1) % pages;
            else gamePage = (gamePage + 1) % pages;
          }
          synth.play("Beep");
        } else {
          scene = 0;
          synth.play("Beep");
        }
        return;
      }
      if (ly >= 22 && ly <= 63) {
        const col = lx >= 40 ? 1 : 0;
        const row = ly >= 43 ? 1 : 0;
        const page = isFood ? foodPage : gamePage;
        const idx = page * 4 + row * 2 + col;
        if (isFood) {
          if (idx >= FOOD_CATALOG.length) { synth.play("Beep"); return; }
          const item = FOOD_CATALOG[idx];
          const res = pet.feedItem(item);
          scene = 0;
          if (res === "accepted") {
            startFeedCeremony(item.id);
            const parts = [`饥饿 +${item.hungerGain}`, `心情 +${item.happyGain}`];
            if (item.energyGain > 0) parts.push(`精力 +${item.energyGain}`);
            toast(`投喂 ${item.cn}！宠物张嘴连吃 3 口（${parts.join("，")}）`);
            saveNow();
          } else if (res === "refused_full") {
            startRefuseCeremony();
            toast(item.category === "meal"
              ? `${activePack().name} 已经吃饱啦，摇头拒绝了 ${item.cn}！（可试试右侧甜品）`
              : `${activePack().name} 吃得超饱又超开心，摇头拒绝了 ${item.cn}！`);
          } else {
            synth.play("Alert");
          }
        } else {
          if (idx >= GAME_CATALOG.length || !GAME_CATALOG[idx].enabled) {
            synth.play("Beep");
            toast("该小游戏槽位预留扩展中（SOON）");
            return;
          }
          if (evolveAnimMs === 0 && pet.stage > 0 && !pet.isAngel() && !pet.sleeping && pet.energy >= 10) {
            scene = 2; mgRound = 0; mgWins = 0; mgFeedback = 0; synth.play("Beep");
            toast("猜左右小游戏：点击屏幕左半边或右半边，5 局 3 胜！");
          } else {
            scene = 0;
            synth.play("Alert");
            toast("宠物当前正在睡觉或精力不足，无法开始小游戏");
          }
        }
      }
      return;
    }

    if (scene === 2) {
      if (ly >= BOTTOM_BAR_Y) {
        scene = 0;
        synth.play("Beep");
        return;
      }
      if (pet.sleeping || pet.isAngel() || pet.stage === 0) {
        scene = 0;
        synth.play("Alert");
        return;
      }
      const choseRight = lx >= LOGICAL_W / 2;
      const petRight = ((Math.floor(animMs / 13) + mgRound) & 1) !== 0;
      petFlip = petRight;
      if (choseRight === petRight) {
        mgWins++;
        mgFeedback = 1;
        synth.play("Happy");
      } else {
        mgFeedback = -1;
        synth.play("Alert");
      }
      mgFeedbackMs = 700;
      mgRound++;
      if (mgRound >= 5) {
        if (mgWins >= 3 && pet.playWin()) {
          activeAnim = 1;
          actionTimerMs = 2000;
          toast(`猜左右小游戏胜利 (${mgWins}/5)！心情 +18`);
          saveNow();
        } else {
          toast(`猜左右结束 (${mgWins}/5)，再试一次吧！`);
        }
        scene = 0;
      }
      return;
    }

    // MainRoom top bar -> StatsOverlay
    if (ly < TOP_BAR_H) {
      scene = 1;
      synth.play("Beep");
      toast(packs.length > 1 ? "状态页：点底部 < PET > 左右切换宠物，点其他区域返回" : "状态页：点击任意处返回主房间");
      return;
    }

    // MainRoom bottom 5 slots
    if (ly >= BOTTOM_BAR_Y) {
      const slot = Math.min(4, Math.max(0, Math.floor(lx / 16)));
      if (slot === 0) {
        if (evolveAnimMs === 0 && pet.stage > 0 && !pet.isAngel() && !pet.sleeping) {
          scene = 6;
          synth.play("Beep");
          toast("食物菜单（左列主食：饭团/鸡腿 · 右列甜品：饮料/蛋糕，支持翻页扩展）");
        } else {
          synth.play("Alert");
          toast(evolveAnimMs > 0 ? "正在进化中，稍等一下哦！" : (pet.stage === 0 ? "蛋还不能吃东西哦，先摇一摇孵出来！" : "宠物正在睡觉，不能喂食"));
        }
      } else if (slot === 1) {
        if (evolveAnimMs > 0) {
          synth.play("Alert");
          toast("正在进化中，稍等一下哦！");
        } else if (pet.sick) {
          pet.heal(); clearCeremonies(); activeAnim = 1; actionTimerMs = 1600; synth.play("Happy");
          toast("已打针治疗：恢复健康！"); saveNow();
        } else {
          const poopsBefore = pet.poopCount;
          if (pet.clean()) {
            startCleanCeremony(poopsBefore);
            toast("先哗啦冲走便便 -> 冲完后宠物开心连跳 3 下！（清洁 100%，心情 +8）"); saveNow();
          } else if (pet.sleeping) {
            synth.play("Alert");
            toast("宠物正在睡觉，等它醒来再冲大便哦");
          } else {
            synth.play("Beep");
            toast("当前没有便便，不需要冲水啦");
          }
        }
      } else if (slot === 2) {
        if (evolveAnimMs === 0 && pet.stage > 0 && !pet.isAngel() && !pet.sleeping && pet.energy >= 10) {
          scene = 7;
          synth.play("Beep");
          toast("小游戏菜单（内置：猜左右 L/R，其余槽位支持后续扩展与翻页）");
        } else {
          synth.play("Alert");
          toast(evolveAnimMs > 0 ? "正在进化中，稍等一下哦！" : (pet.stage === 0 ? "先孵出宠物再玩小游戏！" : "精力不足或正在睡觉"));
        }
      } else if (slot === 3) {
        if (evolveAnimMs > 0) {
          synth.play("Alert");
          toast("正在进化中，稍等一下哦！");
        } else if (pet.toggleSleep()) {
          clearCeremonies();
          activeAnim = pet.sleeping ? 3 : 0;
          actionTimerMs = 0;
          synth.play("Beep");
          toast(pet.sleeping ? "已关灯哄睡（精力快速恢复中）" : "已开灯唤醒宠物");
          saveNow();
        } else {
          synth.play("Alert");
        }
      } else if (slot === 4) {
        applyTheme((blitter.theme + 1) % 3);
        synth.play("Beep");
        toast(`点阵主题切换为：${THEME_NAMES[blitter.theme]}`);
        saveNow();
      }
      return;
    }

    // Center room tap: Angel -> adopt new egg; TRIP! banner -> Graduation farewell; direct poop tap -> clean; Egg -> hatch; Pet -> pet!
    if (pet.isAngel()) {
      adoptEggAfterAngel();
      return;
    }
    if (evolveAnimMs > 0) return;
    if (pet.canGraduate() && !pet.sleeping && !hasActiveCeremony() && ly >= TOP_BAR_H && ly <= 23) {
      beginGraduationFarewell();
      return;
    }
    if (pet.poopCount > 0 && lx >= 58 && ly >= 20 && ly < BOTTOM_BAR_Y) {
      const poopsBefore = pet.poopCount;
      if (pet.clean()) {
        startCleanCeremony(poopsBefore);
        toast("先哗啦冲走便便 -> 冲完后宠物开心连跳 3 下！（清洁 100%，心情 +8）");
        saveNow();
      } else if (pet.sleeping) {
        synth.play("Alert");
        toast("宠物正在睡觉，等它醒来再冲大便哦");
      }
      return;
    }
    if (pet.stage === 0) {
      const prev = pet.stage;
      pet.onShake();
      if (pet.stage !== prev) {
        startEvolutionCeremony(prev);
        toast(`滴-滴-滴！${activePack().name} 正在破壳孵化！`);
      } else {
        synth.play("Beep");
        const left = Math.max(1, Math.ceil((300 - pet.ageSec) / 60));
        toast(`蛋晃动了一下！再点或摇 ${left} 次即可孵化`);
      }
      saveNow();
    } else if (!pet.sleeping && !hasActiveCeremony()) {
      pet.onShake();
      activeAnim = 1; actionTimerMs = 1600; synth.play("Happy");
      toast(`摸了摸 ${activePack().name}，心情 +6`);
      saveNow();
    }
  }

  function triggerShake() {
    const wrap = document.getElementById("deviceWrap");
    wrap.classList.remove("shaking");
    void wrap.offsetWidth;
    wrap.classList.add("shaking");
    idleScreenMs = 0;
    if (!displayOn) {
      displayOn = true;
      document.getElementById("sleepOverlay").classList.remove("on");
    }
    if (scene !== 0 || hasActiveCeremony()) return;
    const prev = pet.stage;
    if (pet.onShake()) {
      if (pet.stage !== prev) {
        startEvolutionCeremony(prev);
        toast(`滴-滴-滴！QMI8658 摇晃触发 ${activePack().name} 破壳进化！`);
      } else {
        activeAnim = 1; actionTimerMs = 1600;
        synth.play("Happy");
        if (pet.stage === 0) toast(`摇晃孵蛋中（进度 ${Math.min(5, Math.floor(pet.ageSec / 60))}/5）`);
        else toast("QMI8658 摇晃互动：开心跳起，心情 +6");
      }
      saveNow();
    }
  }

  function ensureScreenAwake() {
    idleScreenMs = 0;
    if (!displayOn) {
      displayOn = true;
      document.getElementById("sleepOverlay").classList.remove("on");
    }
  }

  function formatTz(mins) {
    const sign = mins >= 0 ? "+" : "-";
    const abs = Math.abs(mins);
    const h = Math.floor(abs / 60), m = abs % 60;
    return m ? `UTC${sign}${h}:${String(m).padStart(2, "0")}` : `UTC${sign}${h}`;
  }

  function enforceSceneGuards() {
    if (scene === 5 && gradPhase === 0 && (!pet.canGraduate() || pet.sleeping)) {
      scene = 0;
    } else if ((scene === 6 || scene === 7 || scene === 2) && (pet.sleeping || pet.isAngel() || pet.stage === 0)) {
      scene = 0;
    }
  }

  function warpMinutes(mins, label) {
    if (scene === 5 && gradPhase === 1) return;
    simEpoch += mins * 60;
    simHourMinOffsetMin += mins;
    const clk = getClock();
    const isDndNight = clk.hour >= 22 || clk.hour < 7;
    const prevStage = pet.stage;
    const adv = pet.advanceTime(simEpoch, clk.hour, clk.minute, lifecycleMode);
    if (adv.becameAngel) {
      angelCount++;
      clearCeremonies();
      gradPhase = 0;
      gradAnimMs = 0;
      album.unshift({
        gen: generation,
        name: activePack().name,
        branch: BRANCH_NAMES[pet.branch] || "幼年/成长",
        hours: Math.floor(pet.ageSec / 3600),
        outcome: "小天使"
      });
      if (album.length > 8) album.pop();
      scene = 0;
      if (!isDndNight) { ensureScreenAwake(); synth.play("Alert"); }
      toast("硬核模式：宠物健康归零化作小天使飞升了，点屏幕中央领养下一代新蛋");
    } else if (adv.evolved && !isDndNight) {
      startEvolutionCeremony(prevStage);
      toast(`滴-滴-滴！时间快进 ${label} -> 正在进化为 ${STAGES[pet.stage]}（${BRANCH_NAMES[pet.branch]}）！`);
    } else if (pet.canGraduate() && !gradNoticed && !isDndNight) {
      gradNoticed = true;
      ensureScreenAwake();
      synth.play("Happy");
      toast(`🎉 ${activePack().name} 成年满 5 天背好行囊准备出发啦！点屏幕顶部「TRIP!」或右侧按钮去送别它吧`);
    } else if (adv.attentionEvent && !isDndNight) {
      ensureScreenAwake();
      if (lastAlertEpoch === 0 || simEpoch >= lastAlertEpoch + 900) {
        lastAlertEpoch = simEpoch;
        synth.play("Alert");
      }
      toast(`白天重要事件自动亮屏提醒（便便/生病/饥饿告警），快照顾一下宠物吧！`);
    } else {
      if (!isDndNight) synth.play("Beep");
      let hint = "";
      if (isDndNight) hint = " · 22:00~07:00 夜间勿扰中（静音不亮屏，进化顺延至早晨）";
      else if (pet.stage === 1) hint = ` · 距成长还剩 ${Math.max(1, Math.ceil((12*3600 - pet.ageSec)/3600))}h`;
      else if (pet.stage === 2) hint = ` · 距成年还剩 ${Math.max(1, Math.ceil((48*3600 - pet.ageSec)/3600))}h`;
      else if (pet.canGraduate()) hint = " · 已解锁毕业留蛋！";
      toast(`时间快进 ${label}（累计 ${(pet.ageSec/3600).toFixed(1)}h${hint}）`);
    }
    enforceSceneGuards();
    saveNow();
  }

  // =========================================================================
  // 8. Inspector UI Sync & Event Binding
  // =========================================================================
  function renderInspectorUI() {
    const clk = getClock();
    const isDndNow = clk.hour >= 22 || clk.hour < 7;
    document.getElementById("rtcLabel").textContent =
      `${String(clk.hour).padStart(2, "0")}:${String(clk.minute).padStart(2, "0")} ${formatTz(tzOffsetMin)}`;
    document.getElementById("btnDndHint").textContent = isDndNow ? "🌙 当前夜间勿扰中" : "☀ 白天自动亮屏开启";
    document.getElementById("ageLabel").textContent =
      `${(pet.ageSec / 3600).toFixed(1)}h · ${BRANCH_NAMES[pet.branch]}`;
    document.getElementById("stGen").textContent = `G${generation}`;
    document.getElementById("stStage").textContent = STAGES[pet.stage] + (pet.sleeping ? "·睡" : "");
    document.getElementById("stMode").textContent = lifecycleMode === 1 ? "HARD" : "COZY";
    document.getElementById("stHunger").textContent = pet.hunger;
    document.getElementById("stHappy").textContent = pet.happiness;
    document.getElementById("stHealth").textContent = pet.health;

    document.getElementById("btnModeCozy").className = "mode-btn" + (lifecycleMode === 0 ? " active-cozy" : "");
    document.getElementById("btnModeHard").className = "mode-btn" + (lifecycleMode === 1 ? " active-hard" : "");
    document.getElementById("btnGraduate").textContent = pet.canGraduate() ? "欢送毕业留蛋 ✨" : "毕业留蛋 (满5天)";

    // Sync 4-stage evolution stepper
    document.querySelectorAll("#evoStepper .evo-step").forEach(el => {
      const st = Number(el.dataset.st);
      el.classList.remove("done", "now");
      if (pet.stage > st) el.classList.add("done");
      else if (pet.stage === st) el.classList.add("now");
    });

    // Pet list & SoftAP toggle indicator
    document.getElementById("petCountTag").textContent = `${packs.length} 只宠物`;
    const apBtn = document.getElementById("btnToggleAp");
    apBtn.textContent = wifiPortalOn ? "关闭热点 (省电)" : "开启热点 MOCHI-AP";
    apBtn.style.color = wifiPortalOn ? "#ff909b" : "var(--cyan)";
    apBtn.style.borderColor = wifiPortalOn ? "rgba(255,86,102,0.45)" : "rgba(82,232,242,0.45)";
    const listEl = document.getElementById("petList");
    listEl.innerHTML = "";
    let extBytes = 0;
    packs.forEach((pk, idx) => {
      if (!pk.builtIn) extBytes += pk.byteSize;
      const row = document.createElement("div");
      row.className = "pet-row" + (idx === activePackIdx ? " active" : "");
      row.innerHTML = `
        <div class="pet-meta">
          <div class="pet-name">${pk.name} <span style="color:#6d7b93;font-weight:400">(${pk.id})</span></div>
          <div class="pet-desc">${pk.builtIn ? "固件内置保底 · Flash ota_0" : `LittleFS /pets/${pk.id}.tspr`} · ${pk.width}×${pk.height} · ${pk.frames.length}帧 · ${(pk.byteSize/1024).toFixed(1)}KB</div>
        </div>
        <div class="pet-actions"></div>
      `;
      const act = row.querySelector(".pet-actions");
      const selBtn = document.createElement("button");
      selBtn.className = "mini-btn" + (idx === activePackIdx ? " active-tag" : "");
      selBtn.textContent = idx === activePackIdx ? "当前使用" : "切换";
      if (idx !== activePackIdx) selBtn.onclick = () => selectPetByIndex(idx);
      act.appendChild(selBtn);
      if (!pk.builtIn) {
        const delBtn = document.createElement("button");
        delBtn.className = "mini-btn";
        delBtn.style.color = "#ff909b";
        delBtn.style.borderColor = "rgba(255, 86, 102, 0.35)";
        delBtn.textContent = "删除";
        delBtn.onclick = () => removePack(pk.id);
        act.appendChild(delBtn);
      }
      listEl.appendChild(row);
    });

    // Update beam buttons disabled/label state
    const hasShiba = packs.some(p => p.id === "shiba");
    const hasBunny = packs.some(p => p.id === "bunny");
    document.getElementById("btnBeamPoyo").textContent = hasShiba ? "覆盖更新 SHIBA 柴犬 (12帧)" : "无线下发 SHIBA 柴犬 (12帧)";
    document.getElementById("btnBeamRex").textContent = hasBunny ? "覆盖更新 BUNNY 草莓兔 (12帧)" : "无线下发 BUNNY 草莓兔 (12帧)";

    // LittleFS partition bar
    const kb = (extBytes / 1024).toFixed(1);
    document.getElementById("littlefsUsage").textContent = `${kb} KB / 9,875 KB`;
    const pct = Math.min(100, Math.max(extBytes > 0 ? 1.5 : 0, (extBytes / (9875 * 1024)) * 100));
    document.getElementById("petsUsedBar").style.width = `${pct}%`;

    // NVS Dual-slot info + Hall of Fame album
    document.getElementById("nvsBox").innerHTML =
      `活动槽位：<strong>NVS slot${activeSaveSlot}</strong> (seq #${saveSeq}) · CRC32: <strong>0x${lastCrcHex}</strong><br>` +
      `物种 ID：<strong>"${activePack().id}"</strong> · 模式：<strong>${lifecycleMode === 1 ? "HARD 硬核" : "COZY 温馨"}</strong> · 第 <strong>${generation}</strong> 代 (毕业 ${graduatedCount} / 天使 ${angelCount})`;

    const albumEl = document.getElementById("albumList");
    albumEl.innerHTML = "";
    album.forEach(item => {
      const chip = document.createElement("div");
      chip.className = "album-chip";
      chip.innerHTML = `<strong>G${item.gen} ${item.name}</strong> · ${item.branch} · ${item.hours}h · ${item.outcome}`;
      albumEl.appendChild(chip);
    });
  }

  // Screen click & hover coordinate mapping
  const screenGlass = document.getElementById("screenGlass");
  const rippleEl = document.getElementById("touchRipple");

  screenGlass.addEventListener("pointerdown", (e) => {
    const rect = canvasEl.getBoundingClientRect();
    const px = Math.floor(((e.clientX - rect.left) / rect.width) * PHYS_W);
    const py = Math.floor(((e.clientY - rect.top) / rect.height) * PHYS_H);
    const lx = Math.floor(px / DOT_SCALE);
    const ly = Math.floor(py / DOT_SCALE);
    rippleEl.style.left = `${e.clientX - rect.left}px`;
    rippleEl.style.top = `${e.clientY - rect.top}px`;
    rippleEl.classList.remove("pop");
    void rippleEl.offsetWidth;
    rippleEl.classList.add("pop");
    handleTouchLogical(lx, ly);
    renderInspectorUI();
  });

  screenGlass.addEventListener("pointermove", (e) => {
    const rect = canvasEl.getBoundingClientRect();
    const lx = Math.min(79, Math.max(0, Math.floor(((e.clientX - rect.left) / rect.width) * LOGICAL_W)));
    const ly = Math.min(79, Math.max(0, Math.floor(((e.clientY - rect.top) / rect.height) * LOGICAL_H)));
    document.getElementById("stCoord").textContent = `${lx},${ly}`;
  });

  // Bottom quick-slot legends also click the corresponding touch zone
  document.querySelectorAll(".slot-chip").forEach(el => {
    el.addEventListener("click", () => {
      const slot = Number(el.dataset.slot);
      if (scene !== 0) scene = 0;
      handleTouchLogical(slot * 16 + 8, 72);
      renderInspectorUI();
    });
  });

  // Physical side buttons
  document.getElementById("btnUser").addEventListener("click", () => {
    if (wakeIfSleeping()) return;
    applyTheme((blitter.theme + 1) % 3);
    synth.play("Beep");
    toast(`GPIO18 USER 键：切换主题 -> ${THEME_NAMES[blitter.theme]}`);
    saveNow();
  });
  document.getElementById("btnBoot").addEventListener("click", () => {
    if (wakeIfSleeping()) return;
    if (scene === 6 || scene === 7) {
      scene = 0;
      synth.play("Beep");
      toast("返回主房间");
      return;
    }
    scene = scene === 1 ? 0 : 1;
    synth.play("Beep");
    toast(scene === 1 ? "GPIO0 BOOT 键：打开状态与选宠物页" : "返回主房间");
  });
  document.getElementById("btnPwr").addEventListener("click", () => {
    displayOn = !displayOn;
    idleScreenMs = 0;
    document.getElementById("sleepOverlay").classList.toggle("on", !displayOn);
    toast(displayOn ? "PWR 键：AMOLED 屏幕已点亮" : "PWR 键：AMOLED 面板已下电（息屏省电）");
  });

  // Sensor & Time controls
  document.getElementById("btnShake").addEventListener("click", triggerShake);
  const btnEmbedShake = document.getElementById("btnEmbedShake");
  if (btnEmbedShake) btnEmbedShake.addEventListener("click", triggerShake);
  if (document.documentElement.classList.contains("embed")) {
    const bb = document.getElementById("btnBoot");
    const bp = document.getElementById("btnPwr");
    const bu = document.getElementById("btnUser");
    if (bb) { bb.title = "顶部左键 · GPIO0 / BOOT：状态页 / 返回 (快捷键 S)"; bb.setAttribute("aria-label", bb.title); }
    if (bp) { bp.title = "顶部中键 · PWR：锁屏息屏 / 唤醒亮屏 (快捷键 P)"; bp.setAttribute("aria-label", bp.title); }
    if (bu) { bu.title = "顶部右键 · GPIO18 / USER：切换三套点阵主题 (快捷键 T)"; bu.setAttribute("aria-label", bu.title); }
    const sleepHint = document.querySelector("#sleepOverlay div:nth-child(2)");
    if (sleepHint) sleepHint.textContent = "点击屏幕或顶键唤醒";
  }
  document.getElementById("btnSteps").addEventListener("click", () => {
    pet.addSteps(50);
    synth.play("Beep");
    toast(`QMI8658 计步 +50（累计 ${pet.totalSteps} 步，每 50 步心情 +1）`);
    saveNow();
  });
  document.getElementById("btnAudio").addEventListener("click", (e) => {
    const nextLv = (synth.volumeLevel + 1) % 5;
    synth.setVolumeLevel(nextLv);
    e.target.textContent = nextLv === 0 ? "音量：静音" : `音量：${nextLv}/4`;
    if (nextLv > 0) synth.play("Beep");
    saveNow();
  });
  document.getElementById("btnModeCozy").addEventListener("click", () => setLifecycleMode(0));
  document.getElementById("btnModeHard").addEventListener("click", () => setLifecycleMode(1));
  document.getElementById("btnTime1h").addEventListener("click", () => warpMinutes(60, "+1 小时"));
  document.getElementById("btnTime12h").addEventListener("click", () => warpMinutes(12 * 60, "+12 小时"));
  document.getElementById("btnTime72h").addEventListener("click", () => warpMinutes(72 * 60, "+3 天 (72h)"));
  document.getElementById("btnGraduate").addEventListener("click", beginGraduationFarewell);
  document.getElementById("btnNight").addEventListener("click", () => {
    const clk = getClock();
    const curMin = clk.hour * 60 + clk.minute;
    const target = 22 * 60 + 30;
    const diff = (target - curMin + 1440) % 1440 || 1440;
    warpMinutes(diff, "跳至 22:30 夜间自动入睡");
  });
  document.getElementById("btnMorning").addEventListener("click", () => {
    const clk = getClock();
    const curMin = clk.hour * 60 + clk.minute;
    const target = 8 * 60;
    const diff = (target - curMin + 1440) % 1440 || 1440;
    warpMinutes(diff, "跳至 08:00 早晨唤醒");
  });
  document.getElementById("btnSyncHostTime").addEventListener("click", () => {
    ensureScreenAwake();
    const d = new Date();
    tzOffsetMin = -d.getTimezoneOffset();
    simEpoch = Math.floor(d.getTime() / 1000);
    simHourMinOffsetMin = d.getHours() * 60 + d.getMinutes();
    editHour = d.getHours();
    editMinute = d.getMinutes();
    editTzMin = tzOffsetMin;
    pet.lastTickEpoch = simEpoch;
    const isNight = d.getHours() >= 22 || d.getHours() < 7;
    if (pet.stage > 0 && pet.stage < 4) pet.sleeping = isNight ? 1 : 0;
    synth.play("Beep");
    toast(`已模拟 POST /api/time 同步本机时间：${String(d.getHours()).padStart(2,"0")}:${String(d.getMinutes()).padStart(2,"0")} (${formatTz(tzOffsetMin)})`);
    saveNow();
  });
  document.getElementById("btnOpenSettings").addEventListener("click", openSettings);
  document.getElementById("btnHatchNow").addEventListener("click", () => {
    ensureScreenAwake();
    scene = 0;
    if (pet.isAngel()) { adoptEggAfterAngel(); return; }
    if (pet.stage < 3) {
      const prev = pet.stage;
      pet.stage++;
      pet.sleeping = 0;
      if (pet.stage === 1) pet.ageSec = Math.max(pet.ageSec, 300);
      if (pet.stage === 2) pet.ageSec = Math.max(pet.ageSec, 12 * 3600);
      if (pet.stage === 3) {
        pet.ageSec = Math.max(pet.ageSec, 48 * 3600);
        pet.branch = pet.careMistakes <= 2 ? 1 : (pet.careMistakes <= 6 ? 2 : 3);
      }
      startEvolutionCeremony(prev);
      toast(`滴-滴-滴！正在进行进化仪式：${STAGES[prev]} -> ${STAGES[pet.stage]}${pet.stage === 3 ? "（" + BRANCH_NAMES[pet.branch] + "）" : ""}！`);
      saveNow();
    } else if (!pet.canGraduate()) {
      pet.ageSec = GRADUATE_READY_SEC;
      pet.sleeping = 0;
      synth.play("Happy");
      toast("已满 5 天成年期！现在可点击「欢送毕业留蛋 ✨」开启下一代");
      saveNow();
    } else {
      toast("已满 5 天可毕业留蛋啦，点「欢送毕业留蛋 ✨」或切硬核模式体验！");
    }
  });
  document.getElementById("btnSpawnPoop").addEventListener("click", () => {
    if (pet.stage === 0 || pet.isAngel()) { toast("先孵出宠物再测试便便吧！"); return; }
    pet.poopCount = Math.min(4, pet.poopCount + 1);
    pet.hygiene = clamp(pet.hygiene - 15);
    synth.play("Alert");
    toast(`房间出现便便 (${pet.poopCount}/4)，直接点便便或点底部第 2 个水滴即可清理`);
    saveNow();
  });
  document.getElementById("btnMakeSick").addEventListener("click", () => {
    if (pet.stage === 0 || pet.isAngel()) { toast("先孵出宠物再测试生病吧！"); return; }
    pet.sick = 1;
    pet.hunger = 0;
    pet.health = Math.min(pet.health, 20);
    synth.play("Alert");
    toast(lifecycleMode === 1
      ? "硬核模式告警：已生病且饥饿归零，再快进 +12h 就会健康归零变小天使！"
      : "温馨模式告警：生病+饥饿，但健康最低保底 10 不会死亡（点第 2 个红水滴治疗）");
    saveNow();
  });

  // Battery & Charging
  document.getElementById("batSlider").addEventListener("input", (e) => {
    batteryPct = Number(e.target.value);
    document.getElementById("batVal").textContent = `${batteryPct}%`;
  });
  document.getElementById("chgToggle").addEventListener("change", (e) => {
    charging = e.target.checked;
  });

  // Option 3 Hot-update controls + SoftAP toggle
  document.getElementById("btnToggleAp").addEventListener("click", () => {
    if (wifiPortalOn) exitWifiPortal();
    else enterWifiPortal();
  });
  document.getElementById("btnBeamPoyo").addEventListener("click", () => {
    beamPackWithProgress("shiba", "SHIBA", EMBEDDED_TSPR.poyo);
  });
  document.getElementById("btnBeamRex").addEventListener("click", () => {
    beamPackWithProgress("bunny", "BUNNY", EMBEDDED_TSPR.rex);
  });

  // In-browser PNG/JPG -> 32x32 8-color .tspr packer (mirrors the ESP32 SoftAP phone portal!)
  function packImageToTsprBytes(img) {
    const W = 32, H = 32;
    const off = document.createElement("canvas");
    off.width = W; off.height = H;
    const c = off.getContext("2d", { willReadFrequently: true });
    c.imageSmoothingEnabled = false;
    c.clearRect(0, 0, W, H);
    const scale = Math.min(W / img.width, H / img.height);
    const dw = Math.max(1, Math.round(img.width * scale));
    const dh = Math.max(1, Math.round(img.height * scale));
    c.drawImage(img, Math.floor((W - dw) / 2), H - dh, dw, dh);
    const data = c.getImageData(0, 0, W, H).data;

    // Detect whether image already has alpha transparency; otherwise remove corner solid bg
    let hasAlpha = false;
    for (let i = 3; i < data.length; i += 4) if (data[i] < 128) { hasAlpha = true; break; }
    const bgR = data[0], bgG = data[1], bgB = data[2];
    const fg = new Uint8Array(W * H);
    const bins = new Map();
    for (let p = 0; p < W * H; p++) {
      const r = data[p * 4], g = data[p * 4 + 1], b = data[p * 4 + 2], a = data[p * 4 + 3];
      const isBg = hasAlpha ? (a < 128) : (Math.hypot(r - bgR, g - bgG, b - bgB) < 48);
      if (!isBg) {
        fg[p] = 1;
        const qr = r & 0xF0, qg = g & 0xF0, qb = b & 0xF0;
        const key = (qr << 16) | (qg << 8) | qb;
        const cur = bins.get(key) || { r: 0, g: 0, b: 0, n: 0 };
        cur.r += r; cur.g += g; cur.b += b; cur.n++;
        bins.set(key, cur);
      }
    }
    const sorted = [...bins.values()].sort((a, b) => b.n - a.n);
    const palette = [[0, 0, 0]]; // index 0 = transparent
    for (const item of sorted) {
      if (palette.length >= 8) break;
      const cr = Math.round(item.r / item.n), cg = Math.round(item.g / item.n), cb = Math.round(item.b / item.n);
      let merged = false;
      for (let i = 1; i < palette.length; i++) {
        if (Math.hypot(cr - palette[i][0], cg - palette[i][1], cb - palette[i][2]) < 36) { merged = true; break; }
      }
      if (!merged) palette.push([cr, cg, cb]);
    }
    if (palette.length < 2) return null; // All-transparent or single-bg blank image

    const fIdle = new Uint8Array(W * H);
    for (let p = 0; p < W * H; p++) {
      if (!fg[p]) continue;
      const r = data[p * 4], g = data[p * 4 + 1], b = data[p * 4 + 2];
      let best = 1, bestD = 1e9;
      for (let i = 1; i < palette.length; i++) {
        const d = Math.hypot(r - palette[i][0], g - palette[i][1], b - palette[i][2]);
        if (d < bestD) { bestD = d; best = i; }
      }
      fIdle[p] = best;
    }
    // Derive Happy (up 1px), Eat (wide mouth tint), Sleep (squish 2px) automatically!
    const fHappy = new Uint8Array(W * H);
    const fEat = fIdle.slice();
    const fSleep = new Uint8Array(W * H);
    for (let y = 0; y < H; y++) {
      for (let x = 0; x < W; x++) {
        if (y + 1 < H) fHappy[y * W + x] = fIdle[(y + 1) * W + x];
        const sy = Math.max(0, Math.floor((y - 2) * (H / (H - 2))));
        if (y >= 2) fSleep[y * W + x] = fIdle[sy * W + x];
      }
    }
    // Pack standard TSPR binary
    const totalLen = 12 + palette.length * 2 + 4 * W * H;
    const out = new Uint8Array(totalLen);
    const dv = new DataView(out.buffer);
    out[0] = 84; out[1] = 83; out[2] = 80; out[3] = 82; // "TSPR"
    dv.setUint16(4, W, true);
    dv.setUint16(6, H, true);
    out[8] = 4; out[9] = 4; out[10] = palette.length; out[11] = 0;
    for (let i = 0; i < palette.length; i++) {
      dv.setUint16(12 + i * 2, rgb565(palette[i][0], palette[i][1], palette[i][2]), true);
    }
    let offPx = 12 + palette.length * 2;
    for (const fr of [fIdle, fHappy, fEat, fSleep]) {
      out.set(fr, offPx);
      offPx += W * H;
    }
    return out;
  }

  // Real local .tspr OR PNG/JPG drag & drop uploader
  const dropzone = document.getElementById("dropzone");
  const fileInput = document.getElementById("fileInput");
  function handleFile(file) {
    if (!file) return;
    const isTspr = /\.tspr$/i.test(file.name);
    const isImg = /^image\//.test(file.type) || /\.(png|jpe?g|webp)$/i.test(file.name);
    if (!isTspr && !isImg) {
      synth.play("Alert");
      toast("请选择 .tspr 宠物包或 PNG/JPG 图片文件");
      return;
    }
    const rawStem = file.name.replace(/\.(tspr|png|jpe?g|webp)$/i, "").toLowerCase();
    if (!/^[a-z0-9_-]{1,15}$/.test(rawStem)) {
      synth.play("Alert");
      toast(`文件名「${file.name}」不合规：请改成 1~15 位英文/数字/_/-（如 fox_01.tspr），避免中文、空格或撞名`);
      return;
    }
    if (isTspr) {
      if (file.size > MAX_TSPR_BYTES) {
        synth.play("Alert");
        toast(`拒绝导入：文件 ${file.size}B 超过上限 ${MAX_TSPR_BYTES}B`);
        return;
      }
      const reader = new FileReader();
      reader.onload = () => {
        const bytes = new Uint8Array(reader.result);
        const check = validateTsprBytes(bytes);
        if (!check.ok) {
          synth.play("Alert");
          toast(`拒绝导入：${check.reason}`);
          return;
        }
        let bin = "";
        for (let i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
        beamPackWithProgress(rawStem, rawStem.toUpperCase(), btoa(bin));
      };
      reader.readAsArrayBuffer(file);
    } else {
      const url = URL.createObjectURL(file);
      const img = new Image();
      img.onload = () => {
        URL.revokeObjectURL(url);
        const tsprBytes = packImageToTsprBytes(img);
        if (!tsprBytes) {
          synth.play("Alert");
          toast("拒绝导入：未检测到有效宠物前景（图片为空白或全透明）");
          return;
        }
        let bin = "";
        for (let i = 0; i < tsprBytes.length; i++) bin += String.fromCharCode(tsprBytes[i]);
        beamPackWithProgress(rawStem, rawStem.toUpperCase(), btoa(bin));
      };
      img.onerror = () => { URL.revokeObjectURL(url); synth.play("Alert"); toast("图片读取失败，请换一张 PNG/JPG 重试"); };
      img.src = url;
    }
  }
  dropzone.addEventListener("click", () => fileInput.click());
  fileInput.addEventListener("change", (e) => { handleFile(e.target.files[0]); e.target.value = ""; });
  dropzone.addEventListener("dragover", (e) => { e.preventDefault(); dropzone.classList.add("dragover"); });
  dropzone.addEventListener("dragleave", () => dropzone.classList.remove("dragover"));
  dropzone.addEventListener("drop", (e) => {
    e.preventDefault();
    dropzone.classList.remove("dragover");
    handleFile(e.dataTransfer.files[0]);
  });

  // Community Pet Store preview (GitHub Topic `esp32-mochibit-pet` + direct owner/repo pull)
  const SIM_STORE_TOPIC = "esp32-mochibit-pet";
  let simStoreItems = [];
  function simEsc(s) {
    return String(s || "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
  }
  function simSanitizeRel(p) {
    if (!p || typeof p !== "string") return null;
    const s = p.trim().replace(/\\/g, "/");
    if (s.startsWith("/") || s.includes("://") || s.split("/").includes("..")) return null;
    return s;
  }
  function simGhUrls(repo, branch, rel) {
    const b = encodeURIComponent(branch || "main");
    const p = rel.split("/").map(encodeURIComponent).join("/");
    return {
      cdn: `https://cdn.jsdelivr.net/gh/${repo}@${b}/${p}`,
      raw: `https://raw.githubusercontent.com/${repo}/${b}/${p}`,
    };
  }
  async function simFetchDual(urls, asJson, validateFn) {
    let lastErr;
    for (const u of urls.filter(Boolean)) {
      try {
        const r = await fetch(u);
        if (!r.ok) throw new Error(`HTTP ${r.status}`);
        const val = asJson ? await r.json() : new Uint8Array(await r.arrayBuffer());
        if (validateFn && !validateFn(val)) throw new Error("校验未通过，尝试备用源");
        return val;
      } catch (e) { lastErr = e; }
    }
    throw lastErr || new Error("网络请求失败");
  }
  function simNormalizeManifest(mf, repo, branch, stars, owner) {
    const list = Array.isArray(mf.pets) ? mf.pets : [mf];
    const out = [];
    for (const it of list) {
      const id = String(it.id || "").trim().toLowerCase();
      const tspr = simSanitizeRel(it.tspr);
      if (!/^[a-z0-9_-]{1,15}$/.test(id) || id === "mochi" || !tspr || !tspr.toLowerCase().endsWith(".tspr")) continue;
      const tu = simGhUrls(repo, branch, tspr);
      const prev = simSanitizeRel(it.preview);
      const pu = prev ? simGhUrls(repo, branch, prev) : { cdn: "", raw: "" };
      out.push({
        id,
        name: String(it.name || id.toUpperCase()).trim().slice(0, 15),
        author: String(it.author || mf.author || owner || "community").trim(),
        description: String(it.description || "").trim(),
        stars: stars || 0,
        repo,
        tspr_cdn_url: tu.cdn,
        tspr_url: tu.raw,
        preview_cdn_url: pu.cdn,
        preview_url: pu.raw,
      });
    }
    return out;
  }
  function renderSimStore() {
    const box = document.getElementById("simStoreList");
    if (!simStoreItems.length) {
      box.innerHTML = `<span style="color:var(--muted)">暂未发现带 Topic <code>${SIM_STORE_TOPIC}</code> 的公开仓库（按 <code>docs/create-pet-spec.md</code> 第六章发布后即自动出现）。</span>`;
      return;
    }
    box.innerHTML = "";
    for (const p of simStoreItems) {
      const row = document.createElement("div");
      row.style.cssText = "display:flex;justify-content:space-between;align-items:center;gap:8px;padding:8px;border:1px solid var(--border);border-radius:8px;margin-bottom:6px;background:#0f141c";
      const left = document.createElement("div");
      left.style.cssText = "display:flex;align-items:center;gap:8px;min-width:0";
      if (p.preview_cdn_url || p.preview_url) {
        const im = document.createElement("img");
        im.src = p.preview_cdn_url || p.preview_url;
        im.style.cssText = "width:36px;height:36px;border-radius:6px;background:#05070a;border:1px solid var(--border);object-fit:contain;image-rendering:pixelated;flex-shrink:0";
        im.onerror = () => { if (p.preview_url && im.src !== p.preview_url) im.src = p.preview_url; };
        left.appendChild(im);
      }
      const txt = document.createElement("div");
      txt.innerHTML = `<div style="color:var(--text);font-weight:600">${simEsc(p.name)} <span style="color:var(--muted);font-weight:400">(${simEsc(p.id)}) · by ${simEsc(p.author)}${p.stars ? ` · ★${p.stars}` : ""}</span></div><div style="color:var(--muted);font-size:11px">${simEsc(p.description || p.repo)}</div>`;
      left.appendChild(txt);
      const btn = document.createElement("button");
      btn.className = "mini-btn";
      btn.style.cssText = "border-color:rgba(82,232,242,0.45);color:var(--cyan);white-space:nowrap";
      btn.textContent = "装入试玩";
      btn.onclick = async () => {
        btn.disabled = true; btn.textContent = "下载中...";
        let lastReason = "";
        try {
          const bytes = await simFetchDual([p.tspr_cdn_url, p.tspr_url], false, (b) => {
            const check = validateTsprBytes(b);
            if (!check.ok) { lastReason = check.reason; return false; }
            return true;
          });
          let bin = "";
          for (let i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
          beamPackWithProgress(p.id, p.name, btoa(bin));
        } catch (err) {
          synth.play("Alert");
          toast(`社区包安装失败：${lastReason || err.message || err}`);
        } finally { btn.disabled = false; btn.textContent = "装入试玩"; }
      };
      row.append(left, btn);
      box.appendChild(row);
    }
  }
  document.getElementById("btnSimStoreScan").addEventListener("click", async () => {
    const box = document.getElementById("simStoreList");
    box.textContent = `正在扫描 GitHub Topic "${SIM_STORE_TOPIC}"...`;
    try {
      const q = encodeURIComponent(`topic:${SIM_STORE_TOPIC} archived:false fork:false`);
      const data = await simFetchDual([`https://api.github.com/search/repositories?q=${q}&sort=stars&order=desc&per_page=20`], true);
      const repos = data.items || [];
      const found = [];
      await Promise.all(repos.map(async (r) => {
        try {
          const mu = simGhUrls(r.full_name, r.default_branch || "main", "mochi-pet.json");
          const mf = await simFetchDual([mu.cdn, mu.raw], true);
          found.push(...simNormalizeManifest(mf, r.full_name, r.default_branch || "main", r.stargazers_count || 0, (r.owner && r.owner.login) || ""));
        } catch (e) {}
      }));
      simStoreItems = found;
      renderSimStore();
      toast(`社区扫描完成：发现 ${found.length} 只合规宠物`);
    } catch (err) {
      box.textContent = `扫描失败（${err.message || err}），也可直接输入 owner/repo 拉取测试。`;
    }
  });
  document.getElementById("btnSimRepoPull").addEventListener("click", async () => {
    const raw = document.getElementById("simRepoInput").value.trim();
    const repo = raw.replace(/^https?:\/\/github\.com\//i, "").replace(/\.git$/i, "").replace(/\/+$/, "");
    if (!/^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(repo)) {
      toast("仓库格式应为 owner/ESP32-MochiBit-Pet-xxx");
      return;
    }
    toast(`正在拉取 ${repo}/mochi-pet.json...`);
    try {
      let branch = "main", stars = 0;
      try {
        const meta = await simFetchDual([`https://api.github.com/repos/${repo}`], true);
        if (meta.default_branch) branch = meta.default_branch;
        stars = meta.stargazers_count || 0;
      } catch (e) {}
      const mu = simGhUrls(repo, branch, "mochi-pet.json");
      let mf;
      try { mf = await simFetchDual([mu.cdn, mu.raw], true); }
      catch (e) { mf = await simFetchDual([simGhUrls(repo, "master", "mochi-pet.json").cdn, simGhUrls(repo, "master", "mochi-pet.json").raw], true); branch = "master"; }
      const items = simNormalizeManifest(mf, repo, branch, stars, repo.split("/")[0]);
      if (!items.length) throw new Error("mochi-pet.json 无合法宠物条目");
      for (const it of items) {
        const ix = simStoreItems.findIndex((x) => x.id === it.id && x.repo === it.repo);
        if (ix >= 0) simStoreItems[ix] = it; else simStoreItems.unshift(it);
      }
      renderSimStore();
      toast(`已加载 ${items.length} 只社区宠物，点击「装入试玩」即可热导入！`);
    } catch (err) {
      synth.play("Alert");
      toast(`拉取仓库失败：${err.message || err}`);
    }
  });

  // Reset NVS -> back to First-Boot Onboarding (Scene::Settings)
  document.getElementById("btnResetNvs").addEventListener("click", () => {
    localStorage.removeItem(NVS_KEY);
    simEpoch = 1765981200;
    simHourMinOffsetMin = 14 * 60 + 20;
    tzOffsetMin = 480;
    editHour = 14; editMinute = 20; editTzMin = 480;
    setupDone = false;
    pet = new PetState(simEpoch);
    lifecycleMode = 0;
    generation = 1;
    graduatedCount = 0;
    angelCount = 0;
    album = [];
    scene = 3;
    saveSeq = 0;
    activePackIdx = 0;
    applyTheme(1);
    saveNow();
    toast("NVS 已清空，进入首次开机时间/时区引导页（手动调完点 START! 即领新蛋）");
  });

  // Keyboard shortcuts
  window.addEventListener("keydown", (e) => {
    if (e.target.tagName === "INPUT") return;
    if (e.code === "Space") { e.preventDefault(); triggerShake(); }
    else if (e.key === "t" || e.key === "T") document.getElementById("btnUser").click();
    else if (e.key === "s" || e.key === "S") document.getElementById("btnBoot").click();
    else if (e.key === "p" || e.key === "P") document.getElementById("btnPwr").click();
    else if (e.key === "w" || e.key === "W") document.getElementById("btnSteps").click();
    else if (e.key === "=") document.getElementById("btnTime1h").click();
  });

  // =========================================================================
  // 9. Main 20 FPS Firmware Loop
  // =========================================================================
  loadLittleFS();
  loadNvs();
  renderInspectorUI();

  let lastTs = performance.now();
  let secAccumMs = 0;
  function loop(ts) {
    const dt = Math.min(100, ts - lastTs);
    if (dt >= 50) {
      lastTs = ts;
      animMs += dt;
      if (actionTimerMs > 0) {
        actionTimerMs = Math.max(0, actionTimerMs - dt);
        if (actionTimerMs === 0) activeAnim = 0;
      }
      if (refuseAnimMs > 0) {
        refuseAnimMs = Math.max(0, refuseAnimMs - dt);
      }
      if (feedAnimMs > 0) {
        feedAnimMs = Math.max(0, feedAnimMs - dt);
        const fEl = FEED_TOTAL_MS - feedAnimMs;
        for (let bite = 0; bite < 3; bite++) {
          const chompT = FEED_DROP_MS + bite * FEED_BITE_PERIOD + 260;
          if (feedSoundStep <= bite && fEl >= chompT) {
            feedSoundStep = bite + 1;
            synth.play("Feed");
          }
        }
        if (feedSoundStep < 4 && fEl >= FEED_BITES_END_MS) {
          feedSoundStep = 4;
          activeAnim = 1;
          synth.play("Happy");
        }
        if (feedAnimMs === 0) feedSoundStep = 0;
      }
      if (cleanAnimMs > 0) {
        cleanAnimMs = Math.max(0, cleanAnimMs - dt);
        const cEl = CLEAN_TOTAL_MS - cleanAnimMs;
        if (!cleanCheerTriggered && cEl >= CLEAN_CHEER_START) {
          cleanCheerTriggered = true;
          activeAnim = 1;
          synth.play("CleanCheer");
        }
        if (cleanAnimMs === 0) {
          cleanWipedPoops = 0;
          cleanCheerTriggered = false;
        }
      }
      if (wifiRxFlashMs > 0) {
        wifiRxFlashMs = Math.max(0, wifiRxFlashMs - dt);
      }
      if (evolveAnimMs > 0) {
        evolveAnimMs = Math.max(0, evolveAnimMs - dt);
        const eEl = EVOLVE_TOTAL_MS - evolveAnimMs;
        if (evolvePhaseTriggered < 2 && eEl >= EVOLVE_ALERT_MS) {
          evolvePhaseTriggered = 2;
          synth.play("EvolveMorph");
        } else if (evolvePhaseTriggered < 3 && eEl >= EVOLVE_MORPH_MS) {
          evolvePhaseTriggered = 3;
          activeAnim = 1;
          actionTimerMs = EVOLVE_TOTAL_MS - EVOLVE_MORPH_MS;
          synth.play("EvolveFanfare");
        }
        if (evolveAnimMs === 0) evolvePhaseTriggered = 0;
      }
      if (scene === 5 && gradPhase === 1 && gradAnimMs > 0) {
        gradAnimMs = Math.max(0, gradAnimMs - dt);
        if (gradAnimMs === 0) {
          graduateToNewEgg();
        }
      }
      if (mgFeedbackMs > 0) {
        mgFeedbackMs = Math.max(0, mgFeedbackMs - dt);
        if (mgFeedbackMs === 0) mgFeedback = 0;
      }
      // Wandering when awake, idle, and not in a ceremony
      if (pet.stage > 0 && pet.stage < 4 && !pet.sleeping && activeAnim === 0 &&
          refuseAnimMs === 0 && feedAnimMs === 0 && cleanAnimMs === 0 && evolveAnimMs === 0 && scene === 0) {
        wanderMs += dt;
        if (wanderMs >= 450) {
          wanderMs = 0;
          petX += petDir * 2;
          if (petX <= 10) { petX = 10; petDir = 1; }
          else if (petX >= 26) { petX = 26; petDir = -1; }
          petFlip = petDir < 0;
        }
      }
      // Night bedtime rule (22:00 ~ 07:00): auto-sleep 5s after hatch or idle once ceremonies finish
      const clkNow = getClock();
      const isNightNow = clkNow.hour >= 22 || clkNow.hour < 7;
      const busyCeremony = evolveAnimMs > 0 || feedAnimMs > 0 || cleanAnimMs > 0 || refuseAnimMs > 0;
      if (isNightNow && scene === 0 && !busyCeremony && !pet.sleeping && pet.stage > 0 && !pet.isAngel()) {
        nightSleepDelayMs += dt;
        if (nightSleepDelayMs >= NIGHT_AUTO_SLEEP_MS) {
          nightSleepDelayMs = 0;
          pet.sleeping = 1;
          activeAnim = 3;
          actionTimerMs = 0;
          toast("已到 22:00~07:00 夜间休息时段，小家伙 5 秒后乖乖自动入睡啦 🌙");
          saveNow();
        }
      } else {
        nightSleepDelayMs = 0;
      }
      // Real-time clock progression (1 real sec = 1 sim sec; frozen during final 3.4s graduation walk-off)
      secAccumMs += dt;
      if (secAccumMs >= 60000) {
        secAccumMs -= 60000;
        simEpoch += 60;
        simHourMinOffsetMin += 1;
        if (!(scene === 5 && gradPhase === 1)) {
          const clk = getClock();
          const isDndNight = clk.hour >= 22 || clk.hour < 7;
          const prevSt = pet.stage;
          const adv = pet.advanceTime(simEpoch, clk.hour, clk.minute, lifecycleMode);
          if (adv.becameAngel) {
            angelCount++; clearCeremonies(); gradPhase = 0; gradAnimMs = 0; scene = 0;
            if (!isDndNight) { ensureScreenAwake(); synth.play("Alert"); }
          } else if (adv.evolved && !isDndNight) {
            startEvolutionCeremony(prevSt);
          } else if (pet.canGraduate() && !gradNoticed && !isDndNight) {
            gradNoticed = true;
            ensureScreenAwake();
            synth.play("Happy");
            toast(`🎉 ${activePack().name} 成年满 5 天背好行囊准备出发啦！点屏幕顶部「TRIP!」去送别它吧`);
          } else if (adv.attentionEvent && !isDndNight) {
            if (lastAlertEpoch === 0 || simEpoch >= lastAlertEpoch + 900) {
              lastAlertEpoch = simEpoch;
              ensureScreenAwake();
              synth.play("Alert");
            }
          }
          enforceSceneGuards();
          saveNow();
        }
      }
      // 45s AMOLED auto-sleep protection (keep screen awake during SoftAP portal or Graduation walk-off)
      if (!wifiPortalOn && !(scene === 5 && gradPhase === 1)) {
        idleScreenMs += dt;
        if (displayOn && idleScreenMs >= SCREEN_TIMEOUT_MS) {
          displayOn = false;
          document.getElementById("sleepOverlay").classList.add("on");
        }
      }
      if (displayOn) renderFrame();
    }
    requestAnimationFrame(loop);
  }
  renderFrame();
  requestAnimationFrame(loop);
})();
</script>
</body>
</html>
"""


def main() -> None:
    processed = ROOT / "assets" / "processed"
    processed.mkdir(parents=True, exist_ok=True)

    shiba_bytes = (processed / "shiba.tspr").read_bytes()
    bunny_bytes = (processed / "bunny.tspr").read_bytes()
    mochi_bytes = (processed / "mochi.tspr").read_bytes()

    html = (
        HTML_TEMPLATE
        .replace("__MOCHI_TSPR_B64__", base64.b64encode(mochi_bytes).decode("ascii"))
        .replace("__POYO_TSPR_B64__", base64.b64encode(shiba_bytes).decode("ascii"))
        .replace("__REX_TSPR_B64__", base64.b64encode(bunny_bytes).decode("ascii"))
    )

    out_html = ROOT / "platform" / "sim_web" / "index.html"
    out_html.parent.mkdir(parents=True, exist_ok=True)
    out_html.write_text(html, encoding="utf-8")
    print(f"Generated {out_html} ({len(html):,} bytes)")
    print(f"  mochi.tspr: {len(mochi_bytes):,} bytes")
    print(f"  shiba.tspr: {len(shiba_bytes):,} bytes")
    print(f"  bunny.tspr: {len(bunny_bytes):,} bytes")


if __name__ == "__main__":
    main()
