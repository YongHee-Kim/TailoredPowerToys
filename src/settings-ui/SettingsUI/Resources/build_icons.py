"""Build Settings GUI v2 icon atlases and multi-res app icon from source SVGs.

Source of truth: ./svg/*.svg and ./upstream/PowerToys_2160x2160.png (never overwritten by this script).
Outputs in this folder:
  - icons@2x.png          (512x256 RGBA white-on-transparent 8x4 atlas, 64x64 cells — primary)
  - icons@1x.png          (256x128 RGBA white-on-transparent 8x4 atlas, 32x32 cells)
  - icons.json            (manifest: indices, grid coords, smoothAlpha=true, optional accent layer)
  - app_icon.png          (256x256 app icon: upstream PowerToys icon at 80%, centred, with the
                           svg/app_icon_tape.svg tape-measure overlay drawn on top)
  - PowerToys.Settings.ico (16, 20, 24, 32, 40, 48, 64, 96, 128, 256 px)

Optional flags:
  --app-only              Rebuild only app_icon.png and PowerToys.Settings.ico (atlases untouched)
  --qa <path.png>         Write an Overseer visual QA contact sheet (output outside the repo)
  --orca-html <path.html> Write a self-contained inline Orca review gallery (< 480 KB)

Usage:
  python build_icons.py
  python build_icons.py --app-only
  python build_icons.py --qa contact_sheet.png --orca-html review.html

Requires: Pillow (pip install pillow) and Google Chrome or Microsoft Edge.
"""

from __future__ import annotations

import argparse
import base64
import copy
import io
import json
import math
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
SVG_DIR = HERE / "svg"

SVG_NS = "http://www.w3.org/2000/svg"
ET.register_namespace("", SVG_NS)

BROWSER_CANDIDATES = [
    Path(r"C:\Program Files\Google\Chrome\Application\chrome.exe"),
    Path(r"C:\Program Files (x86)\Google\Chrome\Application\chrome.exe"),
    Path(r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"),
    Path(r"C:\Program Files\Microsoft\Edge\Application\msedge.exe"),
]

ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]

# App icon composition. The base is the unmodified upstream PowerToys icon from
# https://github.com/microsoft/PowerToys/tree/main/doc/images/icons/PowerToys%20icon/PNG
# (2160x2160.png), cropped to its visible artwork, scaled to APP_ICON_BASE_FRACTION of the
# canvas and centred. The tape-measure overlay SVG is drawn over it: the hook catches the base
# icon's top-left corner and the case overlaps its bottom-right corner.
UPSTREAM_APP_ICON = HERE / "upstream" / "PowerToys_2160x2160.png"
APP_ICON_OVERLAY_SVG = SVG_DIR / "app_icon_tape.svg"
APP_ICON_BASE_FRACTION = 0.80
APP_ICON_MASTER_SIZE = 512

# Overseer colour scheme tokens (settings-gui-v2-plan.md §2.2)
OVERSEER = {
    "bg_void": (8, 17, 31),       # #08111F
    "bg_panel": (14, 27, 48),     # #0E1B30
    "bg_raised": (21, 39, 66),    # #152742
    "line_dim": (44, 74, 120),    # #2C4A78
    "fg_mid": (143, 168, 204),    # #8FA8CC
    "fg_primary": (245, 197, 24), # #F5C518
    "fg_hot": (255, 241, 176),    # #FFF1B0
    "warn": (255, 159, 67),       # #FF9F43
    "error": (255, 90, 77),       # #FF5A4D
}

ACCENT_PALETTE = {
    "blue": {"colorOn": "#005CE6", "colorOff": "#38B6FF"},
}

MODULE_SPECS = [
    ("always_on_top", "ALWAYS ON TOP", "AlwaysOnTop", True),
    ("grab_and_move", "GRAB & MOVE", "GrabAndMove", True),
    ("shortcut_guide", "SHORTCUT GUIDE", "Shortcut Guide", True),
    ("awake", "AWAKE", "Awake", True),
    ("color_picker", "COLOR PICKER", "ColorPicker", True),
    ("file_explorer", "FILE EXPLORER", "File Explorer", True),
    ("power_display", "POWER DISPLAY", "PowerDisplay", True),
    ("mouse_without_borders", "MOUSE W/O B.", "MouseWithoutBorders", False),
    ("zoomit", "ZOOMIT", "ZoomIt", False),
    ("window_hopper", "WINDOW HOPPER", "AltWindowCycle", False),
    ("peek", "PEEK", "Peek", False),
    ("powerrename", "POWERRENAME", "PowerRename", False),
    ("image_resizer", "IMAGE RESIZER", "Image Resizer", False),
]

UI_GLYPH_SPECS = [
    ("ui_gear", "GEAR"),
    ("ui_keycap", "KEYCAP"),
    ("ui_warning", "WARNING"),
    ("ui_lock", "LOCK"),
    ("ui_drag_grip", "DRAG GRIP"),
    ("ui_back", "BACK"),
    ("ui_check", "CHECK"),
    ("ui_cross", "CROSS"),
    ("ui_hazard", "HAZARD"),
    ("ui_folder", "FOLDER"),
    ("ui_reset", "RESET"),
    ("ui_sound", "SOUND"),
]

# Appended after slot 25 (accent slot) so existing atlas indices 0..25 never shift.
EXTRA_SLOT_IDS = [
    "display_toggle",
]


def hex_to_rgb(value: str) -> tuple[int, int, int]:
    v = value.lstrip("#")
    return (int(v[0:2], 16), int(v[2:4], 16), int(v[4:6], 16))


def split_svg_layers(svg_text: str) -> tuple[str, tuple[str, str] | None]:
    """Return (base_svg_xml, (accent_svg_xml, accent_name) | None).

    If an SVG contains a top-level <g id="accent" data-accent="..."> element, it is
    separated into a standalone white mask SVG so both layers can be packed into the
    atlas and tinted independently at runtime.
    """
    root = ET.fromstring(svg_text)
    accent_elem = None
    accent_parent = None
    for parent in root.iter():
        for child in list(parent):
            if child.attrib.get("id") == "accent":
                accent_elem = child
                accent_parent = parent
                break
        if accent_elem is not None:
            break

    if accent_elem is None or accent_parent is None:
        return svg_text, None

    accent_name = accent_elem.attrib.get("data-accent", "blue")
    accent_copy = copy.deepcopy(accent_elem)
    accent_copy.set("fill", "#FFFFFF")
    if "stroke" in accent_copy.attrib:
        accent_copy.set("stroke", "#FFFFFF")

    # Remove accent from base SVG
    accent_parent.remove(accent_elem)
    base_xml = ET.tostring(root, encoding="unicode")

    # Build isolated accent SVG preserving viewBox / dimensions
    accent_root = ET.Element(
        f"{{{SVG_NS}}}svg",
        {
            "viewBox": root.attrib.get("viewBox", "0 0 64 64"),
            "width": root.attrib.get("width", "64"),
            "height": root.attrib.get("height", "64"),
            "fill": "#FFFFFF",
        },
    )
    accent_root.append(accent_copy)
    accent_xml = ET.tostring(accent_root, encoding="unicode")
    return base_xml, (accent_xml, accent_name)


def run_browser_capture(html_path: Path, out_png: Path, width: int, height: int) -> Image.Image:
    browser = next((p for p in BROWSER_CANDIDATES if p.exists()), None)
    if browser is None:
        raise SystemExit("No Chromium browser (Chrome or Edge) found for SVG rasterization.")
    with tempfile.TemporaryDirectory() as profile_dir:
        proc = subprocess.run(
            [
                str(browser),
                "--headless=new",
                "--disable-gpu",
                "--no-first-run",
                "--no-default-browser-check",
                f"--user-data-dir={profile_dir}",
                "--hide-scrollbars",
                "--allow-file-access-from-files",
                "--default-background-color=00000000",
                "--force-device-scale-factor=1",
                f"--window-size={width},{height}",
                f"--screenshot={out_png}",
                html_path.as_uri(),
            ],
            capture_output=True,
            text=True,
        )
        if proc.returncode != 0 or not out_png.exists():
            raise RuntimeError(
                f"{browser.name} capture failed (rc={proc.returncode}, exists={out_png.exists()})\n"
                f"STDOUT: {proc.stdout}\nSTDERR: {proc.stderr}"
            )
    img = Image.open(out_png).convert("RGBA")
    if img.size != (width, height):
        raise RuntimeError(f"Expected {browser.name} screenshot {width}x{height}, got {img.size}")
    return img


def load_font(size: int):
    for candidate in ("consola.ttf", "cour.ttf", "arial.ttf"):
        try:
            return ImageFont.truetype(candidate, size)
        except OSError:
            pass
    return ImageFont.load_default()


def tint_alpha(
    mask_rgba: Image.Image,
    fg_rgb: tuple[int, int, int],
    bg_rgb: tuple[int, int, int] | None = None,
) -> Image.Image:
    w, h = mask_rgba.size
    alpha = mask_rgba.split()[3]
    fg = Image.new("RGB", (w, h), fg_rgb)
    if bg_rgb is None:
        out = fg.convert("RGBA")
        out.putalpha(alpha)
        return out
    base = Image.new("RGB", (w, h), bg_rgb)
    base.paste(fg, (0, 0), alpha)
    return base


def composite_icon(
    base_rgba: Image.Image,
    fg_rgb: tuple[int, int, int],
    bg_rgb: tuple[int, int, int],
    accent_rgba: Image.Image | None = None,
    accent_rgb: tuple[int, int, int] | None = None,
) -> Image.Image:
    out = tint_alpha(base_rgba, fg_rgb, bg_rgb)
    if accent_rgba is not None and accent_rgb is not None:
        fg_acc = Image.new("RGB", accent_rgba.size, accent_rgb)
        out.paste(fg_acc, (0, 0), accent_rgba.split()[3])
    return out


def build_contact_sheet(
    masks64: dict[str, Image.Image],
    masks32: dict[str, Image.Image],
    manifest_icons: dict[str, dict],
    app_png: Image.Image,
    out_path: Path,
) -> None:
    bg_void = OVERSEER["bg_void"]
    bg_panel = OVERSEER["bg_panel"]
    bg_raised = OVERSEER["bg_raised"]
    line_dim = OVERSEER["line_dim"]
    fg_mid = OVERSEER["fg_mid"]
    fg_primary = OVERSEER["fg_primary"]

    pad = 18
    cols = 4
    card_w = 266
    card_h = 114
    title_h = 62
    mod_rows = math.ceil(len(MODULE_SPECS) / cols)
    ui_hdr_h = 34
    ui_cols = 6
    ui_card_w = (cols * card_w + (cols - 1) * 12 - (ui_cols - 1) * 10) // ui_cols
    ui_card_h = 104
    ui_rows = math.ceil(len(UI_GLYPH_SPECS) / ui_cols)
    app_hdr_h = 34
    app_h = 160

    width = pad * 2 + cols * card_w + (cols - 1) * 12
    height = (
        pad * 2
        + title_h
        + mod_rows * card_h
        + (mod_rows - 1) * 12
        + 18
        + ui_hdr_h
        + ui_rows * ui_card_h
        + (ui_rows - 1) * 10
        + 18
        + app_hdr_h
        + app_h
    )

    sheet = Image.new("RGB", (width, height), bg_void)
    draw = ImageDraw.Draw(sheet)
    f_title = load_font(16)
    f_sec = load_font(13)
    f_sub = load_font(11)
    f_tiny = load_font(10)

    draw.text(
        (pad, pad),
        "TAILOR-TEC SETTINGS GUI V2 // OVERSEER SMOOTH STENCIL SVGs (v2 REVISED — NO SCANLINES)",
        fill=fg_primary,
        font=f_title,
    )
    draw.text(
        (pad, pad + 24),
        "13 Module Icons [ON 64px | OFF 64px | ON 32px | OFF 32px]  •  12 UI Glyphs [48px | 24px]  •  PowerToys.Settings.ico [128..16px]",
        fill=fg_mid,
        font=f_sub,
    )
    draw.line([(pad, pad + 48), (width - pad, pad + 48)], fill=line_dim, width=1)

    y = pad + title_h
    for idx, (aid, label, _key, ported) in enumerate(MODULE_SPECS):
        r = idx // cols
        c = idx % cols
        cx = pad + c * (card_w + 12)
        cy = y + r * (card_h + 12)
        draw.rectangle([cx, cy, cx + card_w, cy + card_h], fill=bg_panel, outline=line_dim)
        tag = "INSTALLED" if ported else "PLANNED"
        draw.text((cx + 8, cy + 6), f"{idx:02d} {label}", fill=fg_primary, font=f_sub)
        draw.text((cx + card_w - 64, cy + 7), tag, fill=fg_mid if ported else OVERSEER["warn"], font=f_tiny)

        acc_meta = manifest_icons[aid].get("accent")
        acc64 = masks64[acc_meta["id"]] if acc_meta else None
        acc32 = masks32[acc_meta["id"]] if acc_meta else None
        acc_on = hex_to_rgb(acc_meta["colorOn"]) if acc_meta else None
        acc_off = hex_to_rgb(acc_meta["colorOff"]) if acc_meta else None

        on64 = composite_icon(masks64[aid], bg_void, fg_primary, acc64, acc_on)
        off64 = composite_icon(masks64[aid], fg_mid, bg_raised, acc64, acc_off)
        on32 = composite_icon(masks32[aid], bg_void, fg_primary, acc32, acc_on)
        off32 = composite_icon(masks32[aid], fg_mid, bg_raised, acc32, acc_off)

        sheet.paste(on64, (cx + 12, cy + 28))
        draw.rectangle([cx + 12, cy + 28, cx + 75, cy + 91], outline=OVERSEER["fg_hot"])
        sheet.paste(off64, (cx + 88, cy + 28))
        draw.rectangle([cx + 88, cy + 28, cx + 151, cy + 91], outline=line_dim)
        sheet.paste(on32, (cx + 168, cy + 44))
        draw.rectangle([cx + 168, cy + 44, cx + 199, cy + 75], outline=OVERSEER["fg_hot"])
        sheet.paste(off32, (cx + 212, cy + 44))
        draw.rectangle([cx + 212, cy + 44, cx + 243, cy + 75], outline=line_dim)

        draw.text((cx + 26, cy + 96), "ON 64", fill=fg_mid, font=f_tiny)
        draw.text((cx + 98, cy + 96), "OFF 64", fill=fg_mid, font=f_tiny)
        draw.text((cx + 170, cy + 96), "ON32", fill=fg_mid, font=f_tiny)
        draw.text((cx + 212, cy + 96), "OF32", fill=fg_mid, font=f_tiny)

    y += mod_rows * card_h + (mod_rows - 1) * 12 + 18
    draw.text((pad, y + 6), "12 UI GLYPHS (ATLAS INDICES 13..24) + ACCENT SLOT 25 (color_picker_accent)", fill=fg_primary, font=f_sec)
    draw.line([(pad, y + 26), (width - pad, y + 26)], fill=line_dim, width=1)
    y += ui_hdr_h

    for i, (aid, label) in enumerate(UI_GLYPH_SPECS):
        r = i // ui_cols
        c = i % ui_cols
        cx = pad + c * (ui_card_w + 10)
        cy = y + r * (ui_card_h + 10)
        draw.rectangle([cx, cy, cx + ui_card_w, cy + ui_card_h], fill=bg_panel, outline=line_dim)
        draw.text((cx + 8, cy + 6), f"{13+i} {label}", fill=fg_primary, font=f_tiny)
        g48 = tint_alpha(masks64[aid].resize((48, 48), Image.Resampling.LANCZOS), fg_primary, bg_raised)
        sheet.paste(g48, (cx + 14, cy + 28))
        draw.rectangle([cx + 14, cy + 28, cx + 61, cy + 75], outline=line_dim)

        g24_gold = tint_alpha(masks32[aid].resize((24, 24), Image.Resampling.LANCZOS), fg_primary, bg_raised)
        g24_mid = tint_alpha(masks32[aid].resize((24, 24), Image.Resampling.LANCZOS), fg_mid, bg_void)
        sheet.paste(g24_gold, (cx + 80, cy + 26))
        sheet.paste(g24_mid, (cx + 80, cy + 56))
        draw.text((cx + 112, cy + 32), "24px", fill=fg_mid, font=f_tiny)
        draw.text((cx + 112, cy + 62), "mid", fill=fg_mid, font=f_tiny)
        draw.text((cx + 14, cy + 84), aid, fill=line_dim, font=f_tiny)

    y += ui_rows * ui_card_h + (ui_rows - 1) * 10 + 18
    draw.text((pad, y + 6), "ASSET 26 // SETTINGS APP ICON (PowerToys.Settings.ico — OVERSEER)", fill=fg_primary, font=f_sec)
    draw.line([(pad, y + 26), (width - pad, y + 26)], fill=line_dim, width=1)
    y += app_hdr_h

    draw.rectangle([pad, y, width - pad, y + app_h], fill=bg_panel, outline=line_dim)
    px = pad + 26
    for sz in (128, 64, 48, 32, 24, 16):
        scaled = app_png.resize((sz, sz), Image.Resampling.LANCZOS)
        py = y + (app_h - 24 - sz) // 2 + 4
        sheet.paste(scaled, (px, py), scaled)
        draw.text((px, y + app_h - 22), f"{sz}px", fill=fg_mid, font=f_tiny)
        px += sz + 28

    light_x0 = px + 30
    draw.rectangle([light_x0, y + 14, width - pad - 14, y + app_h - 14], fill=(238, 241, 246), outline=line_dim)
    lpx = light_x0 + 22
    for sz in (64, 48, 32, 24, 16):
        scaled = app_png.resize((sz, sz), Image.Resampling.LANCZOS)
        py = y + (app_h - 24 - sz) // 2 + 4
        sheet.paste(scaled, (lpx, py), scaled)
        draw.text((lpx, y + app_h - 32), f"{sz}px", fill=(40, 50, 70), font=f_tiny)
        lpx += sz + 22
    draw.text((light_x0 + 22, y + 20), "LIGHT TASKBAR CHECK", fill=(50, 65, 90), font=f_tiny)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_path, format="PNG")
    print(f"Wrote QA contact sheet: {out_path} ({out_path.stat().st_size} bytes)")


def build_orca_html(
    inline_base_svgs: dict[str, str],
    inline_accent_svgs: dict[str, tuple[str, dict[str, str]]],
    app_png: Image.Image,
    out_path: Path,
) -> None:
    def prep_svg(xml_text: str) -> str:
        s = xml_text.replace('fill="#FFFFFF"', 'fill="currentColor"').replace('stroke="#FFFFFF"', 'stroke="currentColor"')
        s = s.replace('width="64" height="64"', 'class="ico-svg"')
        lines = [ln for ln in s.splitlines() if not ln.strip().startswith("<!--")]
        return "".join(ln.strip() for ln in lines)

    svgs_map = {aid: prep_svg(txt) for aid, txt in inline_base_svgs.items()}
    accents_map = {
        aid: {"svg": prep_svg(acc_xml), "colorOn": meta["colorOn"], "colorOff": meta["colorOff"]}
        for aid, (acc_xml, meta) in inline_accent_svgs.items()
    }

    app_buf = io.BytesIO()
    app_png.save(app_buf, format="PNG", optimize=True)
    app_b64 = base64.b64encode(app_buf.getvalue()).decode("ascii")

    modules_json = json.dumps(
        [
            {"idx": i, "id": aid, "label": lbl, "key": key, "ported": ported}
            for i, (aid, lbl, key, ported) in enumerate(MODULE_SPECS)
        ],
        separators=(",", ":"),
    )
    ui_json = json.dumps(
        [{"idx": 13 + i, "id": aid, "label": lbl} for i, (aid, lbl) in enumerate(UI_GLYPH_SPECS)],
        separators=(",", ":"),
    )
    svgs_json = json.dumps(svgs_map, separators=(",", ":"))
    accents_json = json.dumps(accents_map, separators=(",", ":"))

    html = f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>Settings GUI v2 — Final Overseer Stencil SVG Icons (v2 Revised)</title>
<style>
  * {{ box-sizing: border-box; }}
  html, body {{
    margin: 0;
    padding: 0;
    background: var(--background, #ffffff);
    color: var(--foreground, #171717);
    font-family: var(--font-sans, system-ui, -apple-system, Segoe UI, sans-serif);
    font-size: 13px;
    line-height: 1.45;
  }}

  .toolbar {{
    display: flex;
    flex-wrap: wrap;
    gap: 10px 16px;
    align-items: center;
    padding-bottom: 12px;
    margin-bottom: 12px;
    border-bottom: 1px solid var(--border, #e4e4e7);
  }}
  .ctrl-group {{ display: flex; align-items: center; gap: 6px; flex-wrap: wrap; }}
  .ctrl-label {{
    font-size: 11px;
    font-weight: 600;
    text-transform: uppercase;
    letter-spacing: 0.04em;
    color: var(--muted-foreground, #71717a);
  }}
  .btn {{
    appearance: none;
    border: 1px solid var(--border, #e4e4e7);
    background: var(--muted, #f4f4f5);
    color: var(--foreground, #171717);
    border-radius: var(--radius, 8px);
    padding: 4px 10px;
    font-size: 12px;
    font-weight: 500;
    cursor: pointer;
  }}
  .btn:hover {{ background: var(--accent, #e4e4e7); color: var(--accent-foreground, #171717); }}
  .btn.active {{
    background: var(--primary, #171717);
    color: var(--primary-foreground, #fafafa);
    border-color: var(--primary, #171717);
  }}

  /* Scoped Overseer Theme — NO CRT scanlines */
  .overseer-surface {{
    --ov-void: #08111F;
    --ov-panel: #0E1B30;
    --ov-raised: #152742;
    --ov-line: #2C4A78;
    --ov-mid: #8FA8CC;
    --ov-gold: #F5C518;
    --ov-hot: #FFF1B0;
    --ov-warn: #FF9F43;
    background: var(--ov-void);
    color: var(--ov-gold);
    border: 1px solid var(--ov-line);
    border-radius: var(--radius, 8px);
    padding: 16px;
    font-family: var(--font-mono, "Cascadia Mono", Consolas, "Courier New", monospace);
    margin-bottom: 14px;
  }}
  .sec-hdr {{
    display: flex;
    justify-content: space-between;
    align-items: baseline;
    gap: 12px;
    flex-wrap: wrap;
    padding-bottom: 8px;
    margin-bottom: 12px;
    border-bottom: 1px solid var(--ov-line);
    font-size: 11px;
    letter-spacing: 0.06em;
  }}
  .sec-title {{ font-weight: 700; font-size: 12px; color: var(--ov-gold); }}
  .sec-sub {{ color: var(--ov-mid); font-size: 10px; }}

  .icon-stack {{
    position: relative;
    display: inline-block;
    flex-shrink: 0;
  }}
  .icon-stack > svg {{
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    display: block;
  }}

  .grid-4x4 {{ display: grid; grid-template-columns: repeat(4, minmax(0, 1fr)); gap: 10px; }}
  .qs-tile {{
    aspect-ratio: 1 / 1;
    border: 1px solid var(--ov-line);
    background: var(--ov-raised);
    color: var(--ov-mid);
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 8px;
    padding: 10px 6px;
    cursor: pointer;
    user-select: none;
    text-align: center;
  }}
  .qs-tile:hover {{ border-color: var(--ov-hot); }}
  .qs-tile.on {{
    background: var(--ov-gold);
    color: var(--ov-void);
    border-color: var(--ov-hot);
    box-shadow: 0 0 0 2px rgba(245, 197, 24, 0.25);
  }}
  .qs-tile.missing {{
    background: var(--ov-panel);
    color: var(--ov-warn);
    border: 1px dashed var(--ov-warn);
  }}
  .qs-tile.missing .icon-stack {{ opacity: 0.35; }}
  .qs-tile.empty {{
    background: transparent;
    border: 1px dotted var(--ov-line);
    cursor: default;
    color: var(--ov-line);
    font-size: 9px;
  }}
  .qs-name {{ font-size: 10px; font-weight: 700; letter-spacing: 0.04em; line-height: 1.2; }}
  .qs-state {{ font-size: 9px; letter-spacing: 0.05em; opacity: 0.92; }}

  .revised-grid {{
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(195px, 1fr));
    gap: 10px;
  }}
  .mod-card {{
    background: var(--ov-panel);
    border: 1px solid var(--ov-line);
    padding: 10px;
    display: flex;
    flex-direction: column;
    gap: 8px;
  }}
  .mod-card.revised {{
    border-color: var(--ov-gold);
  }}
  .mod-card-hdr {{ display: flex; justify-content: space-between; font-size: 10px; font-weight: 700; }}
  .badge-rev {{
    font-size: 8px;
    color: var(--ov-void);
    background: var(--ov-gold);
    padding: 1px 4px;
    font-weight: 700;
  }}
  .mod-pair {{ display: flex; gap: 8px; justify-content: center; }}
  .mini-tile {{
    flex: 1;
    display: flex;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 4px;
    padding: 8px 4px;
    border: 1px solid var(--ov-line);
    font-size: 8px;
    letter-spacing: 0.05em;
  }}
  .mini-tile.on {{ background: var(--ov-gold); color: var(--ov-void); border-color: var(--ov-hot); }}
  .mini-tile.off {{ background: var(--ov-raised); color: var(--ov-mid); }}

  .ui-grid {{ display: grid; grid-template-columns: repeat(auto-fill, minmax(132px, 1fr)); gap: 8px; }}
  .ui-card {{
    background: var(--ov-panel);
    border: 1px solid var(--ov-line);
    padding: 10px 8px;
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: 8px;
  }}
  .ui-row {{ display: flex; align-items: center; gap: 12px; }}
  .ui-chip {{
    display: inline-flex;
    align-items: center;
    gap: 5px;
    padding: 3px 7px;
    background: var(--ov-raised);
    border: 1px solid var(--ov-line);
    color: var(--ov-gold);
    font-size: 9px;
    font-weight: 700;
  }}

  .app-strips {{ display: flex; flex-wrap: wrap; gap: 12px; }}
  .strip {{
    flex: 1 1 280px;
    padding: 14px 16px;
    border: 1px solid var(--ov-line);
    display: flex;
    align-items: flex-end;
    justify-content: space-around;
    gap: 10px;
  }}
  .strip.dark {{ background: #08111F; color: #8FA8CC; }}
  .strip.light {{ background: #EEF1F6; color: #334155; }}
  .strip-item {{ display: flex; flex-direction: column; align-items: center; gap: 4px; font-size: 9px; }}
  @media (max-width: 600px) {{ .grid-4x4 {{ grid-template-columns: repeat(2, minmax(0, 1fr)); }} }}
</style>
</head>
<body>
  <div class="toolbar">
    <div class="ctrl-group" id="scale-ctrls">
      <span class="ctrl-label">Inspect Scale</span>
      <button class="btn" data-scale="32">32px</button>
      <button class="btn active" data-scale="48">48px</button>
      <button class="btn" data-scale="64">64px</button>
    </div>
    <div class="ctrl-group">
      <button class="btn active" id="not-installed-btn">Preview NOT INSTALLED: ON</button>
    </div>
  </div>

  <div class="overseer-surface">
    <div class="sec-hdr">
      <span class="sec-title">5 REVISED ICONS // APPLIED FEEDBACK (SMOOTH STENCIL)</span>
      <span class="sec-sub">color_picker (continuous spoid + blue drop) • shortcut_guide • awake • mouse_without_borders • peek</span>
    </div>
    <div class="revised-grid" id="revised-grid"></div>
  </div>

  <div class="overseer-surface">
    <div class="sec-hdr">
      <span class="sec-title">OVERSEER // LIVE 4×4 STATUS GRID (LOCKED: NO CRT SCANLINES)</span>
      <span class="sec-sub">Click any installed tile to toggle ONLINE / OFFLINE</span>
    </div>
    <div class="grid-4x4" id="qs-grid"></div>
  </div>

  <div class="overseer-surface">
    <div class="sec-hdr">
      <span class="sec-title">ALL 13 MODULE ICONS + 12 UI GLYPHS</span>
      <span class="sec-sub">Atlas: icons@2x.png (512×256) / icons@1x.png (256×128) + color_picker_accent slot 25</span>
    </div>
    <div class="revised-grid" id="all-mods-grid" style="margin-bottom:14px;"></div>
    <div class="ui-grid" id="ui-grid"></div>
  </div>

  <div class="overseer-surface">
    <div class="sec-hdr">
      <span class="sec-title">ASSET 26 // PowerToys.Settings.ico (OVERSEER 16–256px)</span>
      <span class="sec-sub">Dark &amp; light Windows taskbar contrast preview</span>
    </div>
    <div class="app-strips">
      <div class="strip dark" id="app-dark"></div>
      <div class="strip light" id="app-light"></div>
    </div>
  </div>

<script>
const MODULES = {modules_json};
const UI_GLYPHS = {ui_json};
const SVGS = {svgs_json};
const ACCENTS = {accents_json};
const APP_ICON_URL = "data:image/png;base64,{app_b64}";
const REVISED_IDS = new Set(["color_picker", "shortcut_guide", "awake", "mouse_without_borders", "peek"]);

const state = {{
  scale: 48,
  showMissing: true,
  enabled: {{
    always_on_top: true,
    grab_and_move: false,
    shortcut_guide: true,
    awake: true,
    color_picker: true,
    file_explorer: true,
    power_display: true,
    mouse_without_borders: false,
    zoomit: false,
    window_hopper: false,
    peek: false,
    powerrename: false,
    image_resizer: false
  }}
}};

function makeIcon(id, size, fgHex, isOn) {{
  const wrap = document.createElement("span");
  wrap.className = "icon-stack";
  wrap.style.width = size + "px";
  wrap.style.height = size + "px";
  wrap.style.color = fgHex;
  wrap.innerHTML = SVGS[id];
  const acc = ACCENTS[id];
  if (acc) {{
    const span = document.createElement("span");
    span.style.color = isOn ? acc.colorOn : acc.colorOff;
    span.innerHTML = acc.svg;
    const accSvg = span.firstChild;
    accSvg.style.position = "absolute";
    accSvg.style.inset = "0";
    accSvg.style.width = "100%";
    accSvg.style.height = "100%";
    accSvg.style.color = isOn ? acc.colorOn : acc.colorOff;
    wrap.appendChild(accSvg);
  }}
  return wrap;
}}

function buildModCard(m) {{
  const card = document.createElement("div");
  const isRev = REVISED_IDS.has(m.id);
  card.className = "mod-card" + (isRev ? " revised" : "");
  card.innerHTML = `<div class="mod-card-hdr"><span>${{String(m.idx).padStart(2,"0")}} ${{m.label}}</span>${{isRev ? '<span class="badge-rev">REVISED</span>' : '<span style="color:#8FA8CC">OK</span>'}}</div>`;
  const pair = document.createElement("div");
  pair.className = "mod-pair";
  const on = document.createElement("div");
  on.className = "mini-tile on";
  on.appendChild(makeIcon(m.id, state.scale, "#08111F", true));
  on.insertAdjacentHTML("beforeend", "<span>ON</span>");
  const off = document.createElement("div");
  off.className = "mini-tile off";
  off.appendChild(makeIcon(m.id, state.scale, "#8FA8CC", false));
  off.insertAdjacentHTML("beforeend", "<span>OFF</span>");
  pair.appendChild(on); pair.appendChild(off);
  card.appendChild(pair);
  return card;
}}

function renderAll() {{
  const rev = document.getElementById("revised-grid");
  rev.innerHTML = "";
  MODULES.filter(m => REVISED_IDS.has(m.id)).forEach(m => rev.appendChild(buildModCard(m)));

  const qs = document.getElementById("qs-grid");
  qs.innerHTML = "";
  for (const m of MODULES) {{
    const isMissing = state.showMissing && !m.ported;
    const isOn = !isMissing && !!state.enabled[m.id];
    const tile = document.createElement("button");
    tile.type = "button";
    tile.className = "qs-tile" + (isMissing ? " missing" : (isOn ? " on" : ""));
    const color = isMissing ? "#8FA8CC" : (isOn ? "#08111F" : "#8FA8CC");
    tile.appendChild(makeIcon(m.id, 48, color, isOn));
    tile.insertAdjacentHTML("beforeend",
      `<span class="qs-name">${{m.label}}</span><span class="qs-state">${{isMissing ? "NOT INSTALLED" : (isOn ? "[ ONLINE ]" : "[ OFFLINE ]")}}</span>`);
    if (!isMissing) {{
      tile.addEventListener("click", () => {{
        state.enabled[m.id] = !state.enabled[m.id];
        renderAll();
      }});
    }}
    qs.appendChild(tile);
  }}
  for (let e = 0; e < 3; e++) {{
    const empty = document.createElement("div");
    empty.className = "qs-tile empty";
    empty.textContent = "( EMPTY )";
    qs.appendChild(empty);
  }}

  const all = document.getElementById("all-mods-grid");
  all.innerHTML = "";
  MODULES.forEach(m => all.appendChild(buildModCard(m)));

  const ug = document.getElementById("ui-grid");
  ug.innerHTML = "";
  for (const g of UI_GLYPHS) {{
    const card = document.createElement("div");
    card.className = "ui-card";
    const row = document.createElement("div");
    row.className = "ui-row";
    row.appendChild(makeIcon(g.id, 40, "#F5C518", false));
    row.appendChild(makeIcon(g.id, 20, "#8FA8CC", false));
    card.appendChild(row);
    const chip = document.createElement("span");
    chip.className = "ui-chip";
    chip.appendChild(makeIcon(g.id, 14, "#F5C518", false));
    chip.insertAdjacentHTML("beforeend", `<span>${{g.label}}</span>`);
    card.appendChild(chip);
    ug.appendChild(card);
  }}

  const darkStrip = document.getElementById("app-dark");
  const lightStrip = document.getElementById("app-light");
  if (!darkStrip.children.length) {{
    for (const sz of [16, 24, 32, 48, 64, 96]) {{
      darkStrip.insertAdjacentHTML("beforeend", `<div class="strip-item"><img src="${{APP_ICON_URL}}" width="${{sz}}" height="${{sz}}" alt="app icon ${{sz}}px"><span>${{sz}}px</span></div>`);
    }}
    for (const sz of [16, 24, 32, 48, 64]) {{
      lightStrip.insertAdjacentHTML("beforeend", `<div class="strip-item"><img src="${{APP_ICON_URL}}" width="${{sz}}" height="${{sz}}" alt="app icon ${{sz}}px"><span>${{sz}}px</span></div>`);
    }}
  }}
}}

document.querySelectorAll("#scale-ctrls button").forEach(btn => {{
  btn.addEventListener("click", () => {{
    document.querySelectorAll("#scale-ctrls button").forEach(b => b.classList.remove("active"));
    btn.classList.add("active");
    state.scale = parseInt(btn.dataset.scale, 10);
    renderAll();
  }});
}});
document.getElementById("not-installed-btn").addEventListener("click", (e) => {{
  state.showMissing = !state.showMissing;
  e.currentTarget.classList.toggle("active", state.showMissing);
  e.currentTarget.textContent = "Preview NOT INSTALLED: " + (state.showMissing ? "ON" : "OFF");
  renderAll();
}});

renderAll();
</script>
</body>
</html>
"""
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(html, encoding="utf-8")
    size_bytes = out_path.stat().st_size
    print(f"Wrote Orca HTML: {out_path} ({size_bytes} bytes = {size_bytes / 1024:.1f} KB)")
    if size_bytes >= 480 * 1024:
        raise RuntimeError(f"HTML size {size_bytes} exceeds 480 KB safety target!")


def build_app_icon(tmp_path: Path) -> Image.Image:
    """Compose the app icon master and write app_icon.png + PowerToys.Settings.ico.

    Returns the 256x256 RGBA app icon.
    """
    for required in (UPSTREAM_APP_ICON, APP_ICON_OVERLAY_SVG):
        if not required.exists():
            raise FileNotFoundError(f"Missing app icon source: {required}")

    size = APP_ICON_MASTER_SIZE

    # Base layer: upstream PowerToys icon, cropped to its artwork, 80% of the canvas, centred.
    upstream = Image.open(UPSTREAM_APP_ICON).convert("RGBA")
    bbox = upstream.split()[3].getbbox()
    if bbox is None:
        raise RuntimeError(f"Upstream app icon has no visible pixels: {UPSTREAM_APP_ICON}")
    base_px = round(size * APP_ICON_BASE_FRACTION)
    base = upstream.crop(bbox).resize((base_px, base_px), Image.Resampling.LANCZOS)
    master = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    offset = (size - base_px) // 2
    master.alpha_composite(base, (offset, offset))

    # Overlay layer: tape measure, rasterized from SVG and drawn over the base.
    overlay_html = tmp_path / "app_icon_overlay.html"
    overlay_html.write_text(
        "<!DOCTYPE html><html><body style='margin:0;background:transparent;overflow:hidden'>"
        f"<img src='{APP_ICON_OVERLAY_SVG.as_uri()}' width='{size}' height='{size}' style='display:block'>"
        "</body></html>",
        encoding="utf-8",
    )
    overlay = run_browser_capture(overlay_html, tmp_path / "app_overlay_raw.png", size, size)
    master.alpha_composite(overlay)

    app256 = master.resize((256, 256), Image.Resampling.LANCZOS)
    app256.save(HERE / "app_icon.png", format="PNG")

    frames = [master.resize((s, s), Image.Resampling.LANCZOS) for s in ICO_SIZES]
    frames[-1].save(
        HERE / "PowerToys.Settings.ico",
        format="ICO",
        sizes=[(s, s) for s in ICO_SIZES],
        append_images=frames[:-1],
    )
    print(f"Wrote app_icon.png and PowerToys.Settings.ico ({', '.join(map(str, ICO_SIZES))} px)")
    return app256


def main() -> None:
    parser = argparse.ArgumentParser(description="Build Settings GUI v2 icon atlases and app icon from ./svg/*.svg")
    parser.add_argument("--app-only", action="store_true", help="Rebuild only app_icon.png and PowerToys.Settings.ico")
    parser.add_argument("--qa", type=Path, default=None, help="Optional output path for QA contact sheet PNG")
    parser.add_argument("--orca-html", type=Path, default=None, help="Optional output path for inline Orca HTML review board")
    args = parser.parse_args()

    if args.app_only:
        if args.qa is not None or args.orca_html is not None:
            parser.error("--qa and --orca-html need the atlas build; drop --app-only")
        with tempfile.TemporaryDirectory() as tmp:
            build_app_icon(Path(tmp))
        return

    all_ids = [s[0] for s in MODULE_SPECS] + [s[0] for s in UI_GLYPH_SPECS]
    assert len(all_ids) == 25

    slot_items: list[tuple[str, str]] = []  # (slot_id, svg_xml)
    base_svgs: dict[str, str] = {}
    accent_svgs: dict[str, tuple[str, dict[str, str]]] = {}
    accent_slots: list[tuple[str, str, str, dict[str, str]]] = []  # (parent_id, accent_id, xml, colors)

    for aid in all_ids:
        svg_path = SVG_DIR / f"{aid}.svg"
        if not svg_path.exists():
            raise FileNotFoundError(f"Missing source SVG: {svg_path}")
        raw_xml = svg_path.read_text(encoding="utf-8")
        base_xml, accent_info = split_svg_layers(raw_xml)
        base_svgs[aid] = base_xml
        slot_items.append((aid, base_xml))
        if accent_info is not None:
            acc_xml, acc_name = accent_info
            colors = ACCENT_PALETTE.get(acc_name, ACCENT_PALETTE["blue"])
            acc_id = f"{aid}_accent"
            accent_svgs[aid] = (acc_xml, colors)
            accent_slots.append((aid, acc_id, acc_xml, colors))

    for _parent_id, acc_id, acc_xml, _colors in accent_slots:
        slot_items.append((acc_id, acc_xml))

    for extra_id in EXTRA_SLOT_IDS:
        extra_path = SVG_DIR / f"{extra_id}.svg"
        if not extra_path.exists():
            raise FileNotFoundError(f"Missing source SVG: {extra_path}")
        raw_xml = extra_path.read_text(encoding="utf-8")
        base_xml, _ = split_svg_layers(raw_xml)
        base_svgs[extra_id] = base_xml
        slot_items.append((extra_id, base_xml))

    assert len(slot_items) <= 32, f"Too many atlas slots ({len(slot_items)} > 32)"

    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        cells = []
        for idx in range(32):
            if idx < len(slot_items):
                slot_id, xml_text = slot_items[idx]
                temp_svg = tmp_path / f"{idx:02d}_{slot_id}.svg"
                temp_svg.write_text(xml_text, encoding="utf-8")
                cells.append(f'<div class="c"><img src="{temp_svg.as_uri()}" width="128" height="128"></div>')
            else:
                cells.append('<div class="c"></div>')

        grid_html = tmp_path / "atlas_grid.html"
        grid_html.write_text(
            "<!DOCTYPE html><html><head><style>"
            "html,body{margin:0;padding:0;background:transparent;overflow:hidden;}"
            ".g{display:grid;grid-template-columns:repeat(8,128px);grid-template-rows:repeat(4,128px);width:1024px;height:512px;}"
            ".c{width:128px;height:128px;display:block;}img{display:block;}"
            "</style></head><body><div class='g'>" + "".join(cells) + "</div></body></html>",
            encoding="utf-8",
        )
        sheet_img = run_browser_capture(grid_html, tmp_path / "atlas_raw.png", 1024, 512)

        atlas_2x = Image.new("RGBA", (512, 256), (0, 0, 0, 0))
        atlas_1x = Image.new("RGBA", (256, 128), (0, 0, 0, 0))
        masks64: dict[str, Image.Image] = {}
        masks32: dict[str, Image.Image] = {}
        manifest_icons: dict[str, dict] = {}

        for idx, (slot_id, _xml_text) in enumerate(slot_items):
            col = idx % 8
            row = idx // 8
            cell128 = sheet_img.crop((col * 128, row * 128, (col + 1) * 128, (row + 1) * 128))
            if cell128.split()[3].getbbox() is None:
                raise RuntimeError(f"Empty alpha for atlas slot {idx} ({slot_id})!")

            c64 = cell128.resize((64, 64), Image.Resampling.LANCZOS)
            c32 = cell128.resize((32, 32), Image.Resampling.LANCZOS)

            mask64 = Image.new("RGBA", (64, 64), (255, 255, 255, 0))
            mask64.putalpha(c64.split()[3])
            mask32 = Image.new("RGBA", (32, 32), (255, 255, 255, 0))
            mask32.putalpha(c32.split()[3])

            masks64[slot_id] = mask64
            masks32[slot_id] = mask32
            atlas_2x.paste(mask64, (col * 64, row * 64))
            atlas_1x.paste(mask32, (col * 32, row * 32))
            manifest_icons[slot_id] = {"col": col, "row": row, "index": idx}

        for parent_id, acc_id, _acc_xml, colors in accent_slots:
            acc_entry = manifest_icons[acc_id]
            manifest_icons[parent_id]["accent"] = {
                "id": acc_id,
                "col": acc_entry["col"],
                "row": acc_entry["row"],
                "index": acc_entry["index"],
                "colorOn": colors["colorOn"],
                "colorOff": colors["colorOff"],
            }

        atlas_2x.save(HERE / "icons@2x.png", format="PNG")
        atlas_1x.save(HERE / "icons@1x.png", format="PNG")

        manifest = {
            "version": 1,
            "cols": 8,
            "rows": 4,
            "cellSize": 32,
            "cellSize2x": 64,
            "smoothAlpha": True,
            "style": "Bold Industrial Stencil (SVG)",
            "palette": "overseer",
            "scanlines": False,
            "icons": manifest_icons,
        }
        (HERE / "icons.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        print(f"Wrote icons@2x.png, icons@1x.png, icons.json ({len(slot_items)} slots)")

        app256 = build_app_icon(tmp_path)

    if args.qa is not None:
        build_contact_sheet(masks64, masks32, manifest_icons, app256, args.qa)
    if args.orca_html is not None:
        build_orca_html(base_svgs, accent_svgs, app256, args.orca_html)


if __name__ == "__main__":
    main()
