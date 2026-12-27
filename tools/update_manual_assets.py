#!/usr/bin/env python3
"""
One-command refresher for ESP32-MochiBit's interactive & static manual assets.

Usage:
  python3 tools/update_manual_assets.py                 # capture screens + export all PNG guides + E2E check
  python3 tools/update_manual_assets.py --export-only   # re-export PNG guides from docs/manual/manual-data.js only
  python3 tools/update_manual_assets.py --skip-e2e      # skip interactive click-jump assertions

Requires Playwright + Chromium (auto-discovers cached Playwright Chromium or system chrome).
"""

from __future__ import annotations

import argparse
import glob
import os
import re
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SIM_HTML = ROOT / "platform" / "sim_web" / "index.html"
MANUAL_HTML = ROOT / "docs" / "manual" / "index.html"
MANUAL_DATA = ROOT / "docs" / "manual" / "manual-data.js"
USER_MANUAL_MD = ROOT / "docs" / "user-manual.md"
SCREENS_DIR = ROOT / "docs" / "manual" / "screens"
RENDERED_DIR = ROOT / "docs" / "manual" / "rendered"


def find_chromium_executable() -> str | None:
    env_path = os.environ.get("PLAYWRIGHT_CHROME_PATH")
    if env_path and Path(env_path).is_file():
        return env_path
    candidates = sorted(
        glob.glob(str(Path.home() / ".cache/ms-playwright/chromium-*/chrome-linux*/chrome")),
        reverse=True,
    )
    for c in candidates:
        if Path(c).is_file():
            return c
    for name in ("chromium", "chromium-browser", "google-chrome"):
        found = shutil.which(name)
        if found:
            return found
    return None


def launch_browser(p):
    exe = find_chromium_executable()
    kwargs = {"headless": True}
    if exe:
        kwargs["executable_path"] = exe
    return p.chromium.launch(**kwargs)


def tap_logical(page, lx: float, ly: float, wait_ms: int = 240) -> None:
    page.evaluate(
        """([lx, ly]) => {
          const glass = document.getElementById('screenGlass');
          const canvas = document.getElementById('amoled');
          const r = canvas.getBoundingClientRect();
          const cx = r.left + r.width * (lx / 80);
          const cy = r.top + r.height * (ly / 80);
          glass.dispatchEvent(new PointerEvent('pointerdown', {
            bubbles: true, cancelable: true, clientX: cx, clientY: cy, pointerId: 1
          }));
          glass.dispatchEvent(new PointerEvent('pointerup', {
            bubbles: true, cancelable: true, clientX: cx, clientY: cy, pointerId: 1
          }));
        }""",
        [lx, ly],
    )
    page.wait_for_timeout(wait_ms)


def capture_sim_screens(browser) -> None:
    SCREENS_DIR.mkdir(parents=True, exist_ok=True)
    ctx = browser.new_context(viewport={"width": 1400, "height": 960}, device_scale_factor=1)
    page = ctx.new_page()
    # Pin browser clock to daytime 10:30 so captures never hit 22:00~07:00 DND sleep regardless of run time
    page.add_init_script(
        """(() => {
          const fixed = new Date(2026, 11, 24, 10, 30, 0).getTime();
          const startReal = Date.now();
          const OrigDate = Date;
          class MockDate extends OrigDate {
            constructor(...a) { super(...(a.length ? a : [fixed + (OrigDate.now() - startReal)])); }
            static now() { return fixed + (OrigDate.now() - startReal); }
          }
          window.Date = MockDate;
        })();"""
    )
    errors: list[str] = []
    page.on("pageerror", lambda e: errors.append(f"sim pageerror: {e}"))
    page.goto(SIM_HTML.as_uri(), wait_until="networkidle")
    page.wait_for_timeout(350)

    # Dismiss initial SETUP screen (START! button around x=40, y=72)
    tap_logical(page, 40, 72, 300)

    # Hatch egg -> Baby and wait for the full 4.6s hatch celebration (EVOLVE_TOTAL_MS=4600) to finish
    page.click("#btnHatchNow")
    page.wait_for_timeout(5500)
    # Install demo Shiba pet (<MOCHI 1/2>) + demo Catch .mgm game (L/R + CATCH)
    page.click("#btnBeamPoyo")
    page.wait_for_timeout(250)
    page.click("#btnInstallCatchDemo")
    page.wait_for_timeout(350)

    canvas = page.locator("#amoled")

    # 0. Main room (spawn one poop so the right-side alert & poop callout matches the screenshot)
    page.click("#btnSpawnPoop")
    page.wait_for_timeout(300)
    canvas.screenshot(path=str(SCREENS_DIR / "main_room.png"))
    print("Captured screens/main_room.png")

    # 1. Stats overlay (tap top bar x=40, y=6)
    tap_logical(page, 40, 6, 300)
    canvas.screenshot(path=str(SCREENS_DIR / "stats.png"))
    print("Captured screens/stats.png")

    # Return to MainRoom from Stats (tap middle bars area x=40, y=30)
    tap_logical(page, 40, 30, 250)

    # 2. Food menu (from MainRoom, tap bottom-left Rice x=8, y=73)
    tap_logical(page, 8, 73, 300)
    canvas.screenshot(path=str(SCREENS_DIR / "food_menu.png"))
    print("Captured screens/food_menu.png")

    # Back to MainRoom (tap BACK x=40, y=72)
    tap_logical(page, 40, 72, 250)

    # 3. Game menu (from MainRoom, tap bottom slot 3 Gamepad x=40, y=73)
    tap_logical(page, 40, 73, 300)
    canvas.screenshot(path=str(SCREENS_DIR / "game_menu.png"))
    print("Captured screens/game_menu.png")

    # Back to MainRoom -> open Settings SYS 1/3 via simulator button
    tap_logical(page, 40, 72, 250)
    page.click("#btnOpenSettings")
    page.wait_for_timeout(300)
    canvas.screenshot(path=str(SCREENS_DIR / "settings_sys.png"))
    print("Captured screens/settings_sys.png")

    # 5. Settings TIME 2/3 (tap bottom-right > at x=67, y=72)
    tap_logical(page, 67, 72, 300)
    # Tap MN +1 slightly so SAVE TIME lights up mint in screenshot for clear visual affordance
    tap_logical(page, 62, 38, 250)
    canvas.screenshot(path=str(SCREENS_DIR / "settings_time.png"))
    print("Captured screens/settings_time.png")

    # 6. Settings GAME 3/3 (tap bottom-right > at x=67, y=72)
    tap_logical(page, 67, 72, 300)
    canvas.screenshot(path=str(SCREENS_DIR / "settings_game.png"))
    print("Captured screens/settings_game.png")

    # 7. Wi-Fi Portal Sync screen (back to SYS 1/3 -> tap WIFI AP > at x=40, y=56)
    page.click("#btnOpenSettings")
    page.wait_for_timeout(250)
    tap_logical(page, 40, 56, 400)
    canvas.screenshot(path=str(SCREENS_DIR / "wifi_sync.png"))
    print("Captured screens/wifi_sync.png")

    ctx.close()
    if errors:
        raise RuntimeError(f"Simulator errors during capture: {errors}")


def export_guides_and_verify(browser, run_e2e: bool) -> None:
    RENDERED_DIR.mkdir(parents=True, exist_ok=True)
    ctx = browser.new_context(viewport={"width": 1160, "height": 780}, device_scale_factor=2)
    page = ctx.new_page()
    errors: list[str] = []
    page.on("pageerror", lambda e: errors.append(f"manual pageerror: {e}"))
    page.on(
        "console",
        lambda m: errors.append(f"manual console.{m.type}: {m.text}") if m.type == "error" else None,
    )

    manual_uri = MANUAL_HTML.as_uri()
    page.goto(manual_uri, wait_until="networkidle")
    page.wait_for_timeout(250)
    scene_ids = page.evaluate("window.MOCHI_MANUAL.scenes.map(s => s.id)")
    print(f"Loaded {len(scene_ids)} scenes from manual-data.js: {', '.join(scene_ids)}")

    if run_e2e:
        def active_scene() -> str:
            return page.eval_on_selector("#scene-tabs button.active", "el => el.dataset.scene")

        def assert_jump(selector: str, expected: str) -> None:
            page.click(selector)
            page.wait_for_timeout(220)
            got = active_scene()
            assert got == expected, f"click {selector}: expected scene={expected}, got={got}"
            assert page.eval_on_selector("#demo-bar", "el => el.classList.contains('on')"), (
                f"expected auto-demo bar active after {selector} -> {expected}"
            )
            assert page.eval_on_selector_all("#leaders .leader-path.active", "els => els.length") == 1, (
                f"expected 1 active leader on jump step 1 ({expected})"
            )

        assert active_scene() == "main_room"
        assert_jump('#hw-buttons .top-btn[data-hw="btn_left"]', "stats")
        assert_jump('.hotspot[data-id="st_set"]', "settings_sys")
        assert_jump('.hotspot[data-id="set_next"]', "settings_time")
        assert_jump('.hotspot[data-id="tm_next"]', "settings_game")
        assert_jump('.hotspot[data-id="sg_prev"]', "settings_time")
        assert_jump('.hotspot[data-id="tm_prev"]', "settings_sys")
        assert_jump('.hotspot[data-id="wifi_ap"]', "wifi_sync")
        assert_jump('.hotspot[data-id="wf_exit"]', "main_room")
        assert_jump('.hotspot[data-id="food_btn"]', "food_menu")
        assert_jump('.hotspot[data-id="pager"]', "main_room")
        assert_jump('.hotspot[data-id="game_sleep"]', "game_menu")
        assert_jump('.hotspot[data-id="gm_pager"]', "main_room")

        # Manual tab switch stops demo cleanly
        page.click('#scene-tabs button[data-scene="stats"]')
        page.wait_for_timeout(180)
        assert active_scene() == "stats"
        assert not page.eval_on_selector("#demo-bar", "el => el.classList.contains('on')")
        print("Interactive E2E click-to-jump chain (all 8 scenes) PASS!")

    # Export static PNG guide for EVERY scene
    for sc in scene_ids:
        page.goto(f"{manual_uri}?mode=static&scene={sc}", wait_until="networkidle")
        page.wait_for_timeout(320)
        out_path = RENDERED_DIR / f"{sc}_guide.png"
        page.locator(".stage-card").screenshot(path=str(out_path))
        print(f"Exported rendered/{out_path.name} ({out_path.stat().st_size} B)")

    ctx.close()

    if run_e2e:
        mctx = browser.new_context(viewport={"width": 390, "height": 844}, device_scale_factor=2)
        mpage = mctx.new_page()
        mpage.on("pageerror", lambda e: errors.append(f"mobile pageerror: {e}"))
        mpage.goto(manual_uri, wait_until="networkidle")
        mpage.wait_for_timeout(250)
        overflow = mpage.evaluate("document.documentElement.scrollWidth - document.documentElement.clientWidth")
        assert overflow <= 0, f"Mobile 390px horizontal overflow: {overflow}px"
        mctx.close()
        print(f"Mobile 390x844 overflow={overflow}px OK!")

    if errors:
        raise RuntimeError(f"Manual browser errors: {errors}")

    # Verify every local link in docs/user-manual.md exists
    if USER_MANUAL_MD.exists():
        md = USER_MANUAL_MD.read_text(encoding="utf-8")
        links = re.findall(r"!?\[[^\]]*\]\(([^)]+)\)", md)
        missing = [
            l for l in links
            if not l.startswith(("http://", "https://", "#"))
            and not (USER_MANUAL_MD.parent / l.split("#")[0]).resolve().exists()
        ]
        if missing:
            raise RuntimeError(f"Missing links in docs/user-manual.md: {missing}")
        print(f"docs/user-manual.md links OK ({len(links)} checked)")


def main() -> int:
    parser = argparse.ArgumentParser(description="Refresh ESP32-MochiBit manual screenshots & static PNG guides")
    parser.add_argument("--export-only", action="store_true", help="Skip simulator capture; only re-export static PNGs")
    parser.add_argument("--skip-e2e", action="store_true", help="Skip interactive E2E click-jump & mobile checks")
    args = parser.parse_args()

    from playwright.sync_api import sync_playwright

    with sync_playwright() as p:
        browser = launch_browser(p)
        try:
            if not args.export_only:
                capture_sim_screens(browser)
            export_guides_and_verify(browser, run_e2e=not args.skip_e2e)
        finally:
            browser.close()
    print("All manual assets updated & verified!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
