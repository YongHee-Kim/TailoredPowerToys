# Spec: Shortcut Guide

Shows the keyboard shortcuts of the focused app, and of Windows, in one window that works the same for every app.
It replaced the Direct2D V1 overlay, which only showed Windows shortcuts. Its look is defined in [visual-identity.md](visual-identity.md).

## Behaviour

- `Win+Shift+/` opens the guide. The same hotkey closes it. *Hold Win* (`use_legacy_press_win_key_behavior`) also works; the guide then closes when Win is released.
- The focused app is the first tab and Windows is the second. If no app has the focus (desktop, taskbar, Start, Search), only the Windows tab is shown.
- Contexts, such as Unreal's Sequencer, are listed on the left. The list is hidden when there is only one. The last context used in each app is remembered.
- The guide closes on Esc, on an outside click or when it loses the focus, unless it is pinned.
- Search covers all contexts, and matches names and keys. A single letter searches keys only.

| Key | Action |
|---|---|
| Tab / Shift+Tab | Next / previous context |
| Ctrl+Tab | Switch between the app and Windows |
| Up, Down, PgUp, PgDn | Scroll |
| Ctrl+P | Pin |
| Esc | Clear the search, then close |
| Enter / Ctrl+V | Copy the prompt / import from the clipboard, when the prompt is shown |

## When an app has no shortcuts

PowerToys does not search the app's files. The guide shows a prompt to copy into an AI model. The prompt names the executable, where to look, the format below, and the file to write.

- A model that can write files saves the JSON itself. The guide checks for the file every second and shows it.
- For a chat-only model, copy its reply and choose **Import from clipboard**. The import finds the JSON in the reply, and rejects invalid data and data for another app.
- A model that finds nothing writes `"status": "not_found"` with `attempts`. The guide shows that list and adds it to the retry prompt.

## Files

| File | Purpose |
|---|---|
| `%LOCALAPPDATA%\Microsoft\PowerToys\Shortcut Guide\apps\<exe name>.json` | The user's guides, in lower case without `.exe`. They win over bundled guides, and updates never change them. |
| `<install>\Assets\ShortcutGuide\Guides\*.json` | Bundled guides, converted once from the V2 YAML manifests (commit `598250776`). |
| `<install>\Assets\ShortcutGuide\Guides\index.json` | Maps an executable to a bundled guide. |
| `%LOCALAPPDATA%\Microsoft\PowerToys\Shortcut Guide\guide-state.json` | The last context used in each app. |

A user file that is broken, or that says `not_found`, does not hide a bundled guide.

## Guide format, version 1

```json
{
  "schemaVersion": 1,
  "app": { "name": "Example", "exe": ["example.exe"], "version": "2.1" },
  "status": "found",
  "sources": ["%APPDATA%\\Example\\keymap.json"],
  "contexts": [
    {
      "name": "Editor",
      "when": "When a document has focus",
      "sections": [
        {
          "name": "File",
          "shortcuts": [
            { "name": "Save", "keys": ["Ctrl+S"], "essential": true },
            { "name": "Close all", "keys": ["Ctrl+K Ctrl+W", "Alt+Shift+W"], "unverified": true }
          ]
        }
      ]
    }
  ],
  "attempts": []
}
```

- `status`: `found`, `partial` or `not_found`.
- `keys`: alternatives. `+` joins keys pressed together, and a space separates the steps of a sequence.
- `essential`: also listed at the top of its context. `unverified`: shown with `(?)`, because the model did not find it in the app's data.
- `attempts`: `{ "looked": "...", "result": "..." }`, for what the model tried.
- Unknown fields are ignored. Limits on size and count are in `GuideModel.cpp`.

## Settings

`Shortcut Guide\settings.json` uses `open_shortcutguide`, `use_legacy_press_win_key_behavior`, the `press_time` values and `disabled_apps`. The V1 values for theme and overlay opacity are ignored.

## Code

| File | Purpose |
|---|---|
| `GuideModel` | Format, key parsing, search and prompt. No Windows or UI code. |
| `GuideStore` | Finds, imports and saves guides. |
| `FocusedApp` | Finds the app behind the focused window. |
| `GuideWindow` | The Dear ImGui window. It shares the theme, fonts and JSON parser with `src/settings-ui/SettingsUI`. |

The window uses Direct3D's software renderer (WARP). Starting the graphics driver took about 300 ms of the time to open, and the window only draws when something changes.

For development, `PowerToys.ShortcutGuide.exe --exe <path> --guides-dir <folder>` shows the guide for any executable, with user guides from another folder.

Tests: `ShortcutGuide.UnitTests`. They also check every bundled guide.
