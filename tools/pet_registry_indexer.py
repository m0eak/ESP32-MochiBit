#!/usr/bin/env python3
"""
ESP32-MochiBit Community Plugin Registry Validator & GitHub/Forgejo Topic Indexer.

Supports all 3 plugin categories with zero third-party dependencies (Python 3 stdlib only):
  - pet  (Topic: esp32-mochibit-pet,  manifest: mochi-pet.json,  binary: .tspr)
  - food (Topic: esp32-mochibit-food, manifest: mochi-food.json, binary: .mfd)
  - game (Topic: esp32-mochibit-game, manifest: mochi-game.json, binary: .mgm)

Modes:
  1) Validate a local plugin repository (auto-detects manifest or pass --kind):
       python3 tools/pet_registry_indexer.py --validate-local /path/to/repo

  2) Scan GitHub repositories by topic and emit registry.json:
       python3 tools/pet_registry_indexer.py --scan-github --kind all --out community/registry.json

  3) Scan a Forgejo/Gitea instance and emit unified registry.json:
       python3 tools/pet_registry_indexer.py --scan-forgejo http://192.168.x.x:3333 --kind all --out community/registry.json
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import posixpath
import re
import struct
import sys
import urllib.error
import urllib.parse
import urllib.request
import zlib
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

import mgm_compiler  # noqa: E402
import pack_mfd  # noqa: E402

DEFAULT_TOPIC = "esp32-mochibit-pet"
MANIFEST_FILENAME = "mochi-pet.json"

MAX_TSPR_BYTES = 36940
MAX_MFD_BYTES = 2048
MAX_MGM_BYTES = 8192
MAX_PREVIEW_BYTES = 512 * 1024
MAX_PETS_PER_REPO = 8
# Shared size contract with embedded portal storeFetch() cap (1 MiB in browser RAM)
MAX_REGISTRY_JSON_BYTES = 1024 * 1024

SLUG_RE = re.compile(r"^[a-z0-9_-]{1,15}\Z")
ASCII_NAME_RE = re.compile(r"^[ -~]{1,15}\Z")
RESERVED_IDS = {"mochi"}
ALLOWED_PREVIEW_EXTS = {".png", ".jpg", ".jpeg", ".webp"}

KIND_ORDER = ("pet", "food", "game")
KIND_SPECS: Dict[str, Dict[str, Any]] = {
    "pet": {
        "topic": "esp32-mochibit-pet",
        "manifest": "mochi-pet.json",
        "array_key": "pets",
        "count_key": "pet_count",
        "bin_field": "tspr",
        "ext": ".tspr",
        "max_bytes": MAX_TSPR_BYTES,
        "reserved": {"mochi"},
        "max_per_repo": MAX_PETS_PER_REPO,
    },
    "food": {
        "topic": "esp32-mochibit-food",
        "manifest": "mochi-food.json",
        "array_key": "foods",
        "count_key": "food_count",
        "bin_field": "mfd",
        "ext": ".mfd",
        "max_bytes": MAX_MFD_BYTES,
        "reserved": set(pack_mfd.RESERVED_FOOD_IDS),
        "max_per_repo": 16,
    },
    "game": {
        "topic": "esp32-mochibit-game",
        "manifest": "mochi-game.json",
        "array_key": "games",
        "count_key": "game_count",
        "bin_field": "mgm",
        "ext": ".mgm",
        "max_bytes": MAX_MGM_BYTES,
        "reserved": set(mgm_compiler.RESERVED_GAME_IDS),
        "max_per_repo": 8,
    },
}


class ValidationError(ValueError):
    """Raised when a community plugin manifest or binary violates firmware constraints."""


def _get_kind_spec(kind: str) -> Dict[str, Any]:
    if kind not in KIND_SPECS:
        raise ValidationError(f"unsupported plugin kind {kind!r} (expected one of {KIND_ORDER})")
    return KIND_SPECS[kind]


def validate_tspr_bytes(data: bytes) -> Dict[str, Any]:
    """
    Validate a .tspr binary using the exact same rules enforced by C++
    tama::assets::parse_tspr_pack() in core/assets/pet_registry.hpp.
    """
    if len(data) < 12:
        raise ValidationError(f"tspr too small ({len(data)} bytes < 12 header bytes)")
    if len(data) > MAX_TSPR_BYTES:
        raise ValidationError(f"tspr exceeds firmware cap ({len(data)} > {MAX_TSPR_BYTES} bytes)")
    if data[:4] != b"TSPR":
        raise ValidationError(f"invalid magic {data[:4]!r}, expected b'TSPR'")

    width, height, frame_count, fps, palette_size, _reserved = struct.unpack("<HHBBBB", data[4:12])
    if width < 1 or width > 48 or height < 1 or height > 48:
        raise ValidationError(f"invalid dimensions {width}x{height} (must be 1..48)")
    if frame_count not in (4, 12):
        raise ValidationError(f"invalid frame_count={frame_count} (must be strictly 4 or 12)")
    if palette_size < 2 or palette_size > 32:
        raise ValidationError(f"invalid palette_size={palette_size} (must be 2..32)")

    pal_bytes = palette_size * 2
    frame_pixels = width * height
    expected_len = 12 + pal_bytes + frame_count * frame_pixels
    if len(data) != expected_len:
        raise ValidationError(
            f"exact byte length mismatch: got {len(data)}, expected {expected_len} "
            f"(12 + 2*{palette_size} + {frame_count}*{width}*{height})"
        )

    pixel_offset = 12 + pal_bytes
    for fi in range(frame_count):
        start = pixel_offset + fi * frame_pixels
        frame = data[start : start + frame_pixels]
        max_px = max(frame)
        if max_px >= palette_size:
            raise ValidationError(
                f"frame {fi} contains out-of-range palette index {max_px} >= palette_size {palette_size}"
            )
        if max_px == 0:
            raise ValidationError(f"frame {fi} is completely blank/transparent")

    return {
        "width": width,
        "height": height,
        "frames": frame_count,
        "fps": fps,
        "palette_size": palette_size,
        "size_bytes": len(data),
        "crc32": f"{zlib.crc32(data) & 0xFFFFFFFF:08x}",
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def validate_mfd_bytes(data: bytes, food_id: Optional[str] = None) -> Dict[str, Any]:
    """Validate a .mfd v1 food plugin binary using pack_mfd.validate_mfd()."""
    try:
        info = pack_mfd.validate_mfd(data, food_id=food_id)
    except ValueError as exc:
        raise ValidationError(str(exc)) from exc
    return {
        "category": info["category"],
        "hunger_gain": info["hunger_gain"],
        "happy_gain": info["happy_gain"],
        "energy_gain": info["energy_gain"],
        "width": info["width"],
        "height": info["height"],
        "frames": info["frame_count"],
        "palette_size": info["palette_size"],
        "label": info["label"],
        "size_bytes": len(data),
        "crc32": f"{zlib.crc32(data) & 0xFFFFFFFF:08x}",
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def validate_mgm_bytes(data: bytes, game_id: Optional[str] = None) -> Dict[str, Any]:
    """Validate a .mgm v1 MochiVM game plugin binary using mgm_compiler.validate_mgm_bytes()."""
    try:
        info = mgm_compiler.validate_mgm_bytes(data, game_id=game_id)
    except ValueError as exc:
        raise ValidationError(str(exc)) from exc
    return {
        "vm_api_version": info["vm_api_version"],
        "label": info["label"],
        "sprite_count": info["sprite_count"],
        "palette_size": info["palette_size"],
        "icon_w": info["icon_w"],
        "icon_h": info["icon_h"],
        "code_size": info["code_size"],
        "const_size": info["const_size"],
        "sprite_data_size": info["sprite_data_size"],
        "size_bytes": len(data),
        "crc32": f"{zlib.crc32(data) & 0xFFFFFFFF:08x}",
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def validate_plugin_bytes(kind: str, data: bytes, plugin_id: Optional[str] = None) -> Dict[str, Any]:
    if kind == "pet":
        return validate_tspr_bytes(data)
    if kind == "food":
        return validate_mfd_bytes(data, food_id=plugin_id)
    if kind == "game":
        return validate_mgm_bytes(data, game_id=plugin_id)
    raise ValidationError(f"unsupported plugin kind {kind!r}")


def sanitize_rel_path(raw_path: Any, field_name: str) -> str:
    if not isinstance(raw_path, str) or not raw_path.strip():
        raise ValidationError(f"missing or empty '{field_name}'")
    cleaned = raw_path.strip().replace("\\", "/")
    if cleaned.startswith("/") or "://" in cleaned or ":" in cleaned.split("/")[0]:
        raise ValidationError(f"'{field_name}' must be a repository-relative path, got {raw_path!r}")
    if ".." in cleaned.split("/"):
        raise ValidationError(f"'{field_name}' must not contain '..' path segments: {raw_path!r}")
    norm = posixpath.normpath(cleaned)
    if norm in ("", ".", "..") or norm.startswith("../") or "/../" in norm:
        raise ValidationError(f"'{field_name}' escapes repository root: {raw_path!r}")
    return norm


def normalize_manifest_entries(manifest: Any, kind: str = "pet") -> List[Dict[str, Any]]:
    """
    Accept either:
      - Single-plugin manifest object: { "schema_version": 1, "id": "...", ... }
      - Multi-plugin manifest object:  { "schema_version": 1, "author": "...", "<pets|foods|games>": [ {...}, ... ] }
    """
    spec = _get_kind_spec(kind)
    if not isinstance(manifest, dict):
        raise ValidationError(f"{spec['manifest']} root must be a JSON object")

    schema_ver = manifest.get("schema_version", 1)
    if type(schema_ver) is not int or schema_ver != 1:
        raise ValidationError(f"unsupported schema_version={schema_ver!r} (expected integer 1)")

    arr_key = spec["array_key"]
    if arr_key in manifest:
        items = manifest[arr_key]
        if not isinstance(items, list) or not items:
            raise ValidationError(f"'{arr_key}' must be a non-empty array")
        if len(items) > spec["max_per_repo"]:
            raise ValidationError(f"too many {arr_key} in one repo ({len(items)} > {spec['max_per_repo']})")
        out = []
        for idx, item in enumerate(items):
            if not isinstance(item, dict):
                raise ValidationError(f"{arr_key}[{idx}] must be a JSON object")
            merged = dict(item)
            for inherited in ("author", "license", "version"):
                if inherited not in merged and inherited in manifest:
                    merged[inherited] = manifest[inherited]
            out.append(merged)
        return out

    return [manifest]


def validate_entry_fields(entry: Dict[str, Any], kind: str = "pet") -> Dict[str, Any]:
    spec = _get_kind_spec(kind)
    item_id = entry.get("id")
    if not isinstance(item_id, str) or not SLUG_RE.match(item_id):
        raise ValidationError(
            f"invalid 'id'={item_id!r}: must match ^[a-z0-9_-]{{1,15}}$ (lowercase ASCII only)"
        )
    if item_id in spec["reserved"]:
        raise ValidationError(f"'id'={item_id!r} is reserved for built-in firmware {kind}; choose another id")

    default_name = entry.get("label") or item_id.upper()
    name = entry.get("name", default_name)
    if not isinstance(name, str) or not ASCII_NAME_RE.match(name) or not name.strip():
        raise ValidationError(
            f"invalid 'name'={name!r}: must be 1..15 printable ASCII chars for dot-matrix HUD display"
        )
    name = name.strip()

    bin_field = spec["bin_field"]
    ext = spec["ext"]
    bin_rel = sanitize_rel_path(entry.get(bin_field), bin_field)
    if not bin_rel.lower().endswith(ext):
        raise ValidationError(f"'{bin_field}' must end with {ext}, got {bin_rel!r}")

    preview_rel: Optional[str] = None
    if entry.get("preview"):
        preview_rel = sanitize_rel_path(entry["preview"], "preview")
        p_ext = posixpath.splitext(preview_rel)[1].lower()
        if p_ext not in ALLOWED_PREVIEW_EXTS:
            raise ValidationError(f"'preview' extension {p_ext!r} not in {sorted(ALLOWED_PREVIEW_EXTS)}")

    author = str(entry.get("author") or "").strip()[:32]
    version = str(entry.get("version") or "1.0.0").strip()[:24]
    description = str(entry.get("description") or "").strip()[:140]
    license_name = str(entry.get("license") or "").strip()[:32]

    raw_tags = entry.get("tags", [])
    tags: List[str] = []
    if isinstance(raw_tags, list):
        for t in raw_tags[:8]:
            if isinstance(t, str) and t.strip():
                tags.append(t.strip()[:24])

    out = {
        "kind": kind,
        "id": item_id,
        "name": name,
        "author": author,
        "version": version,
        "description": description,
        "license": license_name,
        "tags": tags,
        "bin_path": bin_rel,
        f"{bin_field}_path": bin_rel,
        "preview_path": preview_rel,
    }
    return out


def validate_pet_entry_fields(entry: Dict[str, Any]) -> Dict[str, Any]:
    """Backward-compatible helper for pet manifest entries."""
    return validate_entry_fields(entry, kind="pet")


def _validate_local_kind(repo_dir: Path, kind: str) -> List[Dict[str, Any]]:
    spec = _get_kind_spec(kind)
    manifest_name = spec["manifest"]
    manifest_path = repo_dir / manifest_name
    if not manifest_path.is_file():
        raise ValidationError(f"missing {manifest_name} in {repo_dir}")

    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise ValidationError(f"invalid JSON in {manifest_name}: {exc}") from exc

    entries = normalize_manifest_entries(manifest, kind=kind)
    seen_ids = set()
    results: List[Dict[str, Any]] = []
    repo_root = repo_dir.resolve()

    for entry in entries:
        meta = validate_entry_fields(entry, kind=kind)
        if meta["id"] in seen_ids:
            raise ValidationError(f"duplicate {kind} id {meta['id']!r} in {manifest_name}")
        seen_ids.add(meta["id"])

        bin_file = (repo_dir / meta["bin_path"]).resolve()
        if not bin_file.is_file() or repo_root not in bin_file.parents:
            raise ValidationError(f"{spec['bin_field']} file not found inside repo: {meta['bin_path']}")
        bin_info = validate_plugin_bytes(kind, bin_file.read_bytes(), plugin_id=meta["id"])

        if meta["preview_path"]:
            prev_file = (repo_dir / meta["preview_path"]).resolve()
            if not prev_file.is_file() or repo_root not in prev_file.parents:
                raise ValidationError(f"preview file not found inside repo: {meta['preview_path']}")
            prev_size = prev_file.stat().st_size
            if prev_size == 0 or prev_size > MAX_PREVIEW_BYTES:
                raise ValidationError(
                    f"preview file size {prev_size} bytes out of range (1..{MAX_PREVIEW_BYTES})"
                )

        merged = dict(meta)
        merged.update(bin_info)
        results.append(merged)

    return results


def validate_local_repo(repo_dir: Path, kind: str = "auto") -> List[Dict[str, Any]]:
    if kind == "auto":
        found_kinds = [k for k in KIND_ORDER if (repo_dir / KIND_SPECS[k]["manifest"]).is_file()]
        if not found_kinds:
            expected = " / ".join(KIND_SPECS[k]["manifest"] for k in KIND_ORDER)
            raise ValidationError(f"missing {expected} in {repo_dir}")
        out: List[Dict[str, Any]] = []
        for k in found_kinds:
            out.extend(_validate_local_kind(repo_dir, k))
        return out
    return _validate_local_kind(repo_dir, kind)


def http_get_bytes(url: str, headers: Optional[Dict[str, str]] = None, max_bytes: int = 2 * 1024 * 1024) -> bytes:
    req_headers = {"User-Agent": "ESP32-MochiBit-Registry-Indexer/1.1"}
    if headers:
        req_headers.update(headers)
    req = urllib.request.Request(url, headers=req_headers)
    with urllib.request.urlopen(req, timeout=20) as resp:
        data = resp.read(max_bytes + 1)
        if len(data) > max_bytes:
            raise ValidationError(f"response from {url} exceeded {max_bytes} bytes")
        return data


def github_search_topic_repos(topic: str, token: Optional[str], max_repos: int = 100) -> List[Dict[str, Any]]:
    headers = {"Accept": "application/vnd.github+json"}
    if token:
        headers["Authorization"] = f"Bearer {token}"

    repos: List[Dict[str, Any]] = []
    per_page = min(100, max_repos)
    page = 1
    while len(repos) < max_repos:
        q = urllib.parse.quote(f"topic:{topic} archived:false fork:false")
        url = (
            f"https://api.github.com/search/repositories?q={q}"
            f"&sort=stars&order=desc&per_page={per_page}&page={page}"
        )
        payload = json.loads(http_get_bytes(url, headers=headers).decode("utf-8"))
        items = payload.get("items") or []
        if not items:
            break
        repos.extend(items)
        if len(items) < per_page:
            break
        page += 1
    return repos[:max_repos]


def github_resolve_branch_sha(full_name: str, branch: str, token: Optional[str]) -> str:
    """Resolve mutable branch name to an immutable 40-hex commit SHA; fail closed if unresolvable."""
    headers = {"Accept": "application/vnd.github+json"}
    if token:
        headers["Authorization"] = f"Bearer {token}"
    enc_branch = urllib.parse.quote(branch, safe="")
    url = f"https://api.github.com/repos/{full_name}/commits/{enc_branch}"
    try:
        payload = json.loads(http_get_bytes(url, headers=headers, max_bytes=256 * 1024).decode("utf-8"))
        if not isinstance(payload, dict):
            raise ValidationError(f"commit API response for {full_name}@{branch} is not a JSON object")
        sha = str(payload.get("sha") or "").strip()
        if re.match(r"^[0-9a-f]{40}\Z", sha):
            return sha
    except (urllib.error.URLError, TimeoutError, OSError, json.JSONDecodeError, ValidationError, UnicodeDecodeError) as exc:
        raise ValidationError(f"failed to resolve commit SHA for {full_name}@{branch}: {exc}") from exc
    raise ValidationError(f"invalid commit SHA returned for {full_name}@{branch}")


def build_raw_and_cdn_urls(full_name: str, ref: str, rel_path: str) -> Tuple[str, str]:
    enc_ref = urllib.parse.quote(ref, safe="")
    enc_path = urllib.parse.quote(rel_path, safe="/")
    raw_url = f"https://raw.githubusercontent.com/{full_name}/{enc_ref}/{enc_path}"
    cdn_url = f"https://cdn.jsdelivr.net/gh/{full_name}@{enc_ref}/{enc_path}"
    return raw_url, cdn_url


def _build_registry_item(
    *,
    kind: str,
    meta: Dict[str, Any],
    bin_info: Dict[str, Any],
    owner_login: str,
    repo_desc: str,
    repo_license: str,
    full_name: str,
    html_url: str,
    branch: str,
    ref: str,
    stars: int,
    pushed_at: str,
    bin_url: str,
    bin_cdn_url: str,
    preview_url: str,
    preview_cdn_url: str,
) -> Dict[str, Any]:
    spec = _get_kind_spec(kind)
    bf = spec["bin_field"]
    item: Dict[str, Any] = {
        "id": meta["id"],
        "name": meta["name"],
        "author": meta["author"] or owner_login,
        "version": meta["version"],
        "description": meta["description"] or repo_desc[:140],
        "license": meta["license"] or repo_license,
        "tags": meta["tags"],
    }
    if kind == "pet":
        item.update(
            {
                "frames": bin_info["frames"],
                "width": bin_info["width"],
                "height": bin_info["height"],
                "palette_size": bin_info["palette_size"],
            }
        )
    elif kind == "food":
        item.update(
            {
                "label": bin_info["label"],
                "category": bin_info["category"],
                "hunger_gain": bin_info["hunger_gain"],
                "happy_gain": bin_info["happy_gain"],
                "energy_gain": bin_info["energy_gain"],
                "frames": bin_info["frames"],
                "width": bin_info["width"],
                "height": bin_info["height"],
                "palette_size": bin_info["palette_size"],
            }
        )
    elif kind == "game":
        item.update(
            {
                "label": bin_info["label"],
                "vm_api_version": bin_info["vm_api_version"],
                "sprite_count": bin_info["sprite_count"],
                "code_size": bin_info["code_size"],
                "palette_size": bin_info["palette_size"],
            }
        )

    item.update(
        {
            "size_bytes": bin_info["size_bytes"],
            "crc32": bin_info["crc32"],
            "sha256": bin_info["sha256"],
            "repo": full_name,
            "repo_url": html_url,
            "branch": branch,
            "commit": ref,
            "stars": stars,
            "updated_at": pushed_at,
            f"{bf}_url": bin_url,
            f"{bf}_cdn_url": bin_cdn_url,
            "preview_url": preview_url,
            "preview_cdn_url": preview_cdn_url,
        }
    )
    return item


def scan_github_to_registry(
    topic: Optional[str],
    token: Optional[str],
    max_repos: int = 100,
    kind: str = "pet",
) -> Dict[str, Any]:
    spec = _get_kind_spec(kind)
    use_topic = topic or spec["topic"]
    repos = github_search_topic_repos(use_topic, token=token, max_repos=max_repos)
    items_out: List[Dict[str, Any]] = []
    rejected: List[Dict[str, str]] = []

    for repo in repos:
        full_name = repo.get("full_name", "")
        branch = repo.get("default_branch") or "main"
        try:
            ref = github_resolve_branch_sha(full_name, branch, token=token)
        except ValidationError as exc:
            rejected.append({"repo": full_name, "reason": str(exc)})
            continue
        html_url = repo.get("html_url") or f"https://github.com/{full_name}"
        owner_login = (repo.get("owner") or {}).get("login") or ""
        stars = int(repo.get("stargazers_count") or 0)
        pushed_at = str(repo.get("pushed_at") or "")
        repo_desc = str(repo.get("description") or "")
        repo_lic = str((repo.get("license") or {}).get("spdx_id") or "")

        manifest_url, _ = build_raw_and_cdn_urls(full_name, ref, spec["manifest"])
        try:
            manifest_raw = http_get_bytes(manifest_url, max_bytes=65536)
            manifest = json.loads(manifest_raw.decode("utf-8"))
            entries = normalize_manifest_entries(manifest, kind=kind)
        except (urllib.error.URLError, TimeoutError, OSError, json.JSONDecodeError, ValidationError, UnicodeDecodeError) as exc:
            rejected.append({"repo": full_name, "reason": f"manifest error: {exc}"})
            continue

        seen_in_repo = set()
        for entry in entries:
            try:
                meta = validate_entry_fields(entry, kind=kind)
                if meta["id"] in seen_in_repo:
                    raise ValidationError(f"duplicate id {meta['id']!r} in repo")
                seen_in_repo.add(meta["id"])

                bin_url, bin_cdn_url = build_raw_and_cdn_urls(full_name, ref, meta["bin_path"])
                bin_bytes = http_get_bytes(bin_url, max_bytes=spec["max_bytes"] + 1)
                bin_info = validate_plugin_bytes(kind, bin_bytes, plugin_id=meta["id"])

                preview_url = ""
                preview_cdn_url = ""
                if meta["preview_path"]:
                    preview_url, preview_cdn_url = build_raw_and_cdn_urls(full_name, ref, meta["preview_path"])
                    prev_bytes = http_get_bytes(preview_url, max_bytes=MAX_PREVIEW_BYTES)
                    if not prev_bytes:
                        raise ValidationError(f"preview file is empty: {meta['preview_path']}")

                items_out.append(
                    _build_registry_item(
                        kind=kind,
                        meta=meta,
                        bin_info=bin_info,
                        owner_login=owner_login,
                        repo_desc=repo_desc,
                        repo_license=repo_lic,
                        full_name=full_name,
                        html_url=html_url,
                        branch=branch,
                        ref=ref,
                        stars=stars,
                        pushed_at=pushed_at,
                        bin_url=bin_url,
                        bin_cdn_url=bin_cdn_url,
                        preview_url=preview_url,
                        preview_cdn_url=preview_cdn_url,
                    )
                )
            except (urllib.error.URLError, TimeoutError, OSError, ValidationError) as exc:
                rejected.append({"repo": full_name, "reason": str(exc)})

    items_out.sort(key=lambda p: (-int(p["stars"]), p["id"]))
    return {
        "schema_version": 1,
        "topic": use_topic,
        "generated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "repo_count": len(repos),
        spec["count_key"]: len(items_out),
        spec["array_key"]: items_out,
        "rejected_count": len(rejected),
    }


def forgejo_search_topic_repos(
    base_url: str,
    topic: str,
    token: Optional[str],
    max_repos: int = 100,
) -> List[Dict[str, Any]]:
    clean_base = base_url.rstrip("/")
    headers = {"Accept": "application/json"}
    if token:
        headers["Authorization"] = f"token {token}"

    repos: List[Dict[str, Any]] = []
    limit = min(50, max_repos)
    page = 1
    while len(repos) < max_repos:
        q = urllib.parse.quote(topic, safe="")
        url = f"{clean_base}/api/v1/repos/search?topic=true&q={q}&limit={limit}&page={page}"
        payload = json.loads(http_get_bytes(url, headers=headers).decode("utf-8"))
        items = payload.get("data") if isinstance(payload, dict) else None
        if not isinstance(items, list) or not items:
            break
        for r in items:
            if not isinstance(r, dict):
                continue
            if r.get("archived") or r.get("fork") or r.get("private"):
                continue
            repos.append(r)
        if len(items) < limit:
            break
        page += 1
    return repos[:max_repos]


def forgejo_resolve_branch_sha(base_url: str, full_name: str, branch: str, token: Optional[str]) -> str:
    clean_base = base_url.rstrip("/")
    headers = {"Accept": "application/json"}
    if token:
        headers["Authorization"] = f"token {token}"
    enc_branch = urllib.parse.quote(branch, safe="")
    url = f"{clean_base}/api/v1/repos/{full_name}/branches/{enc_branch}"
    try:
        payload = json.loads(http_get_bytes(url, headers=headers, max_bytes=256 * 1024).decode("utf-8"))
        if not isinstance(payload, dict):
            raise ValidationError(f"Forgejo branch API response for {full_name}@{branch} is not a JSON object")
        commit_obj = payload.get("commit") if isinstance(payload.get("commit"), dict) else {}
        sha = str(commit_obj.get("id") or "").strip()
        if re.match(r"^[0-9a-f]{40}\Z", sha):
            return sha
    except (urllib.error.URLError, TimeoutError, OSError, json.JSONDecodeError, ValidationError, UnicodeDecodeError) as exc:
        raise ValidationError(f"failed to resolve Forgejo commit SHA for {full_name}@{branch}: {exc}") from exc
    raise ValidationError(f"invalid Forgejo commit SHA returned for {full_name}@{branch}")


def build_forgejo_raw_url(base_url: str, full_name: str, ref: str, rel_path: str) -> str:
    clean_base = base_url.rstrip("/")
    enc_ref = urllib.parse.quote(ref, safe="")
    enc_path = urllib.parse.quote(rel_path, safe="/")
    # Use /api/v1/repos/.../raw/... so Forgejo's [cors] headers apply to browser downloads
    return f"{clean_base}/api/v1/repos/{full_name}/raw/{enc_path}?ref={enc_ref}"


def scan_forgejo_to_registry(
    base_url: str,
    topic: Optional[str],
    token: Optional[str],
    max_repos: int = 100,
    kind: str = "pet",
) -> Dict[str, Any]:
    spec = _get_kind_spec(kind)
    use_topic = topic or spec["topic"]
    clean_base = base_url.rstrip("/")
    repos = forgejo_search_topic_repos(clean_base, use_topic, token=token, max_repos=max_repos)
    items_out: List[Dict[str, Any]] = []
    rejected: List[Dict[str, str]] = []

    for repo in repos:
        full_name = str(repo.get("full_name") or "").strip()
        branch = str(repo.get("default_branch") or "main").strip()
        try:
            ref = forgejo_resolve_branch_sha(clean_base, full_name, branch, token=token)
        except ValidationError as exc:
            rejected.append({"repo": full_name, "reason": str(exc)})
            continue
        html_url = str(repo.get("html_url") or f"{clean_base}/{full_name}")
        owner_login = str((repo.get("owner") or {}).get("login") or (repo.get("owner") or {}).get("username") or "")
        stars = int(repo.get("stars_count") or repo.get("stargazers_count") or 0)
        pushed_at = str(repo.get("updated_at") or "")
        repo_desc = str(repo.get("description") or "")

        manifest_url = build_forgejo_raw_url(clean_base, full_name, ref, spec["manifest"])
        try:
            manifest_raw = http_get_bytes(manifest_url, max_bytes=65536)
            manifest = json.loads(manifest_raw.decode("utf-8"))
            entries = normalize_manifest_entries(manifest, kind=kind)
        except (urllib.error.URLError, TimeoutError, OSError, json.JSONDecodeError, ValidationError, UnicodeDecodeError) as exc:
            rejected.append({"repo": full_name, "reason": f"manifest error: {exc}"})
            continue

        seen_in_repo = set()
        for entry in entries:
            try:
                meta = validate_entry_fields(entry, kind=kind)
                if meta["id"] in seen_in_repo:
                    raise ValidationError(f"duplicate id {meta['id']!r} in repo")
                seen_in_repo.add(meta["id"])

                bin_url = build_forgejo_raw_url(clean_base, full_name, ref, meta["bin_path"])
                bin_bytes = http_get_bytes(bin_url, max_bytes=spec["max_bytes"] + 1)
                bin_info = validate_plugin_bytes(kind, bin_bytes, plugin_id=meta["id"])

                preview_url = ""
                if meta["preview_path"]:
                    preview_url = build_forgejo_raw_url(clean_base, full_name, ref, meta["preview_path"])
                    prev_bytes = http_get_bytes(preview_url, max_bytes=MAX_PREVIEW_BYTES)
                    if not prev_bytes:
                        raise ValidationError(f"preview file is empty: {meta['preview_path']}")

                items_out.append(
                    _build_registry_item(
                        kind=kind,
                        meta=meta,
                        bin_info=bin_info,
                        owner_login=owner_login,
                        repo_desc=repo_desc,
                        repo_license="",
                        full_name=full_name,
                        html_url=html_url,
                        branch=branch,
                        ref=ref,
                        stars=stars,
                        pushed_at=pushed_at,
                        bin_url=bin_url,
                        bin_cdn_url=bin_url,
                        preview_url=preview_url,
                        preview_cdn_url=preview_url,
                    )
                )
            except (urllib.error.URLError, TimeoutError, OSError, ValidationError) as exc:
                rejected.append({"repo": full_name, "reason": str(exc)})

    items_out.sort(key=lambda p: (-int(p["stars"]), p["id"]))
    return {
        "schema_version": 1,
        "source": clean_base,
        "topic": use_topic,
        "generated_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "repo_count": len(repos),
        spec["count_key"]: len(items_out),
        spec["array_key"]: items_out,
        "rejected_count": len(rejected),
    }


def _merge_unified_registries(parts: Dict[str, Dict[str, Any]], source: Optional[str] = None) -> Dict[str, Any]:
    out: Dict[str, Any] = {"schema_version": 1}
    if source:
        out["source"] = source
    out["topics"] = {k: KIND_SPECS[k]["topic"] for k in KIND_ORDER}
    out["generated_at"] = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    out["repo_count"] = sum(int(parts[k]["repo_count"]) for k in KIND_ORDER)
    for k in KIND_ORDER:
        spec = KIND_SPECS[k]
        out[spec["count_key"]] = len(parts[k][spec["array_key"]])
    for k in KIND_ORDER:
        spec = KIND_SPECS[k]
        out[spec["array_key"]] = parts[k][spec["array_key"]]
    out["rejected_count"] = sum(int(parts[k]["rejected_count"]) for k in KIND_ORDER)
    return out


def scan_all_github_to_registry(token: Optional[str], max_repos: int = 100) -> Dict[str, Any]:
    parts = {
        k: scan_github_to_registry(KIND_SPECS[k]["topic"], token=token, max_repos=max_repos, kind=k)
        for k in KIND_ORDER
    }
    return _merge_unified_registries(parts)


def scan_all_forgejo_to_registry(base_url: str, token: Optional[str], max_repos: int = 100) -> Dict[str, Any]:
    clean_base = base_url.rstrip("/")
    parts = {
        k: scan_forgejo_to_registry(clean_base, KIND_SPECS[k]["topic"], token=token, max_repos=max_repos, kind=k)
        for k in KIND_ORDER
    }
    return _merge_unified_registries(parts, source=clean_base)


def serialize_registry_json(registry: Dict[str, Any], max_bytes: int = MAX_REGISTRY_JSON_BYTES) -> str:
    """Serialize registry.json within the shared portal consumer byte cap (auto-compacting if needed)."""
    pretty = json.dumps(registry, ensure_ascii=False, indent=2) + "\n"
    if len(pretty.encode("utf-8")) <= max_bytes:
        return pretty
    compact = json.dumps(registry, ensure_ascii=False, separators=(",", ":")) + "\n"
    if len(compact.encode("utf-8")) <= max_bytes:
        return compact
    raise ValidationError(
        f"serialized registry.json ({len(compact.encode('utf-8'))} B) exceeds shared portal limit ({max_bytes} B); "
        "reduce --max-repos or split by --kind"
    )


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="ESP32-MochiBit community plugin validator & GitHub/Forgejo topic indexer")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--validate-local", type=Path, help="Validate a local community plugin repository directory")
    group.add_argument("--scan-github", action="store_true", help="Scan GitHub topic(s) and generate registry.json")
    group.add_argument("--scan-forgejo", type=str, help="Scan a Forgejo/Gitea instance base URL (e.g. http://192.168.x.x:3333)")
    parser.add_argument(
        "--kind",
        choices=("auto", "pet", "food", "game", "all"),
        default=None,
        help="Plugin category: pet / food / game / all (unified registry) / auto (local validate)",
    )
    parser.add_argument("--topic", default=None, help="Override repository topic (single-kind scan only)")
    parser.add_argument("--max-repos", type=int, default=100, help="Maximum repositories to scan per topic (default: 100)")
    parser.add_argument("--out", type=Path, default=Path("community/registry.json"), help="Output registry JSON path")
    args = parser.parse_args(argv)

    if args.validate_local is not None:
        val_kind = args.kind or "auto"
        if val_kind == "all":
            val_kind = "auto"
        try:
            items = validate_local_repo(args.validate_local, kind=val_kind)
        except ValidationError as exc:
            print(f"[FAIL] {exc}", file=sys.stderr)
            return 1
        print(f"[PASS] {len(items)} valid plugin(s) in {args.validate_local}:")
        for p in items:
            if p["kind"] == "pet":
                detail = f"{p['width']}x{p['height']} {p['frames']}f, pal={p['palette_size']}"
            elif p["kind"] == "food":
                detail = f"{p['category']} H+{p['hunger_gain']}/M+{p['happy_gain']}/E+{p['energy_gain']} {p['frames']}f"
            else:
                detail = f"MochiVM v{p['vm_api_version']} code={p['code_size']}B spr={p['sprite_count']}"
            print(f"  - [{p['kind']}] {p['id']} ({p['name']}): {detail}, {p['size_bytes']}B, sha256={p['sha256'][:12]}...")
        return 0

    scan_kind = args.kind or "pet"
    if scan_kind == "auto":
        scan_kind = "all"
    if scan_kind == "all" and args.topic:
        print("[FAIL] --topic cannot be combined with --kind all", file=sys.stderr)
        return 2

    if args.scan_forgejo:
        token = os.environ.get("FORGEJO_TOKEN") or os.environ.get("GITEA_TOKEN")
        if scan_kind == "all":
            registry = scan_all_forgejo_to_registry(args.scan_forgejo, token=token, max_repos=args.max_repos)
        else:
            registry = scan_forgejo_to_registry(args.scan_forgejo, args.topic, token=token, max_repos=args.max_repos, kind=scan_kind)
    else:
        token = os.environ.get("GITHUB_TOKEN") or os.environ.get("GH_TOKEN")
        if scan_kind == "all":
            registry = scan_all_github_to_registry(token=token, max_repos=args.max_repos)
        else:
            registry = scan_github_to_registry(args.topic, token=token, max_repos=args.max_repos, kind=scan_kind)

    if args.out.is_file():
        try:
            prev = json.loads(args.out.read_text(encoding="utf-8"))
            same = (
                prev.get("repo_count") == registry.get("repo_count")
                and prev.get("rejected_count") == registry.get("rejected_count")
                and all(prev.get(KIND_SPECS[k]["array_key"]) == registry.get(KIND_SPECS[k]["array_key"]) for k in KIND_ORDER)
            )
            if same and prev.get("generated_at"):
                registry["generated_at"] = prev["generated_at"]
        except (OSError, json.JSONDecodeError):
            pass

    try:
        payload_text = serialize_registry_json(registry)
    except ValidationError as exc:
        print(f"[FAIL] {exc}", file=sys.stderr)
        return 1
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(payload_text, encoding="utf-8")
    if scan_kind == "all":
        print(
            f"[OK] Scanned {registry['repo_count']} repo(s) across 3 topics: "
            f"{registry['pet_count']} pet(s), {registry['food_count']} food(s), {registry['game_count']} game(s), "
            f"{registry['rejected_count']} rejected -> {args.out}"
        )
    else:
        spec = KIND_SPECS[scan_kind]
        print(
            f"[OK] Scanned {registry['repo_count']} repo(s) for topic '{registry['topic']}': "
            f"{registry[spec['count_key']]} valid {scan_kind}(s), {registry['rejected_count']} rejected -> {args.out}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
