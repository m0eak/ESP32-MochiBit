---
name: mochibit-creator
description: >-
  Creates, packages, validates, and prepares community-ready pet (.tspr),
  food (.mfd), and MochiVM mini-game (.mgm) plugins for ESP32-MochiBit.
  Use when the user asks to create, convert, edit, debug, validate, or
  publish a custom pet, food item, or mini-game plugin for ESP32-MochiBit.
---

# ESP32-MochiBit Plugin Creator

Strictly create, build, validate, and package ESP32-MochiBit plugins (`.tspr` pets, `.mfd` foods, `.mgm` MochiVM mini-games) against the exact firmware and community store contracts.

## Global Invariants (Apply to ALL Plugin Types)

1. **Never hand-craft binaries**: Never manually compute byte sizes, RGB565 palettes, IEEE CRC32 checksums, or MochiVM jump offsets. Always generate `.tspr` / `.mfd` / `.mgm` via the repository tools in `tools/` (or verified stdlib helpers for pure-Python `.tspr` generation).
2. **Strict ID & Naming (Full-String Match, No Trailing Newlines)**:
   - `id` MUST full-string match `\A[a-z0-9_-]{1,15}\Z` (lowercase ASCII only) and MUST NOT collide with reserved built-in IDs:
     - Pet: `mochi`
     - Food: `rice`, `drink`, `meat`, `cake`
     - Game: `guess_lr`
   - HUD `label` (food & game binaries) MUST full-string match `\A[A-Z0-9 /-]{1,5}\Z` with at least one non-space character (no newlines).
   - Manifest `name` MUST full-string match `\A[ -~]{1,15}\Z` (1..15 printable ASCII chars, non-blank). Put Chinese/localized text in `description` (`<= 140` chars), never in `label` or `name`.
3. **Repo-Relative Paths & Remote Caps**:
   - Manifest `tspr` / `mfd` / `mgm` and optional `preview` paths must be relative to the plugin repo root (no leading `/`, no `..`, no URL schemes) and end with the matching binary extension (`.tspr` / `.mfd` / `.mgm`).
   - Keep `mochi-*.json` `<= 65,536 B` (remote GitHub/Forgejo scanners and the device portal enforce a 64 KiB manifest cap even though local validation does not).
   - Multi-item manifests (`pets` / `foods` / `games`) must use a non-empty JSON array of objects with unique IDs and valid binary paths/extensions on every entry.
   - Optional `preview` must be `.png`, `.jpg`, `.jpeg`, or `.webp` and `1..524,288` bytes (`<= 512 KiB`).
4. **Mandatory Verification Gate**: Do NOT report completion until every required build/validation command for that plugin type exits `0` with its expected output:
   - Pet: `tools/pet_registry_indexer.py --kind pet --validate-local <repo_dir>` exits `0` and prints `[PASS]` (validates both `mochi-pet.json` and `.tspr` bytes).
   - Food: `tools/pack_mfd.py pack` exits `0` (`[PASS]`), `tools/pack_mfd.py validate` exits `0` (JSON metadata), AND `tools/pet_registry_indexer.py --kind food --validate-local <repo_dir>` exits `0` (`[PASS]`).
   - Game: `tools/mgm_compiler.py compile` exits `0` (`[PASS]`), `tools/mgm_compiler.py validate --id <id>` exits `0` (JSON metadata), AND `tools/pet_registry_indexer.py --kind game --validate-local <repo_dir>` exits `0` (`[PASS]`).
   - If any check fails, fix and re-run until green.
5. **Progressive Reference Loading**: Load [references/cli-and-contracts.md](./references/cli-and-contracts.md) whenever checking exact limits, CLI flags, MochiVM opcodes/syscalls, or error fixes. Load ONLY the single relevant spec doc below for the requested plugin type.

---

## Workflow Router

Identify the target plugin type (`pet`, `food`, or `game`) and execute its exact workflow from the ESP32-MochiBit repository root.

### A. Create a Pet Plugin (`.tspr` + `mochi-pet.json`)

1. **Read spec**: [docs/create-pet-spec.md](../../../docs/create-pet-spec.md).
2. **Produce sprites (4 frames lightweight, or 12 frames full 3-stage `BABY`/`CHILD`/`ADULT`)**:
   - Frame order is strict:
     - 4-frame: `[IDLE, HAPPY, EAT, SLEEP]`
     - 12-frame: `[BABY_IDLE, BABY_HAPPY, BABY_EAT, BABY_SLEEP, CHILD_..., ADULT_...]`
   - Visual constraints: `32×32` recommended (`1..48` binary range; `4..48` effective `asset_pipeline.py` range), palette `2..32` slots (index `0` transparent, index `1` crisp dark outline), feet bottom-aligned, `EAT` frame has wide-open mouth with **NO food drawn**, `SLEEP` frame has closed eyes with **NO `Z` text**, **NO blank/all-transparent frame**.
   - **Path A1 — From sprite sheet image** (requires Pillow + NumPy):
     - Generate a flat `#00FF00` chroma-key `4×3` (12-frame) or `2×2` (4-frame) sprite sheet with no grid lines, borders, or text.
     - **Cell crop margin**: Leave at least `max(2 px, floor(2% of cell dimension))` of solid background around all four edges of every cell (even on native 1× sheets with `--pitch 1`, because `asset_pipeline.py` crops cell borders before sampling).
     - Run:
       ```bash
       python3 tools/asset_pipeline.py \
         --input <raw_sheet.png> \
         --mode <sheet4x3|sheet2x2> \
         --size 32 --colors 10 \
         --out-dir <out_dir> \
         --prefix <id>
       ```
     - Add `--pitch 1` if the input is already a native 1× pixel sheet (`128×96` for 4×3 or `64×64` for 2×2).
     - Never use `--mode single` when producing `.tspr`: `--mode single` only emits preview PNGs and does **not** write `<id>.tspr`.
     - Inspect `<out_dir>/<id>_sheet_clean_x8.png` to confirm clean alpha, no mixels, and distinct `EAT`/`SLEEP` poses.
   - **Path A2 — Programmatic pixel script** (when no image generator is available):
     - Build 4 or 12 row-major indexed frames (`W×H`, recommend `32×32`; `0` = transparent; every pixel `< palette_size`; `>= 1` non-zero pixel per frame; `2..32` RGB565 palette entries).
     - Pack header with `struct.pack("<4sHHBBBB", b"TSPR", width, height, frame_count, 4, palette_size, 0)` (`fps=4`, `reserved=0`), followed by `palette_size` little-endian `uint16` RGB565 entries and `frame_count * width * height` pixel bytes (exact size `12 + 2*P + F*W*H`, max valid `27,724 B`, container cap `36,940 B`).
3. **Prepare community repo directory**:
   - Place `<id>.tspr`, optional `preview.png` (`<= 512 KiB`), and `mochi-pet.json` (`schema_version: 1`, `tspr: "<id>.tspr"`, `<= 65,536 B`; multi-pet uses `pets` array max 8).
4. **Verify**:
   ```bash
   python3 tools/pet_registry_indexer.py --kind pet --validate-local <repo_dir>
   ```
   - Publish topic: `esp32-mochibit-pet`.

---

### B. Create a Food Plugin (`.mfd` + `mochi-food.json`)

1. **Read spec & template**: [docs/create-food-spec.md](../../../docs/create-food-spec.md) and [examples/foods/ramen.mfd.json](../../../examples/foods/ramen.mfd.json).
2. **Author `<id>.mfd.json`**:
   - `id`: strict full-string slug (never `rice`, `drink`, `meat`, `cake`).
   - `label`: full-string `1..5` uppercase ASCII `[A-Z0-9 /-]` (non-blank, no trailing newline).
   - `category`: `"meal"` (`0`, refused when `hunger >= 100`) or `"snack"` (`1`, refused only when `hunger >= 100 && happiness >= 100`). Note when testing: eggs, angels, and sleeping pets refuse both categories regardless of fullness.
   - Gains: `hunger_gain` `0..40`, `happy_gain` `0..25`, `energy_gain` `0..15`, and `hunger_gain + happy_gain + energy_gain > 0`.
   - Geometry & art: `width`/`height` in `8..16` (recommend `12×12`), `palette` `2..16` `#RRGGBB` strings (set slot `0` to `"#000000"`; pixel index `0` is always transparent), `frames` `1..3`. Every ASCII frame MUST have exactly `height` rows, every row MUST have exactly `width` characters (`.`/space = `0`, `1..9`/`a..f` = `1..15`), every pixel index MUST be `< len(palette)`, and each frame MUST contain at least one non-zero pixel.
   - Prefer 3 frames showing `full → bitten → remnant` (1-frame and 2-frame packs rely on engine right-to-left width clipping).
3. **Pack & validate binary (Python stdlib only)**:
   ```bash
   python3 tools/pack_mfd.py pack <id>.mfd.json -o <repo_dir>/<id>.mfd
   python3 tools/pack_mfd.py validate <repo_dir>/<id>.mfd
   ```
   - **Important**: `pack_mfd.py validate` derives `food_id` from the `.mfd` filename stem (lowercased). Always name the file `<id>.mfd`. `pack` prints `[PASS]`; `validate` exits `0` and prints JSON metadata.
4. **Write `mochi-food.json` & optional `preview.png`**:
   - Set `schema_version: 1`, `id`, `name` (`1..15` printable ASCII), `mfd: "<id>.mfd"`, `author`, `version`, `description`, `tags`, `license` (`<= 65,536 B`; multi-food uses `foods` array, max 16).
   - Optionally render an upscaled crisp `preview.png` (`<= 512 KiB`) from frame 0.
5. **Verify**:
   ```bash
   python3 tools/pet_registry_indexer.py --kind food --validate-local <repo_dir>
   ```
   - Publish topic: `esp32-mochibit-food`.

---

### C. Create a Mini-Game Plugin (`.mgm` + `mochi-game.json`)

1. **Read spec & template**: [docs/create-game-spec.md](../../../docs/create-game-spec.md) and [examples/games/catch.mgm.json](../../../examples/games/catch.mgm.json). Consult [references/cli-and-contracts.md](./references/cli-and-contracts.md) for exact opcodes, syscalls, color indices, and VM budgets.
2. **Design within MochiVM v1 hard constraints**:
   - **Playfield**: Draw strictly inside `x=0..79, y=12..79` (`y=0..11` is host HUD). The host clears the playfield before each tick — **never** draw a full-playfield `80×68` `RECT` (that single call costs `5,440` px > `4,096` px and traps immediately!).
   - **Controls**: Must be 100% playable with 3 buttons (`SYS INPUT`: bit0=left, bit1=right, bit2=ok). The host copies pending events into each tick (clearing its pending latch), so repeated `SYS INPUT` calls within the same tick return the same bitmask; during `init`, `INPUT`/`TOUCH_X`/`TOUCH_Y`/`ELAPSED_MS` all return `0`. Touch (`bit3`) is optional enhancement only — always gate `SYS TOUCH_X` / `SYS TOUCH_Y` on `(INPUT & 8) != 0` because `TOUCH_Y` returns `0` when no touch is active.
   - **Binary & Asset Limits**:
     - `code`: `1..3,072 B`; `consts`: ASCII strings totaling `<= 512 B`.
     - `icon`: `8..16` × `8..16`, non-blank, pixel indices MUST be `< min(palette_size, 16)`.
     - `palette`: `2..32` `#RRGGBB` entries (compiler forces slot `0` to transparent / `0x0000`).
     - `sprites`: `0..8` sprites, each `1..24` × `1..24`, every pixel `< palette_size`, total `sprite_data <= 3,584 B`. At runtime `DRAW_SPRITE` traps unless `0 <= sprite_idx < sprite_count`.
     - If calling `SYS DRAW_PET`, set `"uses_pet_sprite": true` in JSON (otherwise VM traps with `pet_sprite_not_declared`).
   - **Runtime safety & budgets** (a trap immediately faults the game as `ERR` until overwrite/reboot):
     - Explicitly initialize every `vars` memory slot (`0..255`) in `init`.
     - Remember **`STORE` stack order**: push `index` FIRST, then `value` SECOND (`index value ->`).
     - End both `init` and `tick` cleanly with `HALT`; keep operand stack (`max 64`) balanced across all branches; keep call depth `<= 16`.
     - Guard every `DIV`/`MOD` against divisor `0` (and `INT32_MIN / -1`).
     - Both `init` and `tick` enforce per-callback limits: `init <= 4,000` insns, `tick <= 2,000` insns, `<= 15 ms` wall clock, `<= 32` draw calls (clipped-out draws still count as 1 call!), `<= 4,096` pixels (`TEXT` charges `len * 35` px with `len <= 16`; `DRAW_SPRITE` and `DRAW_PET` charge their full clipped bounding area including transparent pixels), `<= 2` `SYS SFX` (`sfx_id` strictly `0..4`).
     - Call `SYS FINISH` once with `(score, max_score)` where `max_score` reflects real gameplay difficulty: firmware uses unified **60% win threshold** (`score * 100 >= max_score * 60` → 2.0s `WIN!` + anti-misclick guard; `< 60%` → 1.4s `TRY!` + anti-misclick guard).
3. **Compile & statically validate (Python stdlib only)**:
   ```bash
   python3 tools/mgm_compiler.py compile <id>.mgm.json -o <repo_dir>/<id>.mgm
   python3 tools/mgm_compiler.py validate <repo_dir>/<id>.mgm --id <id>
   ```
   - `compile` prints `[PASS]`; `validate` exits `0` and prints JSON metadata.
4. **Runtime sanity audit (Required!)**:
   - `mgm_compiler.py validate` is **static-only** (it does NOT execute bytecode). Before finishing, trace or dry-run `init` and `tick`:
     - Verify every branch preserves stack height and reaches `HALT`, and every `STORE` pushes `index` before `value`.
     - Sum worst-case per-frame draw calls (`<= 32`), pixel count (`<= 4,096` including sprite/pet bounding areas and `TEXT` `len * 35`), and SFX calls (`<= 2`).
     - Verify `FINISH` pushes `score` first, `max_score` second, followed by `SYS FINISH` and `HALT`.
     - If working inside the ESP32-MochiBit repo with a local C++ build or browser simulator (`platform/sim_web/index.html`), test-load the `.mgm` when feasible.
5. **Write `mochi-game.json` & optional `preview.png`**:
   - Set `schema_version: 1`, `id`, `name` (`1..15` printable ASCII), `mgm: "<id>.mgm"`, `author`, `version`, `description`, `tags`, `license` (`<= 65,536 B`; multi-game uses `games` array, max 8).
6. **Verify**:
   ```bash
   python3 tools/pet_registry_indexer.py --kind game --validate-local <repo_dir>
   ```
   - Publish topic: `esp32-mochibit-game`.

---

## Deliverable Checklist

When delivering a plugin to the user, report:
1. Generated file paths (`<id>.<tspr|mfd|mgm>`, source JSON/sheet if applicable, `mochi-<kind>.json`, `preview.png`).
2. Exact binary size and verification results (exit `0` + JSON metadata from standalone `validate` for food/game, and `[PASS]` from `pack`/`compile` and `pet_registry_indexer.py --validate-local`).
3. How to test/install:
   - **Browser simulator**: Load directly in `platform/sim_web/index.html`.
   - **Device portal**: Unlock with 4-digit screen PIN → **本机管理 → 宠物/食物/小游戏** to upload, or publish to a public GitHub repo with the matching topic (`esp32-mochibit-pet` / `esp32-mochibit-food` / `esp32-mochibit-game`) and install via **社区商店** (for self-hosted Forgejo, configure the Forgejo base URL as the store source or enter the full repo URL with browser CORS enabled).
