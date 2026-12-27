#!/usr/bin/env python3
"""
ESP32-MochiBit OTA Release Packer & Binary Descriptor Inspector.

Zero third-party dependencies (Python 3 standard library only).
Inspects a compiled ESP-IDF *_app.bin directly at:
  - 0x000: ESP image magic (0xE9) & chip_id (uint16 LE at 0x0C)
  - 0x020: esp_app_desc_t (magic 0xABCD5432, version[32] at 0x30)
  - 0x120: MochiBoardDesc (.rodata_custom_desc: magic "MOCH", format_ver=1, board_id[32])

Then emits a versioned copy `<board_id>_v<version>_app.bin` and updates `<out_dir>/latest.json`
for either local LAN testing (http://192.168.x.x:8765/ota/latest.json) or GitHub Pages deployment.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import struct
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, Tuple
from urllib import error as urlerror
from urllib import parse as urlparse
from urllib import request as urlrequest

ESP_IMG_MAGIC = 0xE9
ESP_APP_DESC_MAGIC = 0xABCD5432
MOCHI_BOARD_DESC_MAGIC = 0x4D4F4348  # "MOCH"
MOCHI_BOARD_DESC_VER = 1

OFFSET_CHIP_ID = 0x0C
OFFSET_SEG0_LEN = 0x1C
OFFSET_APP_DESC = 0x20
OFFSET_APP_VERSION = 0x30
OFFSET_BOARD_DESC = 0x120
MIN_PROBE_BYTES = 0x148


class ImageInspectError(ValueError):
    """Raised when an input .bin is not a valid MochiBit OTA app image."""


BOARD_ID_RE = re.compile(r"[a-z0-9_-]{1,31}")
VERSION_RE = re.compile(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(?:-([0-9A-Za-z-]+(?:\.[0-9A-Za-z-]+)*))?")
SHA256_RE = re.compile(r"[0-9a-fA-F]{64}")


def parse_semver(version: str) -> Tuple[int, int, int, int, Tuple[Tuple[int, Any], ...]]:
    """Parse SemVer 2.0.0 version into a total-order comparison key (rc.10 > rc.2, stable > prerelease)."""
    m = VERSION_RE.fullmatch(version)
    if not m or len(version) > 31:
        raise ImageInspectError(f"invalid firmware version {version!r}")
    major, minor, patch = int(m.group(1)), int(m.group(2)), int(m.group(3))
    pre = m.group(4)
    if pre is None:
        return (major, minor, patch, 1, ())
    parts = []
    for ident in pre.split("."):
        if ident.isdigit():
            if len(ident) > 1 and ident[0] == "0":
                raise ImageInspectError(f"invalid leading-zero numeric prerelease identifier in {version!r}")
            # SemVer 2.0.0 §11.4.1 & §11.4.3: numeric identifiers compare as integers and sort lower than alphanumeric
            parts.append((0, int(ident)))
        else:
            parts.append((1, ident))
    return (major, minor, patch, 0, tuple(parts))


def validate_existing_manifest(prev: Any, source_label: str) -> Dict[str, Any]:
    """Strictly validate an existing schema v1 latest.json before merging or comparing."""
    if not isinstance(prev, dict):
        raise ImageInspectError(f"existing manifest is not a JSON object: {source_label}")
    sv = prev.get("schema_version")
    if type(sv) is not int or sv != 1:
        raise ImageInspectError(f"unsupported manifest schema_version={sv!r}: {source_label}")
    boards = prev.get("boards")
    if not isinstance(boards, dict):
        raise ImageInspectError(f"existing manifest missing boards object: {source_label}")
    for bid, entry in boards.items():
        if not isinstance(bid, str) or not BOARD_ID_RE.fullmatch(bid):
            raise ImageInspectError(f"existing manifest has invalid board key {bid!r}: {source_label}")
        if not isinstance(entry, dict):
            raise ImageInspectError(f"existing manifest entry for {bid!r} is not an object: {source_label}")
        ver = entry.get("version")
        if not isinstance(ver, str):
            raise ImageInspectError(f"existing manifest entry for {bid!r} missing version: {source_label}")
        parse_semver(ver)
        cid = entry.get("chip_id")
        if type(cid) is not int or cid < 0 or cid > 0xFFFF:
            raise ImageInspectError(f"existing manifest entry for {bid!r} has invalid chip_id: {source_label}")
        size = entry.get("size")
        if type(size) is not int or size < MIN_PROBE_BYTES:
            raise ImageInspectError(f"existing manifest entry for {bid!r} has invalid size: {source_label}")
        sha = entry.get("sha256")
        if not isinstance(sha, str) or not SHA256_RE.fullmatch(sha):
            raise ImageInspectError(f"existing manifest entry for {bid!r} has invalid sha256: {source_label}")
        url = entry.get("url")
        try:
            parsed_url = urlparse.urlsplit(url) if isinstance(url, str) else None
            _ = parsed_url.port if parsed_url else None
        except ValueError:
            parsed_url = None
        if not parsed_url or parsed_url.scheme.lower() not in ("http", "https") or not parsed_url.hostname:
            raise ImageInspectError(f"existing manifest entry for {bid!r} has invalid url: {source_label}")
    return boards


def check_not_downgrade(candidate_version: str, live_manifest: Dict[str, Any], allow_downgrade: bool = False) -> None:
    """Refuse publishing a version strictly older than any board version served by live_manifest."""
    cand_key = parse_semver(candidate_version)
    boards = validate_existing_manifest(live_manifest, "live manifest")
    if not boards or allow_downgrade:
        return
    live_versions = [(parse_semver(entry["version"]), entry["version"]) for entry in boards.values()]
    max_key, max_ver = max(live_versions, key=lambda x: x[0])
    if cand_key < max_key:
        raise ImageInspectError(
            f"Refusing to publish v{candidate_version} over newer live Pages manifest v{max_ver}; "
            "pass --allow-downgrade (or allow_downgrade=true) if intentional."
        )


def check_not_downgrade_from_url(candidate_version: str, live_manifest_url: str, allow_downgrade: bool = False) -> None:
    """Fetch live Pages latest.json (404 = first publish -> OK) and refuse downgrade unless allow_downgrade."""
    parse_semver(candidate_version)
    if allow_downgrade:
        return
    req = urlrequest.Request(
        live_manifest_url,
        headers={"Cache-Control": "no-cache", "User-Agent": "MochiBit-OTA-Packer/1"},
    )
    try:
        with urlrequest.urlopen(req, timeout=15) as resp:
            payload = resp.read().decode("utf-8")
    except urlerror.HTTPError as exc:
        if exc.code == 404:
            return
        raise ImageInspectError(f"failed to fetch live manifest {live_manifest_url}: HTTP {exc.code}") from exc
    except OSError as exc:
        raise ImageInspectError(f"failed to fetch live manifest {live_manifest_url}: {exc}") from exc
    try:
        data = json.loads(payload)
    except json.JSONDecodeError as exc:
        raise ImageInspectError(f"live manifest at {live_manifest_url} is corrupt JSON: {exc}") from exc
    check_not_downgrade(candidate_version, data, allow_downgrade=False)


def verify_full_esp_image_structure(data: bytes) -> None:
    """Walk all ESP image segments, verify exact length, XOR checksum byte, and optional appended SHA-256."""
    seg_count = data[1]
    hash_appended = data[0x17]
    if seg_count < 1 or seg_count > 16:
        raise ImageInspectError(f"invalid ESP segment_count={seg_count}")

    offset = 24  # sizeof(esp_image_header_t)
    checksum = 0xEF
    for idx in range(seg_count):
        if offset + 8 > len(data):
            raise ImageInspectError(f"truncated segment {idx} header at offset 0x{offset:X}")
        _load_addr, seg_len = struct.unpack_from("<II", data, offset)
        offset += 8
        if offset + seg_len > len(data):
            raise ImageInspectError(
                f"truncated segment {idx}: needs {seg_len} bytes at 0x{offset:X}, file only {len(data)} bytes"
            )
        for b in data[offset : offset + seg_len]:
            checksum ^= b
        offset += seg_len

    # Pad to 16-byte boundary with 1 trailing XOR checksum byte
    pad_len = (16 - ((offset + 1) % 16)) % 16
    checksum_pos = offset + pad_len
    if checksum_pos >= len(data):
        raise ImageInspectError("truncated ESP image before XOR checksum byte")
    if data[checksum_pos] != checksum:
        raise ImageInspectError(
            f"ESP image XOR checksum mismatch (expected 0x{checksum:02X}, got 0x{data[checksum_pos]:02X})"
        )
    end_pos = checksum_pos + 1

    if hash_appended == 1:
        if end_pos + 32 != len(data):
            raise ImageInspectError(
                f"image length mismatch with appended SHA-256 (expected {end_pos + 32}, got {len(data)})"
            )
        calc = hashlib.sha256(data[:end_pos]).digest()
        if calc != data[end_pos : end_pos + 32]:
            raise ImageInspectError("ESP image appended SHA-256 mismatch")
    elif hash_appended == 0:
        if end_pos != len(data):
            raise ImageInspectError(f"image length mismatch (expected {end_pos}, got {len(data)})")
    else:
        raise ImageInspectError(f"invalid hash_appended flag {hash_appended}")


def inspect_app_bin(
    data: bytes,
    expected_board: str | None = None,
    expected_version: str | None = None,
    max_size: int | None = None,
) -> Dict[str, Any]:
    if len(data) < MIN_PROBE_BYTES:
        raise ImageInspectError(f"image too small ({len(data)} < {MIN_PROBE_BYTES} bytes)")
    if data[0] != ESP_IMG_MAGIC:
        raise ImageInspectError(f"bad ESP image magic 0x{data[0]:02X}, expected 0xE9")

    (chip_id,) = struct.unpack_from("<H", data, OFFSET_CHIP_ID)
    (seg0_len,) = struct.unpack_from("<I", data, OFFSET_SEG0_LEN)
    if seg0_len < 256 + 40:
        raise ImageInspectError(f"first segment too small ({seg0_len} bytes; is this full.bin?)")
    if seg0_len > len(data) - OFFSET_APP_DESC:
        raise ImageInspectError(f"truncated firmware image: seg0_len={seg0_len} exceeds file size {len(data)}")

    (app_magic,) = struct.unpack_from("<I", data, OFFSET_APP_DESC)
    if app_magic != ESP_APP_DESC_MAGIC:
        raise ImageInspectError(
            f"missing esp_app_desc_t at 0x20 (got 0x{app_magic:08X}; do not pass 0x0 full.bin)"
        )

    verify_full_esp_image_structure(data)

    raw_ver = data[OFFSET_APP_VERSION : OFFSET_APP_VERSION + 32]
    ver_nul = raw_ver.find(b"\x00")
    if ver_nul <= 0:
        raise ImageInspectError("malformed version string in esp_app_desc_t")
    version = raw_ver[:ver_nul].decode("ascii", errors="strict")
    parse_semver(version)

    bd_magic, bd_ver, _res = struct.unpack_from("<IHH", data, OFFSET_BOARD_DESC)
    if bd_magic != MOCHI_BOARD_DESC_MAGIC or bd_ver != MOCHI_BOARD_DESC_VER:
        raise ImageInspectError(
            f"missing or invalid MochiBoardDesc at 0x120 (magic=0x{bd_magic:08X}, ver={bd_ver})"
        )

    raw_bid = data[OFFSET_BOARD_DESC + 8 : OFFSET_BOARD_DESC + 40]
    bid_nul = raw_bid.find(b"\x00")
    if bid_nul <= 0:
        raise ImageInspectError("malformed board_id in MochiBoardDesc")
    board_id = raw_bid[:bid_nul].decode("ascii", errors="strict")
    if not BOARD_ID_RE.fullmatch(board_id):
        raise ImageInspectError(f"invalid board_id {board_id!r}")

    if max_size is not None and max_size <= 0:
        raise ImageInspectError("max_size must be greater than zero")
    if expected_board is not None and board_id != expected_board:
        raise ImageInspectError(f"board_id mismatch: expected {expected_board!r}, got {board_id!r}")
    if expected_version is not None and version != expected_version:
        raise ImageInspectError(f"version mismatch: expected {expected_version!r}, got {version!r}")
    if max_size is not None and len(data) > max_size:
        raise ImageInspectError(f"image size {len(data)} exceeds maximum {max_size}")

    return {
        "board_id": board_id,
        "version": version,
        "chip_id": chip_id,
        "size": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def pack_ota_output(
    app_bin: Path,
    out_dir: Path,
    base_url: str,
    notes: str = "",
    release_url: str = "",
    expected_board: str | None = None,
    expected_version: str | None = None,
    max_size: int | None = None,
) -> Dict[str, Any]:
    raw = app_bin.read_bytes()
    info = inspect_app_bin(raw, expected_board, expected_version, max_size)

    # Read and strictly validate any existing manifest BEFORE mutating any output files in out_dir.
    manifest_path = out_dir / "latest.json"
    manifest: Dict[str, Any] = {
        "schema_version": 1,
        "generated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "boards": {},
    }
    if manifest_path.is_file():
        try:
            prev = json.loads(manifest_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as exc:
            raise ImageInspectError(f"existing manifest is unreadable or corrupt: {manifest_path}") from exc
        manifest["boards"] = validate_existing_manifest(prev, str(manifest_path))

    out_dir.mkdir(parents=True, exist_ok=True)
    versioned_name = f"{info['board_id']}_v{info['version']}_app.bin"
    dst_bin = out_dir / versioned_name
    tmp_bin = None
    try:
        with tempfile.NamedTemporaryFile(dir=out_dir, prefix=f".{versioned_name}.", suffix=".tmp", delete=False) as tmp:
            tmp_bin = Path(tmp.name)
            tmp.write(raw)
            tmp.flush()
            os.fsync(tmp.fileno())
        os.chmod(tmp_bin, 0o644)
        os.replace(tmp_bin, dst_bin)
    finally:
        if tmp_bin is not None and tmp_bin.exists():
            tmp_bin.unlink()

    clean_base = base_url.rstrip("/")
    manifest["generated_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    manifest["boards"][info["board_id"]] = {
        "version": info["version"],
        "chip_id": info["chip_id"],
        "size": info["size"],
        "sha256": info["sha256"],
        "url": f"{clean_base}/{versioned_name}",
        "release_url": release_url,
        "notes": notes,
    }

    tmp_manifest = None
    try:
        with tempfile.NamedTemporaryFile("w", encoding="utf-8", dir=out_dir, prefix=".latest.", suffix=".tmp", delete=False) as tmp:
            tmp_manifest = Path(tmp.name)
            tmp.write(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")
            tmp.flush()
            os.fsync(tmp.fileno())
        os.chmod(tmp_manifest, 0o644)
        os.replace(tmp_manifest, manifest_path)
    finally:
        if tmp_manifest is not None and tmp_manifest.exists():
            tmp_manifest.unlink()
    return {
        "info": info,
        "bin_path": str(dst_bin),
        "manifest_path": str(manifest_path),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Inspect and package ESP32-MochiBit OTA app binary")
    parser.add_argument("--app-bin", type=Path, help="Compiled ESP-IDF app .bin file")
    parser.add_argument("--out-dir", type=Path, help="Output directory for versioned .bin + latest.json")
    parser.add_argument("--base-url", default="", help="Base URL where out-dir is served (e.g. http://192.168.x.x:8765/ota)")
    parser.add_argument("--notes", default="", help="Short release changelog shown on phone portal")
    parser.add_argument("--release-url", default="", help="Optional GitHub Release page URL")
    parser.add_argument("--inspect-only", action="store_true", help="Only verify header/descriptor and print JSON")
    parser.add_argument("--expected-board", help="Require this board descriptor")
    parser.add_argument("--expected-version", help="Require this firmware version")
    parser.add_argument("--max-size", type=int, help="Require image size at or below this positive byte count")
    parser.add_argument("--check-downgrade-url", help="Verify --expected-version is not older than live latest.json at this URL")
    parser.add_argument("--allow-downgrade", action="store_true", help="Permit publishing a version older than live Pages manifest")
    args = parser.parse_args()

    try:
        if args.check_downgrade_url:
            if not args.expected_version:
                parser.error("--expected-version is required with --check-downgrade-url")
            check_not_downgrade_from_url(args.expected_version, args.check_downgrade_url, args.allow_downgrade)
            print(f"[PASS] downgrade check passed for v{args.expected_version}")
            return 0
        if not args.app_bin:
            parser.error("--app-bin is required unless --check-downgrade-url is set")
        if args.inspect_only:
            info = inspect_app_bin(args.app_bin.read_bytes(), args.expected_board, args.expected_version, args.max_size)
            print(json.dumps(info, indent=2))
            return 0
        if not args.out_dir or not args.base_url:
            parser.error("--out-dir and --base-url are required unless --inspect-only is set")
        res = pack_ota_output(args.app_bin, args.out_dir, args.base_url, args.notes, args.release_url,
                              args.expected_board, args.expected_version, args.max_size)
    except (OSError, ImageInspectError) as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1

    info = res["info"]
    print(
        f"[PASS] board={info['board_id']} ver=v{info['version']} chip={info['chip_id']} "
        f"size={info['size']}B sha256={info['sha256'][:12]}... -> {res['manifest_path']}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
