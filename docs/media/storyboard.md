# UI demo storyboard

Compares Microsoft PowerToys 0.102 with TailoredPowerToys. One GIF per scene, so each loads and loops on its own in the README. The full video, `demo.mp4`, joins all scenes.

**Rules**

- Same task, same demo files, same window size where the app allows it.
- The original always takes its shortest route. The step counter counts clicks on screen, not keys.
- The original has a blue label and comes first or on the left. TailoredPowerToys has a yellow label.
- Only modules that both versions have. Not shown: Always On Top, Awake, Grab And Move, Window Hopper and ZoomIt (little or no window of their own), Mouse Without Borders (its page shows a security key), Color Picker and Power Display (they need the runner or change the monitor), File Explorer Add-ons (they show inside File Explorer).

| File | Scene | Microsoft PowerToys | TailoredPowerToys | Text on screen |
| --- | --- | --- | --- | --- |
| `1-change-shortcut.gif` | **Change a shortcut** (main page) | Home > Color Picker page > edit > press keys > Save | Click the shortcut > press keys | "3 clicks, a page and a dialog" / "1 click, on the main page" |
| `2-find-a-clash.gif` | **Find a clash** (main page) | Not shown | Give Power Display the same keys. Both shortcuts turn red. One click resets it | "Clashes turn red right away" / "One click resets it" |
| `3-shortcut-guide.gif` | **Shortcut Guide** for File Explorer | Scroll through the list | All shortcuts on one sheet, then search | "One long list" / "One sheet, no scrolling", "Type to search" |
| `4-powerrename.gif` | **PowerRename** | Replace `IMG_` with `Trip_` | The same | "Live preview" / "Same live preview, new look" |
| `5-image-resizer.gif` | **Image Resizer** | Set 1200 x 1200, resize | The same | "Icons mark the size fields" / "The size is spelled out in words" |
| `6-peek.gif` | **Peek** | A Markdown file, then photos | The same | "Preview of Markdown and photos" / "Same files, no browser engine" |

The original also warns about shortcut conflicts and can search in its Shortcut Guide. Some of its labels are in Korean because they follow the Windows language.

## Shortcut Guide with an AI agent

`shortcut-guide-ai.mp4` and `shortcut-guide-ai.gif`. A separate clip of TailoredPowerToys only; it is not part of `demo.mp4`.

| Step | On screen | Text |
| --- | --- | --- |
| 1 | The guide has no shortcuts for Unreal Editor. Click **Copy prompt** | "No guide for this app yet? Copy the prompt" |
| 2 | Drawn card: prompt > AI agent > `unrealeditor.json` | "Paste it into your AI agent", "The agent's working time is cut" |
| 3 | The file is saved and the open guide shows it | "The shortcuts appear when the file is saved" |
| 4 | Open the Sequencer group | "Pick the editor you work in" |
| 5 | Search for "camera" | "Or search all of them" |

The shortcuts come from a guide that an AI agent made for a real Unreal Editor. For the clip, it was saved earlier and copied in at step 3, without its source paths, version and two groups. The guide was opened with `--exe` and an example install path, not over a running editor.
