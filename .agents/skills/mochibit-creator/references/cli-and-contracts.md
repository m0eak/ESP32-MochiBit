# ESP32-MochiBit Plugin CLI & Contract Reference

Exact constants verified against `core/assets/pet_registry.hpp`, `core/assets/pet_registry.cpp`, `core/assets/food_registry.hpp`, `core/assets/food_registry.cpp`, `core/games/game_registry.hpp`, `core/games/mochi_vm.hpp`, `core/games/mochi_vm.cpp`, `tools/asset_pipeline.py`, `tools/pack_mfd.py`, `tools/mgm_compiler.py`, `tools/pet_registry_indexer.py`, and `firmware/components/mochi_esp_common/src/wifi_portal.cpp`.

---

## 1. Category Comparison Matrix

| Property | Pet (`.tspr`) | Food (`.mfd`) | Mini-Game (`.mgm`) |
| :--- | :--- | :--- | :--- |
| Manifest filename | `mochi-pet.json` | `mochi-food.json` | `mochi-game.json` |
| Manifest binary field | `"tspr"` | `"mfd"` | `"mgm"` |
| Multi-item array key | `"pets"` (max 8/repo) | `"foods"` (max 16/repo) | `"games"` (max 8/repo) |
| GitHub / Forgejo Topic | `esp32-mochibit-pet` | `esp32-mochibit-food` | `esp32-mochibit-game` |
| ID regex (full-string) | `\A[a-z0-9_-]{1,15}\Z` | `\A[a-z0-9_-]{1,15}\Z` | `\A[a-z0-9_-]{1,15}\Z` |
| Reserved built-in IDs | `mochi` | `rice`, `drink`, `meat`, `cake` | `guess_lr` |
| Binary HUD `label` | N/A (uses `name`/`id`) | `\A[A-Z0-9 /-]{1,5}\Z` (non-blank) | `\A[A-Z0-9 /-]{1,5}\Z` (non-blank) |
| Manifest `name` | `\A[ -~]{1,15}\Z` (non-blank) | `\A[ -~]{1,15}\Z` (non-blank) | `\A[ -~]{1,15}\Z` (non-blank) |
| Max valid binary / Container cap | `27,724 B` valid / `36,940 B` cap | `824 B` valid / `2,048 B` cap | `7,552 B` valid / `8,192 B` cap |
| Device external cap | `32` (+ `mochi`) | `32` (+ 4 built-ins) | `16` (+ `guess_lr`) |
| LittleFS path | `/pets/<id>.tspr` | `/pets/foods/<id>.mfd` | `/pets/games/<id>.mgm` |
| Portal upload route (`PUT` raw bytes) | `PUT /api/pets/{id}[?name=<ENC>&overwrite=1]` | `PUT /api/foods/{id}[?overwrite=1]` | `PUT /api/games/{id}[?overwrite=1]` |
| Portal delete route | `DELETE /api/pets/{id}` | `DELETE /api/foods/{id}` | `DELETE /api/games/{id}` |

### Manifest & Portal Upload Contract Notes
- `schema_version`: integer `1` (strict `type(v) is int`).
- **Remote manifest size cap**: Both remote scanners (`--scan-github` / `--scan-forgejo`) and the embedded portal reject `mochi-*.json` larger than **`65,536 B` (64 KiB)** (separate from the **`1 MiB` / `1,048,576 B`** cap on generated `registry.json`).
- **Multi-item manifests**: Non-empty array of JSON objects, unique `id` per repo, matching binary extension (`.tspr` / `.mfd` / `.mgm`) on every entry. Root `author`, `license`, `version` inherit into entries that omit them.
- **Metadata truncation limits**: `author <= 32`, `version <= 24`, `description <= 140`, `license <= 32`, `tags` up to `8` strings (`<= 24` chars each).
- **Optional `preview`**: repo-relative path, `.png`/`.jpg`/`.jpeg`/`.webp`, `1..524,288 B` (`<= 512 KiB`).
- **Forgejo discovery**: Requires selecting the Forgejo instance as the store source (or entering its full repo URL for direct install), with browser network reachability and Forgejo `[cors]` enabled.
- **Device upload semantics**:
  - All mutating routes require `X-Mochi-Token` obtained via `POST /api/auth/unlock` (`{"pin":"XXXX"}`) and take raw binary bytes as the `PUT` body.
  - For pets, `?name=` is optional (URL-encoded when supplied; firmware sanitizes and truncates it to 8 chars), and direct `PUT /api/pets/mochi` remaps the installed ID to `mochi_ext` rather than overwriting built-in `mochi`.
  - Overwrite conflict returns `409` with JSON including `"exists": true` (plus `"error"`). Other `409` causes exist (e.g., OTA busy or storage fault), so clients must check `exists === true` before offering `?overwrite=1`.
  - Insufficient LittleFS headroom (`round_up_4k(len) + 32 KiB`) returns `507`.

---

## 2. Exact CLI Signatures

### Pet Pipeline (`tools/asset_pipeline.py` — requires Pillow + NumPy)
```bash
python3 tools/asset_pipeline.py \
  --input <path> \
  --mode <single|sheet2x2|sheet4x3> \
  [--size 32] \
  [--colors 8] \
  [--bg-tol 68.0] \
  [--pitch <px>] \
  --out-dir <dir> \
  [--header-out <path>] \
  [--prefix MOCHI]
```
- Binary dimension range: `1..48`; CLI accepts `1..48`, but pipeline padding + speckle filtering requires effective `--size >= 4` (recommended `32`).
- Cell crop margin: leave at least `max(2 px, floor(2% of cell dimension))` of solid background around all four edges of every cell (even with `--pitch 1`).
- `--colors`: visible color cap `1..31` (plus transparent slot `0` → `2..32` total).
- Emits `<prefix_lower>.tspr` ONLY for `sheet2x2` (4 frames) and `sheet4x3` (12 frames); `--mode single` emits preview PNGs only.
- Also writes `<prefix_lower>_sheet_clean_x8.png`, per-frame `_<size>px.png`/`_x8.png`, and `<prefix_lower>_meta.json`.
- Programmatic `.tspr` header: `struct.pack("<4sHHBBBB", b"TSPR", width, height, frame_count, 4, palette_size, 0)` followed by `palette_size` LE `uint16` RGB565 entries and row-major `frame_count * width * height` pixel bytes (`< palette_size`, no blank frames).

### Food Packer & Validator (`tools/pack_mfd.py` — Python stdlib only)
```bash
python3 tools/pack_mfd.py pack <spec.mfd.json> -o <dir>/<id>.mfd
python3 tools/pack_mfd.py validate <dir>/<id>.mfd
```
- `pack` exits `0` and prints `[PASS] packed ...`. `validate` exits `0` and prints JSON metadata.
- `validate` checks `food_id = Path(mfd_file).stem.lower()`, so the `.mfd` filename stem MUST equal `id`.
- Binary formula: `24 + 2*P + F*W*H` (`P in 2..16`, `F in 1..3`, `W,H in 8..16`, max valid `824 B`), IEEE CRC32 over `header[0..19] || payload[24..]`.

### Game Compiler & Validator (`tools/mgm_compiler.py` — Python stdlib only)
```bash
python3 tools/mgm_compiler.py compile <spec.mgm.json> -o <dir>/<id>.mgm
python3 tools/mgm_compiler.py validate <dir>/<id>.mgm [--id <id>]
```
- `compile` exits `0` and prints `[PASS] compiled ...`. `validate` exits `0` and prints JSON metadata.
- Always pass `--id <id>` during `validate` so slug and reserved-ID (`guess_lr`) checks run.
- Binary formula: `32 + 2*P + icon_w*icon_h + 4*S + sprite_data_size + const_size + code_size` (max valid under section caps `7,552 B`, container cap `8,192 B`), IEEE CRC32 over `header[0..27] || payload[32..]`.
- Assembler conveniences: `PUSH <int>` auto-selects `PUSH_I8`/`I16`/`I32`; `@var` resolves `vars` slot index; `$off:name` and `$len:name` resolve `consts` offset and byte length; `;` starts line comment; `label:` defines jump/call targets.

### Community Repo Validator & Indexer (`tools/pet_registry_indexer.py` — Python stdlib only)
```bash
python3 tools/pet_registry_indexer.py --validate-local <repo_dir> [--kind {auto,all,pet,food,game}]
python3 tools/pet_registry_indexer.py --scan-github --kind all --out community/registry.json
python3 tools/pet_registry_indexer.py --scan-forgejo <base_url> --kind all --out community/registry.json
```
- `--validate-local` exits `0` and prints `[PASS] ...` (validates both manifest and binary bytes for pets/foods/games).

---

## 3. MochiVM v1 Quick ABI Sheet

### Runtime Hard Budgets (Enforced on BOTH `init` and `tick`)
| Resource | Limit |
| :--- | :--- |
| `init` / `tick` instruction budget | `4,000` / `2,000` instructions |
| Callback wall-clock budget | `15 ms` (`15,000 us`) |
| Draw calls per callback | `32` calls (clipped-out draws still consume 1 call) |
| Pixels written per callback | `4,096` px (`TEXT` = `len * 35` px; `DRAW_SPRITE`/`DRAW_PET` = full clipped bounding box incl. transparent px; never clear screen with `80×68` `RECT` = `5,440` px) |
| SFX calls per callback | `2` (`sfx_id` strictly `0..4`) |
| Operand stack / Call stack / Memory | `64` words / `16` frames / `256` signed 32-bit words |
| Session hard timeout | `120 s` |
| Playfield coordinates | `x=0..79, y=12..79` (`y=0..11` reserved for host HUD; playfield is auto-cleared before each tick) |

### Opcodes
- Control: `HALT (0x00)`, `JMP u16 (0x40)`, `JZ u16 (0x41)`, `JNZ u16 (0x42)`, `CALL u16 (0x43)`, `RET (0x44)`, `SYS u8 (0x50)`
- Stack: `PUSH_I8 (0x01)`, `PUSH_I16 (0x02)`, `PUSH_I32 (0x03)`, `POP (0x04)`, `DUP (0x05)`, `SWAP (0x06)`, `OVER (0x07)`
- Arithmetic (32-bit two's complement): `ADD (0x10)`, `SUB (0x11)`, `MUL (0x12)`, `DIV (0x13)`, `MOD (0x14)`, `NEG (0x15)`, `ABS (0x16)`
- Bitwise: `AND (0x18)`, `OR (0x19)`, `XOR (0x1A)`, `SHL (0x1B)`, `SHR (0x1C)` (shift `& 31`, `SHR` arithmetic)
- Compare (`0`/`1`): `EQ (0x20)`, `NEQ (0x21)`, `LT (0x22)`, `LE (0x23)`, `GT (0x24)`, `GE (0x25)`
- Memory (`0..255`): `LOAD (0x30)` (`idx -> val`), `STORE (0x31)` (`idx val ->`, **push `index` first, then `value`**), `LOAD_I u8 (0x32)` (`-> val`), `STORE_I u8 (0x33)` (`val ->`)

### Syscalls (Push Args Left-to-Right Before `SYS <NAME>`)
| Name | ID | Stack Signature | Notes |
| :--- | :---: | :--- | :--- |
| `INPUT` | `0x01` | `() -> mask` | Host copies pending events once per tick (clearing its pending latch), so repeated `SYS INPUT` calls in the same tick return the same mask: bit0=left, bit1=right, bit2=ok, bit3=touch_down (`0` during `init`) |
| `TOUCH_X` | `0x02` | `() -> x` | `0..79` when bit3 set; `0` when no touch or during `init` |
| `TOUCH_Y` | `0x03` | `() -> y` | `12..79` when bit3 set; `0` when no touch or during `init` — always gate on `INPUT & 8` |
| `ELAPSED_MS` | `0x04` | `() -> ms` | Milliseconds since game start (`0` during `init`) |
| `RAND` | `0x05` | `(max) -> r` | `0..max-1` (`0` if `max <= 0`) |
| `PIXEL` | `0x11` | `(x, y, color)` | 1 draw call, 1 px if in bounds |
| `RECT` | `0x12` | `(x, y, w, h, color)` | Clipped to `y=12..79`, charges `cw * ch` px |
| `TEXT` | `0x13` | `(x, y, const_off, len, color)` | `0 <= len <= 16`, in `const_pool`, charges `len * 35` px |
| `DRAW_SPRITE` | `0x14` | `(sprite_idx, x, y, flip_x)` | `0 <= sprite_idx < sprite_count`; `.mgm` palette (index `0` transparent); charges clipped bounding area |
| `DRAW_PET` | `0x15` | `(frame_idx, x, y, size, flip_x)` | `size` clamped `12..32`; requires `uses_pet_sprite: true`; charges clipped bounding area |
| `SFX` | `0x20` | `(sfx_id)` | `0`=Beep, `1`=Happy, `2`=Feed, `3`=Alert, `4`=EvolveFanfare |
| `FINISH` | `0x30` | `(score, max_score)` | First call wins; `score` `0..65535`, `max_score` `1..65535`; `>= 60%` = `WIN!` |

### Color Parameter Encoding (`PIXEL` / `RECT` / `TEXT`)
- `0..9`: Firmware UI theme palette.
- `16 + idx` (`idx` in `0..palette_size-1`): Custom `.mgm` palette entry (`palette[0]` is hard-zeroed by the compiler, `MochiVM`, and `DotBlitter`, so `16` always draws RGB565 black `0x0000` for any `.mgm` pack; sprite pixel index `0` is transparent).
- Out-of-range primitive colors (e.g., `10..15`, `< 0`, or `>= 16 + palette_size`) fall back to `UI_FG`.

---

## 4. Frequent Validation / Trap Failures

| Error / Exact Trap Name | Fix |
| :--- | :--- |
| `frame X is completely blank` | Ensure every `.tspr`/`.mfd` frame has `>= 1` non-zero pixel; for `asset_pipeline.py`, keep `--size >= 4`, keep cell crop margin, or lower `--bg-tol` |
| `Icon pixel index exceeds min(palette_size, 16)` | Restrict `.mgm` `icon` `char_map` entries to palette indices `0..15` |
| `pet_sprite_not_declared` | Add `"uses_pet_sprite": true` in `.mgm.json` before calling `SYS DRAW_PET` |
| `Invalid branch/call target` | Use symbolic labels in `code`, never hardcoded byte offsets |
| `draw_call_budget_exceeded` / `pixel_budget_exceeded` | Reduce per-callback draw calls (`<= 32`) / pixels (`<= 4,096`); do not clear screen with full `RECT`; account for `TEXT` (`len * 35`) and sprite/pet bounding boxes |
| `div_by_zero` / `int32_div_overflow` / `mem_oob_load` / `mem_oob_store` / `stack_overflow` | Guard `DIV`/`MOD` against divisor `0` (`div_by_zero`) and `INT32_MIN / -1` (`int32_div_overflow`), push `index` BEFORE `value` for `STORE`, keep addresses in `0..255`, balance stack on every branch |
| `HTTP 409` with `{"exists":true}` | Check `exists === true` (other `409` states exist, e.g., OTA busy); confirm overwrite and retry with `?overwrite=1` |
