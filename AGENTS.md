# ESP32-MochiBit Agent Guidelines

## Project Overview
ESP32-MochiBit is a portable C++17 virtual pet firmware + 1:1 browser simulator (`platform/sim_web/index.html`) supporting dual ESP32-S3 hardware boards:
- `waveshare_s3_amoled_216`: 16 MiB Flash, 8 MiB PSRAM, 480×480 QSPI CO5300 AMOLED + touch + ES8311 audio (`otadata` @ `0x19000`, `pets` LittleFS @ `0x620000` / 9.875 MiB)
- `esp32s3_st7789_240_3btn`: 4 MiB Flash, **0 PSRAM**, 240×240 SPI ST7789 + 3 GPIO buttons (`otadata` @ `0x0F000`, `pets` LittleFS @ `0x320000` / 896 KiB)

Architecture design reference (v1.3/v1.4 plugin system): `docs/v1.3-plugin-architecture-design.md`.

## Build & Verification Commands
Always run the relevant checks before committing:
- **PC C++ unit tests**:
  ```bash
  cmake -B build && cmake --build build -j && ctest --test-dir build --output-on-failure
  ```
- **Python tool tests**:
  ```bash
  python3 -m unittest discover -s tests -p "test_*.py" -v
  ```
- **Embedded Portal, Simulator & Manual JS syntax check**: extract `<script>...</script>` from `firmware/components/mochi_esp_common/src/wifi_portal.cpp`, `platform/sim_web/index.html`, and `docs/manual/index.html`, plus `docs/manual/manual-data.js`, and run `node --check`.
- **ESP-IDF v5.5.5 Dual-Board Builds** (MUST run sequentially with distinct `-B` dirs because IDF Component Manager shares `firmware/managed_components/`):
  ```bash
  source ~/esp/esp-idf/export.sh
  idf.py -C firmware -B firmware/build_waveshare_216 -DBOARD=waveshare_s3_amoled_216 build
  idf.py -C firmware -B firmware/build_st7789_240 -DBOARD=esp32s3_st7789_240_3btn build
  ```
- **Local OTA Packing**:
  ```bash
  python3 tools/pack_ota_release.py --expected-board <board> --app-bin <bin> --out-dir platform/sim_web/ota --base-url http://192.168.x.x:8765/ota --notes "..."
  ```

## Hard Engineering Invariants
1. **Binary Compatibility**: Keep partition tables (`firmware/partitions/*.csv`), 88-byte NVS `SaveRecord`, and 92-byte `.msav` v1 backup format 100% backward-compatible.
2. **Lock Ordering**:
   - `app_mutex_` → `LittleFsPetStore::io_mutex_` (never reverse)
   - `app_mutex_` → `nvs_io_mutex()` (never reverse)
   - `wifi_op_mutex_` → `state_mux_` (never reverse)
   - Never hold `app_mutex_` across `httpd_stop()` or blocking network I/O.
3. **Critical Sections (`portENTER_CRITICAL`)**: POD / fixed-size stack buffer copies ONLY. Never allocate heap memory (`std::string`, `std::vector`, `malloc`) while interrupts are disabled.
4. **LittleFS & OTA `PENDING_VERIFY` Safety**:
   - Never pass `format_if_mount_failed = true` on normal boot; only auto-format a verified 100% `0xFF` blank factory partition when `!is_ota_pending_verify()`.
   - Defer autosaves, directory creation, and stale `*.tmp` cleanup until `esp_ota_mark_app_valid_cancel_rollback()` succeeds after 3 clean DMA frames.
5. **PSRAM-less 4 MiB Headroom**: Stream large uploads in small chunks; avoid large heap spikes; verify `esp32s3_st7789_240_3btn` builds and fits comfortably inside its 1.5 MiB OTA partition.
6. **Display Font**: `glyph_5x7` folds lowercase to uppercase — any user-typed secret displayed on the watch screen (such as SoftAP WPA2-PSK password `MOCHI<4-digit-PIN>`) MUST be uppercase ASCII/digits.
7. **Portal Security & Threat Model**:
   - Personal DIY device on home LAN: **do NOT enable irreversible hardware Secure Boot / Flash Encryption eFuse**.
   - Keep WPA2-PSK SoftAP, 4-digit PIN entry → `X-Mochi-Token`, `Host`/`Origin` checks, `Cache-Control: no-store`, and custom HTML confirmation modals (avoid native `window.confirm()` for Captive Portal WebView compatibility).
   - Never send `X-Mochi-Token` to external community store URLs (`storeFetch` vs `apiFetch`).
8. **Git & Versioning**:
   - Never push to public GitHub remotes or publish public releases without explicit user confirmation.
   - Do not commit untracked build binaries (`firmware/*_full.bin`, `firmware/build_*`).
   - Bump `PROJECT_VER` in `firmware/CMakeLists.txt` (patch for fixes/tweaks, minor for feature milestones; pure doc/test edits do not bump firmware version). Use `python3 tools/release_version.py {read|check|bump --write}` to inspect/bump; pushing a bumped `PROJECT_VER` to `main` triggers `.github/workflows/release-ota.yml` to auto-tag and publish dual-board Release + Pages.
