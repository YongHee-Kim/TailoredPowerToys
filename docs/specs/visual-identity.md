# Visual identity

The look of every window in TailoredPowerToys: settings and tools. Follow it for new windows and when you change an old one.

The reference implementations are the settings window (`src/settings-ui/SettingsUI`) and the [Shortcut Guide](shortcut-guide.md). The style is called **Overseer**. If this document and an older spec disagree, this document is right.

| Dark | Light |
| --- | --- |
| ![Settings window, dark](visual-identity/settings.png) | ![Settings window, light](visual-identity/settings-light.png) |

## 1. Principles

1. **Everything on one page.** Show the content in columns. Don't use tabs or pages unless the content has real contexts.
2. **Quiet by default, one accent for what matters.** Navy surfaces with pale text, or pale blue surfaces with navy text. The accent means a heading, "on", selected, or the main action. If everything has it, nothing does.
3. **Controls show their state.** A switch shows on or off. Don't write the state next to it.
4. **Keys look like keys.** Show a shortcut as keycaps, never as text, unless it stands in a table or a sentence.
5. **Still when idle.** No decoration that moves, no scanlines, no glow.

## 2. Start here

Use the shared code. Don't copy values or drawing code into a module.

| You need | Use | File |
| --- | --- | --- |
| Colours, light or dark, title bar, live change. For any window, with or without ImGui | `Overseer::Current`, `ApplyWindowChrome`, `OnWindowMessage` | `src/common/Themes/overseer.h` |
| The same for ImGui, plus its style | `Theme::GetOverseerPalette`, `ApplyOverseerStyle`, `ApplyOverseerWindowChrome`, `OnWindowMessage` | `Theme.h` |
| Fonts | `AppFonts::LoadEmbeddedFonts`, `Body()`, `Display()` | `Fonts.h` |
| Sizes, column layout, opacity | `Panel::k…`, `CountColumns`, `FlowColumns` | `PanelLayout.h` |
| Switch, slider, heading, label and value, hint, tag, toggle button, dialog, main button, keycaps, `...` for long text | `Views::Widgets::…` | `Views/Widgets.h` |
| Icons | `IconAtlas` | `IconAtlas.h` |

Files without a folder are in `src/settings-ui/SettingsUI`. Everything but the icons is independent of the settings app, so any module can use it.

**ImGui window** (example: `src/modules/powerdisplay/PowerDisplay`):

1. In the `.vcxproj`, import `$(RepoRoot)src\settings-ui\SettingsUI\VisualIdentity.props` right before `Microsoft.Cpp.targets`. It compiles the theme, fonts and widgets, embeds the font files (resource ids 202 and 203) and links the libraries.
2. Call `ApplyOverseerWindowChrome(hwnd)` before you show the window. After `ImGui::CreateContext()`, call `LoadEmbeddedFonts` and `ApplyOverseerStyle(dpiScale)`. Call `ApplyOverseerStyle` again on `WM_DPICHANGED`.
3. Call `Theme::OnWindowMessage` for every message. When it returns true the scheme has changed: call `ApplyOverseerStyle` before the next frame and draw.
4. Clear the frame with `bgVoid`.
5. Draw only when something changes (section 9).

**GDI window** (example: `src/runner/bug_report_dialog.cpp`): embed `VisualIdentityFonts.rc`, use `overseer.h`, and get fonts from `LoadGdiFonts` and `CreateGdiFont` in `src/common/Themes/overseer_gdi.h`.

**Direct2D window** (example: `src/modules/colorPicker/ColorPickerUI`): the same, with `LoadFontCollection` in `overseer_dwrite.h`.

## 3. Colour

There is one colour family, Overseer, with a dark and a light scheme.

**One setting for all windows.** The user picks it in the settings window under `Main` > `Appearance` > `Color scheme`: `Same as Windows` (default), `Light` or `Dark`. It is saved as `"theme"` in the general `settings.json`, with the value `system`, `light` or `dark`. Don't add a scheme setting to a module. Open windows change at once, without a restart: the settings window sends the message `PowerToys_ColorSchemeChanged`, and Windows sends `WM_SETTINGCHANGE`.

**Later:** a choice between colour families. Three more are drawn in [color-schemes.html](visual-identity/color-schemes.html) (open it in a browser). They aren't in the code, and there is no setting for them.

| Token | Dark | Light | Use |
| --- | --- | --- | --- |
| `bgVoid` | `#08111F` | `#E6EDF7` | Window, title bar |
| `bgPanel` | `#0E1B30` | `#F7FAFE` | Left list, dialogs, menus, tooltips, toasts, modifier keycaps, hovered row |
| `bgRaised` | `#152742` | `#D3DFF0` | Buttons, text fields, main keycaps, hovered list item |
| `lineDim` | `#2C4A78` | `#93AACB` | Lines and borders. **Never text** (2:1) |
| `fgMid` | `#8FA8CC` | `#3A5074` | Labels, hints, secondary text, anything that is off |
| `fgPrimary` | `#F5C518` | `#1A47A0` | Accent for text and lines: headings, open menu, the row that waits for keys |
| `fgHot` | `#FFF1B0` | `#0B1A33` | Body text, values, focus outline |
| `accentFill` | `#F5C518` | `#F5C518` | Accent as a fill: main button, switch that is on, selected item |
| `accentHover` | `#FFF1B0` | `#FFD84A` | Main button under the mouse |
| `onAccent` | `#08111F` | `#08111F` | Text and knobs on `accentFill` |
| `accentEdge` | `#F5C518` | `#1A47A0` | Outline around `accentFill` |
| `stateWarn` | `#FF9F43` | `#7D4E00` | It works, but look at this: taken by another app, not connected |
| `stateError` | `#FF5A4D` | `#B5123B` | It failed or it clashes: write error, two shortcuts with the same keys |
| `scrim` | `#08111F`, 72 % | `#0B1A33`, 60 % | Dims the window behind a dialog |

Yellow text can't be read on a light window. That is why the light scheme has blue headings and uses yellow only as a fill with a blue edge.

Contrast of text on each background:

| | Dark: `bgVoid` | `bgPanel` | `bgRaised` | Light: `bgVoid` | `bgPanel` | `bgRaised` |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `fgHot` | 16.6 | 15.2 | 13.2 | 14.7 | 16.6 | 12.9 |
| `fgPrimary` | 11.6 | 10.6 | 9.2 | 7.3 | 8.2 | 6.4 |
| `fgMid` | 7.8 | 7.1 | 6.2 | 6.9 | 7.8 | 6.0 |
| `stateWarn` | 9.3 | 8.4 | 7.3 | 6.0 | 6.8 | 5.3 |
| `stateError` | 6.1 | 5.6 | 4.9 | 5.7 | 6.4 | 5.0 |

`onAccent` on `accentFill` is 11.6 in both.

Rules:

- Never write a hex value in a view. Use a token. The code colours in Peek are the exception; they have a value for each scheme.
- Read the palette when you draw. Don't keep a colour, brush or pen over a scheme change.
- Text has a contrast of at least 4.5:1.
- Colour is never the only sign. Pair it with a shape, an icon or words: filled or outlined, a dot or a ring, a warning icon.
- Something that is off but can still be used fades to `offAlpha` of the scheme (0.75 on dark, 0.85 on light, so the text stays above 4.5:1). Something that can't be used fades to `kUnavailableAlpha` (0.45).
- `ImGui::TextDisabled` is fainter than `fgMid`. Don't use it for something the user has to read. Use `Widgets::Hint`.
- The Color Picker icon has a blue drop in both schemes.

## 4. Type

| Role | Font | Size | Colour |
| --- | --- | ---: | --- |
| Body, labels, keys, buttons | Share Tech Mono | 15 | `fgHot` or `fgMid` |
| Section heading | VT323 | 21 (`kHeadingSize`) | `fgPrimary`, or `fgMid` when the section is off |
| Header menu and tabs, brand line | VT323 | 22 | `fgMid`, or `fgPrimary` when open |
| Page title (guide only) | VT323 | 30 | `fgPrimary` |

- Sizes are logical pixels. Multiply everything by the monitor scale.
- Share Tech Mono and VT323 are embedded. Korean text, in headings too, uses **DNF Forged Blade Light**, a file in `Assets\SettingsUI\Fonts` that all windows share. Don't use its Medium or Bold: they look like bold text at 15 px.
- Segoe UI and Malgun Gothic fill in the characters that are still missing.
- Use VT323 only for headings. It is hard to read at body size.
- No bold, no italics, no letter spacing.

## 5. Window frame

```
┌ title bar (bgVoid, border lineDim) ──────────────────────┐
│ header 48   menus or tabs │ search             status    │
├───────────┬──────────────────────────────────────────────┤
│ list 232  │ content: 18 × 14 padding                     │
│ (bgPanel) │ up to 3 columns, 290 wide or more, 28 apart  │
│ rows 32   │ heading 21 + line, rows 30                   │
├───────────┴──────────────────────────────────────────────┤
│ footer 36   hint                            main button  │
└──────────────────────────────────────────────────────────┘
```

- The left list is always 232 px, in every window, and the user can't resize it. Leave it out if there is nothing to list.
- A small window with one column of sections has no header and no list, but it keeps the footer. The Mouse Without Borders pairing window is the example.
- One pixel of `lineDim` separates header, list, content and footer. Nothing else has a frame around it.
- The footer has a hint at the left in `fgMid` and buttons at the right.
- Every window has a minimum size at which nothing overlaps. The content scrolls, the frame doesn't.
- Corners: 2 px. Keycaps: 3 px. No shadows, no gradients.

## 6. Components

**Switch.** 24 × 14. On is a yellow box with a dark knob at the right. Off is an outline with an `fgMid` knob at the left. Use it for every setting that is on or off, not a checkbox. Menus use a check mark instead. A list where the user picks files keeps checkboxes.

**Slider.** A thin line, filled up to the knob, with the value as text at the right. `Widgets::Slider`.

**Tag.** A short fact in an outline, like `DDC/CI`. It isn't a button. `Widgets::Tag`.

**Toggle button.** A button that stays pressed, for a toolbar: `Wrap`, `Pin`. `Widgets::ToggleButton`.

**List item.** Icon 18, name, switch at the right edge. The whole row is the button.

**Section heading.** VT323 with a `lineDim` line under it, as wide as the column. `Widgets::SectionHeading`.

**Row.** Name at the left, value at the right. The whole row is the button. If the name gets less than 90 px, the value goes under it. An icon that resets the row appears only when the row differs from its default.

**Keycaps.** 23 high, 3 apart. `Win`, `Ctrl`, `Alt` and `Shift` are `bgPanel` with `fgMid` text. The last key is `bgRaised` with `fgHot` text. Order: Win, Ctrl, Alt, Shift, key. A clash turns the borders `stateError`, a key taken by another app turns them `stateWarn`, and a warning icon stands in front.

**Label and value.** Label in `fgMid`, values lined up in a second column in `fgHot`. No colon after the label. `Widgets::DetailRow`. In a form, the text field takes the place of the value.

**Buttons.** Outline `lineDim`, fill `bgRaised`, text `fgHot`. At least 120 wide in a dialog or footer. A window or dialog has at most **one** yellow button (`Widgets::PrimaryButton`): the action it is about. "Close" and "Cancel" are never yellow. A dialog that only informs has no yellow button.

**Link.** Underlined text, for something that opens outside the app.

**Search.** 420 wide in the header, no box around it. `Ctrl+F` puts the cursor there. Every word must match. `Esc` clears it.

**Menu.** Opens under its header button. Groups are separated by a line. A right-click menu holds only what makes sense for that one item.

**Tooltip.** Explains what the label can't. Wrap at 320 px. Don't repeat the label.

**Toast.** Bottom right, above the footer, for the result of an action. One short line. Border `fgPrimary`, or `stateError` for a failure.

**Progress.** A bar 6 px high under a line of text that says what is happening.

### Dialogs

![Dialog](visual-identity/dialog.png)

Use `Widgets::BeginDialog`.

- 640 wide, or 24 px narrower on each side than a small window. The height follows the content. The page behind it gets darker.
- The title bar names the dialog. Don't repeat the title inside.
- Buttons are at the bottom right: `Cancel` or `Close` first, then the main action. Extra actions are at the bottom left.
- The safe button (`Cancel` or `Close`) has the focus when the dialog opens, with a visible outline. `Enter` and `Space` press it. `Esc` closes the dialog.
- Ask for confirmation only when the user loses something. Show exactly what changes, and say if it can't be undone. Name the button after the action: `Reset`, not `OK` or `Yes`.

## 7. States

| State | Look |
| --- | --- |
| Hover, keyboard focus on a row | Fill `bgRaised` in the list, `bgPanel` with a `lineDim` border in the content |
| Keyboard focus on a button or field | `fgHot` outline (ImGui draws it) |
| Selected | Fill `accentFill`, edge `accentEdge`, text `onAccent` |
| Open menu or active tab | Text `fgPrimary`, bar of 3 px in `fgPrimary` under it |
| Waits for keys | `fgPrimary` border, fill `fgPrimary` at 12 %, prompt in `fgPrimary`, footer explains the keys |
| Off, still usable | `fgMid` name, content at `offAlpha` |
| Not available | `kUnavailableAlpha`, no switch, tooltip says why |
| Dragged | The item at half opacity, an `fgPrimary` line where it goes |

Everything that works with the mouse also works with the keyboard. Give `ImGuiButtonFlags_EnableNav` to an `InvisibleButton`, and draw its hover look when it has the focus and `io.NavVisible` is true.

## 8. Icons

- Original **Bold Industrial Stencil** icons: 64 × 64 grid, thick strokes, 45° corners, gaps like a stencil. One colour, no text, no gradients.
- Source is SVG in `Resources/svg`. `build_icons.py` packs them into the atlas. See the [resource notes](../../src/settings-ui/SettingsUI/Resources/README.md).
- Tint an icon with the colour of the text next to it. Sizes: 18 in the list, 14 in rows and the header.

## 9. Motion, sound and power

- An idle window draws nothing and uses almost no CPU. Draw a few frames after input or a change, then wait for messages. Turn off the blinking text cursor (`io.ConfigInputTextCursorBlink = false`) if it would keep a window awake.
- Move things only as an answer to the user, for 300 ms at most. Skip it when Windows has animations turned off (`SPI_GETCLIENTAREAANIMATION`).
- Sounds answer a direct action of the user, never a change from outside. They are made in code and listed in [sound-effects.md](sound-effects.md).

## 10. Words

- **Sentence case** for everything: `Reset keymap to default`. Names keep their own spelling: `Color Picker`, `GitHub`. `Go To Settings` keeps its capitals because the owner chose them.
- No words in capitals and no brackets as decoration. Not `[ CLOSE ]`, not `SAVED`, not `STATUS: UP TO DATE`.
- No text for a state that a switch already shows. Not `ONLINE` or `OFFLINE`.
- Say what happened and, if possible, what to do: `Couldn't save`, `Enter the name of the other PC.`
- A button says what it does: `Copy key`, `Check again`.
- End full sentences with a period. Labels, buttons and toasts have none.
- In the settings app, every string is in both `en-US.json` and `ko-KR.json`.
- **Flavour text** is allowed in two places only, the splash screen and the first lines of About: `TAILOR-TEC INDUSTRIES`. Keep it out of everything the user has to understand.

## 11. Things we don't use

- Characters, names, logos, fonts, sounds or screenshots from games or other brands. All artwork and text is our own. The one exception is the Korean font, DNF Forged Blade, which the owner chose and which is free to distribute.
- CRT scanlines, phosphor glow, flicker. For now also no choice of colour families (see section 3).
- Audio files.

## 12. Review checklist

- [ ] Uses the shared code from section 2. No hex colours or sizes copied into the view
- [ ] Title bar, window and first frame are `bgVoid`, with no white flash in dark
- [ ] Looks right in dark and in light, and changes while it is open
- [ ] At most one yellow button per window or dialog. `Cancel` or `Close` isn't yellow
- [ ] Dialog buttons at the bottom right, safe button focused, `Enter` and `Esc` work
- [ ] On and off settings are switches, without state text
- [ ] Every state has a second sign besides colour
- [ ] Sentence case, no brackets, no capitals, both languages
- [ ] Works with the keyboard only
- [ ] Looks right at 100 %, 125 % and 200 %, and at the minimum size
- [ ] Long names and Korean text don't overlap
- [ ] Idle CPU stays near 0

`VisualIdentityTests.cpp` in `SettingsUI.UnitTests` checks the contrast of both schemes, that the theme sets every ImGui colour, and the wording rules for both language files.

## 13. Status

Last review: 2026-12-23.

| Window | Follows this document |
| --- | --- |
| Settings window: list, shortcuts, menus, toasts, splash, About, Update, Reset keymap | Yes |
| Shortcut Guide | Yes. Its text is English only |
| Mouse Without Borders: Pair / Setup | Yes. Its text is English only |
| Power Display and its monitor numbers, PowerRename, Image Resizer, Peek, Color Picker editor and overlay, bug report | Yes. Their text is English only |
| ZoomIt options | Not used. In PowerToys, ZoomIt opens the settings window instead of its own dialogs |
| Error messages (`MessageBox`), file and folder pickers, File Explorer previews | Windows draws them, or they belong to File Explorer |
| Tray and Explorer menus | System menus. They keep the look of Windows |
