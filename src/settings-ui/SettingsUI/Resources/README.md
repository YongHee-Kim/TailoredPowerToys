# Settings GUI v2 — Icon & Visual Resources

Committed asset package for `PowerToys.Settings.exe` (`TS.5` icon deliverables).

The rules for using these icons, colours and fonts are in [visual-identity.md](../../../../docs/specs/visual-identity.md).

## Visual decisions

- **Theme / palette:** **Overseer**, with a dark and a light scheme. All values are in [visual-identity.md](../../../../docs/specs/visual-identity.md#3-colour). The dark ones, which the icons were drawn for:
  - `bg.void` `#08111F` | `bg.panel` `#0E1B30` | `bg.raised` `#152742`
  - `line.dim` `#2C4A78` | `fg.mid` `#8FA8CC` | `fg.primary` `#F5C518` | `fg.hot` `#FFF1B0`
  - `state.warn` `#FF9F43` | `state.error` `#FF5A4D`
- **CRT scanlines:** **Disabled / removed** (clean sharp Overseer surface).
- **Icon pipeline:** **Programmatic Bold Industrial Stencil SVGs** under [`svg/`](svg/) compiled by [`build_icons.py`](build_icons.py) into **Smooth Stencil** anti-aliased white-on-transparent alpha atlases (standard linear filtering; no 1-bit pixel snapping).
- **IP guardrails:** All icons are original geometric/industrial motifs with no game/brand characters, names, or logos.

## Asset Inventory (`8×4` Atlas — 27 Packed Slots)

| Index | Col, Row | ID | Category | Notes |
| ---: | :---: | --- | --- | --- |
| 0 | 0, 0 | `always_on_top` | Module | Rear window + front window + upright thumbtack |
| 1 | 1, 0 | `grab_and_move` | Module | Window title bar gripped by industrial hand |
| 2 | 2, 0 | `shortcut_guide` | Module | `[⇧]` above `[C][A]` + `+` + large `?` |
| 3 | 3, 0 | `awake` | Module | Forcibly-open bloodshot eye with lid clamps (4 bold mitered veins, refined after Codex review) |
| 4 | 4, 0 | `color_picker` | Module | Continuous-line spoid (base layer); pairs with slot `25` |
| 5 | 5, 0 | `file_explorer` | Module | Utility folder + octagonal magnifier |
| 6 | 6, 0 | `power_display` | Module | Segmented CRT bezel + octagonal sun & 8 rays |
| 7 | 7, 0 | `mouse_without_borders` | Module | Twin monitors + thin T-connector + large mouse |
| 8 | 0, 1 | `zoomit` | Module | Segmented octagonal magnifier + `+` crosshair |
| 9 | 1, 1 | `window_hopper` | Module | Two windows + overhead hop arrow |
| 10 | 2, 1 | `peek` | Module | 4 viewfinder corner brackets + simple file card (no eye) |
| 11 | 3, 1 | `powerrename` | Module | Pointed tag + eyelet + I-beam cursor |
| 12 | 4, 1 | `image_resizer` | Module | Picture frame + mountain + diagonal resize arrow |
| 13–24 | 5,1–0,3 | `ui_gear`, `ui_keycap`, `ui_warning`, `ui_lock`, `ui_drag_grip`, `ui_back`, `ui_check`, `ui_cross`, `ui_hazard`, `ui_folder`, `ui_reset`, `ui_sound` | UI Glyph | Monochrome stencil chrome glyphs |
| 25 | 1, 3 | `color_picker_accent` | Accent | Blue droplet silhouette for `color_picker` (2-pass tint) |
| 26 | 2, 3 | `display_toggle` | Module | External monitor + laptop + swap arrows (14th module, Phase 12) |
| — | — | `PowerToys.Settings.ico` | App Icon | Upstream PowerToys icon + tape-measure overlay (`16, 20, 24, 32, 40, 48, 64, 96, 128, 256` px) |

## Generated Files

| File | Dimensions | Purpose |
| --- | --- | --- |
| `icons@2x.png` | `512×256` RGBA (`64×64` cells) | **Primary** smooth alpha mask atlas for `IconAtlas` (linear filtering) |
| `icons@1x.png` | `256×128` RGBA (`32×32` cells) | Compact 1× smooth alpha mask atlas |
| `icons.json` | JSON | Manifest (`cols`, `rows`, `cellSize`, `cellSize2x`, `smoothAlpha`, `palette`, `scanlines`, `icons`, `accent`) |
| `app_icon.png` | `256×256` RGBA | Master raster preview of the composed app icon (see below) |
| `PowerToys.Settings.ico` | Multi-res ICO | Embedded executable/window icon (`16..256` px) |

## App Icon Composition

`app_icon.png` and `PowerToys.Settings.ico` are composed by `build_app_icon()` in `build_icons.py` from a 512 px master:

1. **Base:** the unmodified upstream PowerToys icon [`upstream/PowerToys_2160x2160.png`](upstream/PowerToys_2160x2160.png) (from [`microsoft/PowerToys` `doc/images/icons/PowerToys icon/PNG`](https://github.com/microsoft/PowerToys/tree/main/doc/images/icons/PowerToys%20icon/PNG), MIT), cropped to its visible artwork, scaled to **80%** of the canvas (`APP_ICON_BASE_FRACTION`) and centred.
2. **Overlay:** [`svg/app_icon_tape.svg`](svg/app_icon_tape.svg), a flexible tailor's tape measure drawn over the base. The tape runs in a loose wave from a metal tip on the base icon's top-left corner to its case on the base icon's right edge, raised 15% of the canvas above its bottom-right corner (`CASE_RAISE`). The tape stands for the "tailored" PowerToys build. The SVG is **generated** by [`make_app_icon_tape.py`](make_app_icon_tape.py) (wave amplitude/periods, tape width, tick spacing are constants there), because ticks must follow the curve's arc length.

## Runtime Contract for `IconAtlas` (`TS.8`) — 2-Pass Accent Layer

All atlas cells are pure `#FFFFFF` with smooth anti-aliased alpha. Draw each icon tinted to its state colour (`#08111F` on gold `ON` tiles, `#8FA8CC` on navy `OFF` tiles, `#F5C518` for active UI glyphs) using standard **linear** sampling (`D3D11_FILTER_MIN_MAG_MIP_LINEAR`).

When an entry in `icons.json` contains an `"accent"` object (currently `color_picker`), render a second pass on top at the exact same rectangle using the accent cell tinted to `colorOn` (`#005CE6` on gold `ON` tiles) or `colorOff` (`#38B6FF` on navy `OFF` tiles):

```json
"color_picker": {
  "col": 4,
  "row": 0,
  "index": 4,
  "accent": {
    "id": "color_picker_accent",
    "col": 1,
    "row": 3,
    "index": 25,
    "colorOn": "#005CE6",
    "colorOff": "#38B6FF"
  }
}
```

## Regenerating Assets

Requirements: **Python 3.10+**, **Pillow**, and **Google Chrome** (preferred) or **Microsoft Edge**.

`svg/*.svg` and `upstream/PowerToys_2160x2160.png` are the source of truth (never overwritten by `build_icons.py`). After editing any SVG:

```powershell
python src\settings-ui\SettingsUI\Resources\build_icons.py
```

To rebuild only `app_icon.png` and `PowerToys.Settings.ico` (atlases untouched), e.g. after changing the tape:

```powershell
python src\settings-ui\SettingsUI\Resources\make_app_icon_tape.py
python src\settings-ui\SettingsUI\Resources\build_icons.py --app-only
```

Optional review outputs (write outside the repo so scratch images aren't committed):

```powershell
python src\settings-ui\SettingsUI\Resources\build_icons.py --qa <contact_sheet.png> --orca-html <review.html>
```

## Fonts

| File | Size | Purpose | License |
| --- | --- | --- | --- |
| `ShareTechMono-Regular.ttf` | `43,272` B | Primary monospace UI font (`RCDATA` embedded; `FontDataOwnedByAtlas = false`) | SIL OFL 1.1 (see `NOTICE.md`) |
| `VT323-Regular.ttf` | `153,116` B | Display/header font (`RCDATA` embedded; `FontDataOwnedByAtlas = false`) | SIL OFL 1.1 (see `NOTICE.md`) |
| `DNFForgedBlade-Light.ttf` | `5,097,172` B | Korean text in both fonts. Not embedded: the build copies it to `Assets\SettingsUI\Fonts`, and all windows that use `Fonts.cpp` share it | Free to use and distribute, but **not modified**: don't subset or convert it (see `NOTICE.md`) |
