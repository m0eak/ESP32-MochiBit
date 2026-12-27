#!/usr/bin/env python3
"""
Nano Banana -> ESP32-S3-Touch-AMOLED-2.16 (480x480) Pixel Asset Pipeline

Converts high-res AI-generated pixel-art images into crisp, true-resolution
palette-indexed sprites (.tspr binary + C++ header + PNG contact sheet).

Visual 480x480 AMOLED dot-matrix verification is rendered directly by the C++
engine (`./build/tama_sim_headless`) so preview matches firmware 100%.

Key steps:
1. Foreground masking: uses native alpha channel directly for transparent PNGs;
   falls back to edge flood-fill chroma-key for opaque JPEG/PNG sources.
2. Native pixel-block pitch & sub-pixel phase auto-detection (or exact `--pitch`).
3. Inclusive grid cell center-core median sampling (eliminates JPEG/AA halos
   without clipping partial edge cells).
4. Perceptual distance-merged palette quantization (preserves small vibrant
   accents like blush cheeks, mint ears, and sparkles).
5. Bottom-center anchor locking onto target sprite canvas (default 32x32).
"""

from __future__ import annotations

import argparse
import json
import math
import struct
from collections import Counter, deque
from pathlib import Path
from typing import Iterable

import numpy as np
from PIL import Image


# ============================================================================
# 1. Foreground Extraction (Native Alpha or Border Flood-Fill Chroma Key)
# ============================================================================

def detect_border_bg_color(arr_rgb: np.ndarray) -> np.ndarray:
    h, w, _ = arr_rgb.shape
    border_pixels = np.concatenate([
        arr_rgb[0, :, :],
        arr_rgb[h - 1, :, :],
        arr_rgb[:, 0, :],
        arr_rgb[:, w - 1, :],
    ], axis=0)
    quant = (border_pixels // 8) * 8
    tuples = [tuple(int(c) for c in px) for px in quant]
    mode_q = Counter(tuples).most_common(1)[0][0]
    mask = np.all(np.abs(border_pixels.astype(np.int16) - np.array(mode_q)) <= 16, axis=1)
    if np.any(mask):
        return np.median(border_pixels[mask], axis=0).astype(np.uint8)
    return np.array(mode_q, dtype=np.uint8)


def flood_fill_bg_mask(arr_rgb: np.ndarray, bg_color: np.ndarray, tol: float = 68.0) -> np.ndarray:
    h, w, _ = arr_rgb.shape
    diff = arr_rgb.astype(np.float32) - bg_color.astype(np.float32)
    dist = np.sqrt(np.sum(diff * diff, axis=2))
    is_bg_candidate = dist <= tol

    bg_mask = np.zeros((h, w), dtype=bool)
    q: deque[tuple[int, int]] = deque()

    for x in range(w):
        if is_bg_candidate[0, x] and not bg_mask[0, x]:
            bg_mask[0, x] = True
            q.append((0, x))
        if is_bg_candidate[h - 1, x] and not bg_mask[h - 1, x]:
            bg_mask[h - 1, x] = True
            q.append((h - 1, x))
    for y in range(h):
        if is_bg_candidate[y, 0] and not bg_mask[y, 0]:
            bg_mask[y, 0] = True
            q.append((y, 0))
        if is_bg_candidate[y, w - 1] and not bg_mask[y, w - 1]:
            bg_mask[y, w - 1] = True
            q.append((y, w - 1))

    while q:
        cy, cx = q.popleft()
        for ny, nx in ((cy - 1, cx), (cy + 1, cx), (cy, cx - 1), (cy, cx + 1)):
            if 0 <= ny < h and 0 <= nx < w and not bg_mask[ny, nx] and is_bg_candidate[ny, nx]:
                bg_mask[ny, nx] = True
                q.append((ny, nx))

    return bg_mask


def extract_rgb_and_fg_mask(img: Image.Image, bg_tol: float) -> tuple[np.ndarray, np.ndarray, np.ndarray | None, str]:
    """
    If `img` has an alpha channel with actual transparency, trust alpha >= 128
    as foreground (preserves black sprites on transparent-black PNG backgrounds).
    Otherwise run border flood-fill chroma keying.
    """
    has_alpha = (img.mode in ("RGBA", "LA", "PA")) or ("transparency" in img.info)
    if has_alpha:
        rgba = np.array(img.convert("RGBA"), dtype=np.uint8)
        alpha = rgba[:, :, 3]
        if np.any(alpha < 128):
            return rgba[:, :, :3], alpha >= 128, None, "alpha"

    arr = np.array(img.convert("RGB"), dtype=np.uint8)
    bg_color = detect_border_bg_color(arr)
    bg_mask = flood_fill_bg_mask(arr, bg_color, tol=bg_tol)
    return arr, ~bg_mask, bg_color, "chroma_key"


# ============================================================================
# 2. Native Pixel Grid Pitch & Sub-Pixel Phase Detection (Anti-Mixel)
# ============================================================================

def compute_edge_profiles(crop_rgb: np.ndarray, crop_fg: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Compute normalized 1D transition profiles combining color and mask edges."""
    arr = crop_rgb.astype(np.float32)
    mask_f = crop_fg.astype(np.float32) * 180.0
    gx = np.mean(np.abs(np.diff(arr, axis=1)), axis=(0, 2)) + np.mean(np.abs(np.diff(mask_f, axis=1)), axis=0)
    gy = np.mean(np.abs(np.diff(arr, axis=0)), axis=(1, 2)) + np.mean(np.abs(np.diff(mask_f, axis=0)), axis=1)
    return gx / (np.max(gx) + 1e-6), gy / (np.max(gy) + 1e-6)


def best_phase_for_pitch(profile: np.ndarray, pitch: float) -> tuple[float, float]:
    n = len(profile)
    best_score = -1e9
    best_off = 0.0
    steps = max(40, int(round(pitch * 4)))
    for s in range(steps):
        off = (s / steps) * pitch
        pos = np.arange(off, n - 1, pitch)
        if len(pos) < 2:
            continue
        idx = np.round(pos).astype(int)
        centers = np.round(pos + pitch * 0.5).astype(int)
        centers = centers[centers < n]
        c_pen = float(np.mean(profile[centers])) if len(centers) > 0 else 0.0
        score = float(np.mean(profile[idx])) - 0.6 * c_pen
        if score > best_score:
            best_score = score
            best_off = off
    return best_off, best_score


def estimate_native_pitch(
    crop_rgb: np.ndarray,
    crop_fg: np.ndarray,
    min_pitch: float = 6.0,
    max_pitch: float = 28.0,
) -> tuple[float, float, float]:
    gx_n, gy_n = compute_edge_profiles(crop_rgb, crop_fg)

    def search_axis(profile: np.ndarray) -> tuple[float, float]:
        best_score = -1e9
        best_p = 12.0
        for p_idx in range(int(min_pitch * 4), int(max_pitch * 4) + 1):
            p = p_idx / 4.0
            _, sc = best_phase_for_pitch(profile, p)
            if sc > best_score:
                best_score = sc
                best_p = p
        return best_p, best_score

    px, sx = search_axis(gx_n)
    py, sy = search_axis(gy_n)
    if abs(px - py) <= 1.2:
        pitch = (px * sx + py * sy) / max(1e-6, sx + sy)
    else:
        pitch = px if sx >= sy else py

    ox, _ = best_phase_for_pitch(gx_n, pitch)
    oy, _ = best_phase_for_pitch(gy_n, pitch)
    return pitch, ox, oy


def sample_frame_on_native_grid(
    img: Image.Image,
    target_w: int = 32,
    target_h: int = 32,
    bg_tol: float = 68.0,
    pad_bottom: int = 1,
    forced_pitch: float | None = None,
) -> tuple[np.ndarray, np.ndarray, dict]:
    """
    Extract crisp (target_h, target_w) RGB + alpha arrays aligned to the raw
    image's native pixel grid, bottom-center anchored inside target_w x target_h.
    """
    arr, fg_mask, bg_color, mask_mode = extract_rgb_and_fg_mask(img, bg_tol=bg_tol)

    ys, xs = np.where(fg_mask)
    if len(xs) == 0:
        return (
            np.zeros((target_h, target_w, 3), dtype=np.uint8),
            np.zeros((target_h, target_w), dtype=bool),
            {"mask_mode": mask_mode, "estimated_pitch_px": None, "used_pitch_px": forced_pitch},
        )

    y0, y1 = int(ys.min()), int(ys.max()) + 1
    x0, x1 = int(xs.min()), int(xs.max()) + 1
    pad = 8
    cy0, cy1 = max(0, y0 - pad), min(arr.shape[0], y1 + pad)
    cx0, cx1 = max(0, x0 - pad), min(arr.shape[1], x1 + pad)

    crop_rgb = arr[cy0:cy1, cx0:cx1]
    crop_fg = fg_mask[cy0:cy1, cx0:cx1]
    ch, cw = crop_fg.shape

    est_pitch, ox, oy = estimate_native_pitch(crop_rgb, crop_fg)
    if forced_pitch is not None:
        pitch = float(forced_pitch)
        gx_n, gy_n = compute_edge_profiles(crop_rgb, crop_fg)
        ox, _ = best_phase_for_pitch(gx_n, pitch)
        oy, _ = best_phase_for_pitch(gy_n, pitch)
    else:
        pitch = est_pitch

    # Sample every grid cell intersecting [0, cw) x [0, ch), including partial edge cells
    col_start = int(math.floor(-ox / pitch))
    col_end = int(math.ceil((cw - ox) / pitch))
    row_start = int(math.floor(-oy / pitch))
    row_end = int(math.ceil((ch - oy) / pitch))
    n_cols = max(1, col_end - col_start)
    n_rows = max(1, row_end - row_start)

    native_rgb = np.zeros((n_rows, n_cols, 3), dtype=np.uint8)
    native_alpha = np.zeros((n_rows, n_cols), dtype=bool)
    bg_f = bg_color.astype(np.float32) if bg_color is not None else None

    for r_idx, gy in enumerate(range(row_start, row_end)):
        sy0 = max(0, int(round(oy + (gy + 0.25) * pitch)))
        sy1 = min(ch, int(round(oy + (gy + 0.75) * pitch)))
        if sy1 <= sy0:
            # Fallback to cell intersection when edge cell is clipped
            sy0 = max(0, int(math.floor(oy + gy * pitch)))
            sy1 = min(ch, int(math.ceil(oy + (gy + 1) * pitch)))
        if sy1 <= sy0:
            continue

        for c_idx, gx in enumerate(range(col_start, col_end)):
            sx0 = max(0, int(round(ox + (gx + 0.25) * pitch)))
            sx1 = min(cw, int(round(ox + (gx + 0.75) * pitch)))
            if sx1 <= sx0:
                sx0 = max(0, int(math.floor(ox + gx * pitch)))
                sx1 = min(cw, int(math.ceil(ox + (gx + 1) * pitch)))
            if sx1 <= sx0:
                continue

            patch_fg = crop_fg[sy0:sy1, sx0:sx1]
            if float(np.mean(patch_fg)) < 0.5:
                continue

            patch_rgb = crop_rgb[sy0:sy1, sx0:sx1][patch_fg]
            if bg_f is not None:
                dists = np.sqrt(np.sum((patch_rgb.astype(np.float32) - bg_f) ** 2, axis=1))
                clean_px = patch_rgb[dists > bg_tol * 1.15]
                use_px = clean_px if len(clean_px) > 0 else patch_rgb
            else:
                use_px = patch_rgb

            native_rgb[r_idx, c_idx] = np.median(use_px, axis=0).astype(np.uint8)
            native_alpha[r_idx, c_idx] = True

    nys, nxs = np.where(native_alpha)
    if len(nxs) == 0:
        return (
            np.zeros((target_h, target_w, 3), dtype=np.uint8),
            np.zeros((target_h, target_w), dtype=bool),
            {"mask_mode": mask_mode, "estimated_pitch_px": round(est_pitch, 2), "used_pitch_px": round(pitch, 2)},
        )

    ny0, ny1 = int(nys.min()), int(nys.max()) + 1
    nx0, nx1 = int(nxs.min()), int(nxs.max()) + 1
    trimmed_rgb = native_rgb[ny0:ny1, nx0:nx1]
    trimmed_alpha = native_alpha[ny0:ny1, nx0:nx1]
    th, tw = trimmed_alpha.shape

    max_w = target_w - 2
    max_h = target_h - pad_bottom - 1
    if tw > max_w or th > max_h:
        s = min(max_w / tw, max_h / th)
        new_w = max(1, int(round(tw * s)))
        new_h = max(1, int(round(th * s)))
        rgba = np.dstack([trimmed_rgb, (trimmed_alpha.astype(np.uint8) * 255)])
        resized = np.array(Image.fromarray(rgba, "RGBA").resize((new_w, new_h), Image.Resampling.NEAREST))
        trimmed_rgb = resized[:, :, :3]
        trimmed_alpha = resized[:, :, 3] >= 128
        th, tw = new_h, new_w

    out_rgb = np.zeros((target_h, target_w, 3), dtype=np.uint8)
    out_alpha = np.zeros((target_h, target_w), dtype=bool)
    dst_x = (target_w - tw) // 2
    dst_y = target_h - pad_bottom - th
    out_rgb[dst_y:dst_y + th, dst_x:dst_x + tw] = trimmed_rgb
    out_alpha[dst_y:dst_y + th, dst_x:dst_x + tw] = trimmed_alpha

    # Remove isolated 1px noise speckles (check 8-neighborhood so diagonal strokes like 'Z' stay intact)
    clean_alpha = out_alpha.copy()
    for y in range(target_h):
        for x in range(target_w):
            if not out_alpha[y, x]:
                continue
            nbr = 0
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    if dy == 0 and dx == 0:
                        continue
                    ny, nx = y + dy, x + dx
                    if 0 <= ny < target_h and 0 <= nx < target_w and out_alpha[ny, nx]:
                        nbr += 1
            if nbr == 0:
                clean_alpha[y, x] = False

    info = {
        "mask_mode": mask_mode,
        "estimated_pitch_px": round(float(est_pitch), 2),
        "used_pitch_px": round(float(pitch), 2),
        "phase_xy": [round(float(ox), 2), round(float(oy), 2)],
        "native_bbox_cells": [int(tw), int(th)],
    }
    return out_rgb, clean_alpha, info


# ============================================================================
# 3. Chroma-Preserving Distance-Merged Palette Quantizer
# ============================================================================

def quantize_palette_distinct(
    frames_rgb: list[np.ndarray],
    frames_alpha: list[np.ndarray],
    max_colors: int = 8,
    merge_dist: float = 26.0,
) -> tuple[list[np.ndarray], list[tuple[int, int, int]]]:
    fg_list = [rgb[a] for rgb, a in zip(frames_rgb, frames_alpha) if np.any(a)]
    if not fg_list:
        h, w = frames_alpha[0].shape
        return [np.zeros((h, w), dtype=np.uint8) for _ in frames_rgb], [(0, 0, 0)]

    all_fg = np.concatenate(fg_list, axis=0)
    bucketed = (all_fg // 4) * 4 + 2
    counts = Counter(tuple(int(c) for c in px) for px in bucketed)

    def color_dist(c1: np.ndarray, c2: np.ndarray) -> float:
        d = c1 - c2
        rmean = 0.5 * (c1[0] + c2[0])
        return math.sqrt(
            (2.0 + rmean / 256.0) * d[0] * d[0]
            + 4.0 * d[1] * d[1]
            + (2.0 + (255.0 - rmean) / 256.0) * d[2] * d[2]
        ) / 2.2

    clusters: list[list] = []
    for col_tuple, cnt in counts.most_common():
        col = np.array(col_tuple, dtype=np.float64)
        best_i = -1
        best_d = merge_dist
        for i, (center, w) in enumerate(clusters):
            d = color_dist(col, center)
            if d < best_d:
                best_d = d
                best_i = i
        if best_i >= 0:
            c_old, w_old = clusters[best_i]
            w_new = w_old + cnt
            clusters[best_i] = [(c_old * w_old + col * cnt) / w_new, w_new]
        else:
            clusters.append([col, float(cnt)])

    while len(clusters) > max_colors:
        best_pair = (0, 1)
        best_cost = 1e18
        for i in range(len(clusters)):
            for j in range(i + 1, len(clusters)):
                d = color_dist(clusters[i][0], clusters[j][0])
                min_w = min(clusters[i][1], clusters[j][1])
                cost = d * (1.0 + 0.15 * math.log1p(min_w))
                if cost < best_cost:
                    best_cost = cost
                    best_pair = (i, j)
        i, j = best_pair
        ci, wi = clusters[i]
        cj, wj = clusters[j]
        clusters[i] = [(ci * wi + cj * wj) / (wi + wj), wi + wj]
        clusters.pop(j)

    clusters.sort(key=lambda item: float(0.299 * item[0][0] + 0.587 * item[0][1] + 0.114 * item[0][2]))

    palette: list[tuple[int, int, int]] = [(0, 0, 0)]
    pal_arr = []
    for center, _ in clusters:
        rgb_t = (
            int(np.clip(round(center[0]), 0, 255)),
            int(np.clip(round(center[1]), 0, 255)),
            int(np.clip(round(center[2]), 0, 255)),
        )
        palette.append(rgb_t)
        pal_arr.append(np.array(rgb_t, dtype=np.float64))

    frames_idx: list[np.ndarray] = []
    for rgb, alpha in zip(frames_rgb, frames_alpha):
        h, w = alpha.shape
        idx = np.zeros((h, w), dtype=np.uint8)
        coords = np.argwhere(alpha)
        for py, px in coords:
            c = rgb[py, px].astype(np.float64)
            best_k = 1
            best_d = 1e18
            for k, pcol in enumerate(pal_arr, start=1):
                d = color_dist(c, pcol)
                if d < best_d:
                    best_d = d
                    best_k = k
            idx[py, px] = best_k
        frames_idx.append(idx)

    return frames_idx, palette


def slice_grid_sheet(img: Image.Image, cols: int, rows: int) -> list[Image.Image]:
    w, h = img.size
    cw, ch = w // cols, h // rows
    mx = max(2, int(cw * 0.02))
    my = max(2, int(ch * 0.02))
    out: list[Image.Image] = []
    for r in range(rows):
        for c in range(cols):
            x0, y0 = c * cw, r * ch
            out.append(img.crop((x0 + mx, y0 + my, x0 + cw - mx, y0 + ch - my)))
    return out


def slice_2x2_sheet(img: Image.Image) -> list[Image.Image]:
    return slice_grid_sheet(img, 2, 2)


# ============================================================================
# 4. Export Formats (.tspr binary, C++ header, PNG sprites & contact sheet)
# ============================================================================

def rgb888_to_rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def export_tspr(path: Path, frames: list[np.ndarray], palette: list[tuple[int, int, int]], fps: int = 4) -> None:
    h, w = frames[0].shape
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as f:
        f.write(struct.pack("<4sHHBBBB", b"TSPR", w, h, len(frames), fps, len(palette), 0))
        for r, g, b in palette:
            f.write(struct.pack("<H", rgb888_to_rgb565(r, g, b)))
        for frame in frames:
            f.write(frame.astype(np.uint8).tobytes())


def export_cpp_header(
    path: Path,
    symbol_prefix: str,
    frames: list[np.ndarray],
    palette: list[tuple[int, int, int]],
    frame_names: Iterable[str],
) -> None:
    h, w = frames[0].shape
    names = list(frame_names)
    lines = [
        "#pragma once",
        "#include <cstdint>",
        "",
        "// Auto-generated by tools/asset_pipeline.py from Nano Banana source art.",
        "// Index 0 is always transparent.",
        "",
        "namespace tama::assets {",
        "",
        f"constexpr uint16_t {symbol_prefix}_WIDTH = {w};",
        f"constexpr uint16_t {symbol_prefix}_HEIGHT = {h};",
        f"constexpr uint8_t {symbol_prefix}_FRAME_COUNT = {len(frames)};",
        f"constexpr uint8_t {symbol_prefix}_PALETTE_SIZE = {len(palette)};",
        "",
        f"constexpr uint16_t {symbol_prefix}_PALETTE_RGB565[{len(palette)}] = {{",
    ]
    for idx, (r, g, b) in enumerate(palette):
        c565 = rgb888_to_rgb565(r, g, b)
        lines.append(f"    0x{c565:04X}, // [{idx:2d}] #{r:02X}{g:02X}{b:02X}")
    lines.append("};")
    lines.append("")

    for f_idx, frame in enumerate(frames):
        fname = names[f_idx] if f_idx < len(names) else f"FRAME_{f_idx}"
        lines.append(f"constexpr uint8_t {symbol_prefix}_{fname}[{w * h}] = {{")
        flat = frame.reshape(-1)
        for row_start in range(0, len(flat), 16):
            chunk = flat[row_start:row_start + 16]
            lines.append("    " + ", ".join(f"{int(v):2d}" for v in chunk) + ",")
        lines.append("};")
        lines.append("")

    lines.append(f"constexpr const uint8_t* {symbol_prefix}_FRAMES[{len(frames)}] = {{")
    for f_idx in range(len(frames)):
        fname = names[f_idx] if f_idx < len(names) else f"FRAME_{f_idx}"
        lines.append(f"    {symbol_prefix}_{fname},")
    lines.append("};")
    lines.append("")
    lines.append("} // namespace tama::assets")
    lines.append("")

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines), encoding="utf-8")


def save_clean_sprite_png(path: Path, frame: np.ndarray, palette: list[tuple[int, int, int]], scale: int = 1) -> None:
    h, w = frame.shape
    rgba = np.zeros((h, w, 4), dtype=np.uint8)
    for y in range(h):
        for x in range(w):
            idx = int(frame[y, x])
            if idx > 0:
                r, g, b = palette[idx]
                rgba[y, x] = (r, g, b, 255)
    img = Image.fromarray(rgba, mode="RGBA")
    if scale > 1:
        img = img.resize((w * scale, h * scale), Image.Resampling.NEAREST)
    path.parent.mkdir(parents=True, exist_ok=True)
    img.save(path)


def save_contact_sheet_png(path: Path, frames: list[np.ndarray], palette: list[tuple[int, int, int]], scale: int = 8) -> None:
    h, w = frames[0].shape
    pad = 4
    total_w = len(frames) * (w + pad) + pad
    total_h = h + 2 * pad
    out = np.zeros((total_h, total_w, 3), dtype=np.uint8)
    for y in range(total_h):
        for x in range(total_w):
            out[y, x] = (24, 28, 36) if ((x // 2 + y // 2) % 2 == 0) else (32, 36, 46)
    for i, frame in enumerate(frames):
        ox = pad + i * (w + pad)
        oy = pad
        for y in range(h):
            for x in range(w):
                idx = int(frame[y, x])
                if idx > 0:
                    out[oy + y, ox + x] = palette[idx]
    img = Image.fromarray(out, mode="RGB").resize((total_w * scale, total_h * scale), Image.Resampling.NEAREST)
    path.parent.mkdir(parents=True, exist_ok=True)
    img.save(path)


def main() -> None:
    parser = argparse.ArgumentParser(description="Clean Nano Banana pixel art and export ESP32-S3 sprite assets.")
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--mode", choices=["single", "sheet2x2", "sheet4x3"], default="sheet2x2")
    parser.add_argument("--size", type=int, default=32)
    parser.add_argument("--colors", type=int, default=8)
    parser.add_argument("--bg-tol", type=float, default=68.0)
    parser.add_argument("--pitch", type=float, default=None, help="Optional fixed native pixel pitch in raw px")
    parser.add_argument("--out-dir", required=True, type=Path)
    parser.add_argument("--header-out", type=Path)
    parser.add_argument("--prefix", default="MOCHI")
    args = parser.parse_args()

    if not (1 <= args.size <= 48):
        raise SystemExit(f"ERROR: --size 必须在 1..48 之间（当前 {args.size}），推荐 32。")
    if not (1 <= args.colors <= 31):
        raise SystemExit(f"ERROR: --colors 为可见色上限，必须在 1..31 之间（另加 1 个透明槽合计 2..32，当前 {args.colors}）。")

    raw_img = Image.open(args.input)
    if args.mode == "sheet4x3":
        raw_frames = slice_grid_sheet(raw_img, 4, 3)
        frame_names = [
            f"{st}_{act}"
            for st in ("BABY", "CHILD", "ADULT")
            for act in ("IDLE", "HAPPY", "EAT", "SLEEP")
        ]
    elif args.mode == "sheet2x2":
        raw_frames = slice_2x2_sheet(raw_img)
        frame_names = ["IDLE", "HAPPY", "EAT", "SLEEP"]
    else:
        raw_frames = [raw_img]
        frame_names = ["IDLE"]

    rgb0, alpha0, info0 = sample_frame_on_native_grid(
        raw_frames[0], target_w=args.size, target_h=args.size, bg_tol=args.bg_tol, forced_pitch=args.pitch
    )
    shared_pitch = args.pitch if args.pitch is not None else info0["used_pitch_px"]

    frames_rgb = [rgb0]
    frames_alpha = [alpha0]
    frame_infos = [{"name": frame_names[0], **info0}]
    for fname, rf in zip(frame_names[1:], raw_frames[1:]):
        rgbi, alphai, infoi = sample_frame_on_native_grid(
            rf, target_w=args.size, target_h=args.size, bg_tol=args.bg_tol, forced_pitch=shared_pitch
        )
        frames_rgb.append(rgbi)
        frames_alpha.append(alphai)
        frame_infos.append({"name": fname, **infoi})

    frames_idx, palette = quantize_palette_distinct(
        frames_rgb, frames_alpha, max_colors=args.colors, merge_dist=26.0
    )

    if len(palette) < 2 or len(palette) > 32:
        raise SystemExit(f"ERROR: 导出调色板总槽数 {len(palette)} 超出合法范围 2..32，请检查原图前景或 --bg-tol。")
    blank_frames = [fname for fname, fr in zip(frame_names, frames_idx) if int(np.count_nonzero(fr)) == 0]
    if blank_frames:
        raise SystemExit(
            f"ERROR: 检测到全透明空白帧 {blank_frames}（导入后该动作会导致宠物消失）。"
            f"请检查分格图是否留白/背景色与宠物主体过于接近，或适当降低 --bg-tol。"
        )

    args.out_dir.mkdir(parents=True, exist_ok=True)
    if args.mode in ("sheet2x2", "sheet4x3"):
        export_tspr(args.out_dir / f"{args.prefix.lower()}.tspr", frames_idx, palette)
    else:
        print("NOTE: --mode single 仅输出 1 帧预览图，不会导出 .tspr（社区 .tspr 需 4 帧 sheet2x2 或 12 帧 sheet4x3）。")
    if args.header_out:
        export_cpp_header(args.header_out, args.prefix, frames_idx, palette, frame_names)

    for fname, frame in zip(frame_names, frames_idx):
        save_clean_sprite_png(args.out_dir / f"{args.prefix.lower()}_{fname.lower()}_{args.size}px.png", frame, palette, scale=1)
        save_clean_sprite_png(args.out_dir / f"{args.prefix.lower()}_{fname.lower()}_x8.png", frame, palette, scale=8)

    save_contact_sheet_png(args.out_dir / f"{args.prefix.lower()}_sheet_clean_x8.png", frames_idx, palette, scale=8)

    meta = {
        "input": str(args.input),
        "mode": args.mode,
        "shared_pitch_px": shared_pitch,
        "sprite_size": [args.size, args.size],
        "frame_count": len(frames_idx),
        "frames": frame_infos,
        "palette_size": len(palette),
        "palette_hex": [f"#{r:02X}{g:02X}{b:02X}" for r, g, b in palette],
    }
    (args.out_dir / f"{args.prefix.lower()}_meta.json").write_text(
        json.dumps(meta, indent=2), encoding="utf-8"
    )
    print(json.dumps(meta, indent=2))


if __name__ == "__main__":
    main()
