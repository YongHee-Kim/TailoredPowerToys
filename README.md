> [!IMPORTANT]
> **TailoredPowerToys can't run at the same time as Microsoft PowerToys.** While one is running, the other won't start.
>
> Before you start this fork, exit Microsoft PowerToys from its tray icon and turn off **Run at startup** in its settings. The two also share some Windows registry keys, so turning a module off in one can remove its File Explorer menu or preview in the other. 

## Motivation

Recently, I've been experiencing silent PowerToys crashes and I also happens to started Gemini Pro subscription with no particular usecase. Since PowerToys is an open source and I only use small subset of its features, I decided to spend the surplus AI tokens on creating PowerToys fork, tailored for my needs.

## ✨ What's changed?

How this fork differs from [Microsoft PowerToys](https://github.com/microsoft/PowerToys):

- **No C#.** Everything is native C++, so you don't need the .NET SDK and the build is simpler to set up.
- **New UI.** The settings window and the module windows are rebuilt with Dear ImGui and native Windows drawing. They share one look, in dark and light.
- **All shortcuts in one place.** The main page of the settings window lists every shortcut. Click one to change it there, without opening the module's page. Conflicts turn red.
- **Fewer modules.** Only the ones I use are left. FancyZones, PowerToys Run, Command Palette and others are gone.
- **One new module.** Display Toggle switches between display modes with a shortcut.
- **A different Shortcut Guide.** It shows an app's shortcuts side by side on one sheet instead of in one long list. Your AI agent can [make a guide for any app](#-shortcuts-for-any-app-made-by-your-ai-agent).
- **Windows 11 only,** on x64 and ARM64. There is no installer, just a `.zip`.

Some modules do less than the originals. For example, File Explorer Add-ons handles only SVG, Markdown and PDF files. Settings that aren't in the settings window yet are changed in JSON files.

For the latest updates, see the [release notes](https://github.com/YongHee-Kim/TailoredPowerToys/releases).

### 🤝 Shortcuts for any app, made by your AI agent

Open the Shortcut Guide and it shows the shortcuts of the app you're using. If it has none for that app yet, your AI agent can make them. 

![The Shortcut Guide has no shortcuts for Unreal Editor. After Copy prompt and a run of an AI agent, it shows Unreal's shortcuts by editor, such as Sequencer, and a search for "camera" across all of them.](docs/media/shortcut-guide-ai.gif)

1. Press `Win+Shift+/` *(default shortcut)* in whiling the app is in focus and choose **Copy prompt**.
2. Paste it into an AI agent that can read files on your PC. The prompt tells it to look for your own key bindings first, then the app's defaults, then the official documentation.
3. The agent saves one file, and the guide shows the shortcuts right away. 

With a chat-only model, copy its reply and choose **Import from clipboard**. AI can make mistakes: shortcuts it couldn't confirm in the app's files or documentation should be marked with `(?)`.

### See the difference

**Overhauled UI**

![Changing the Color Picker shortcut. Microsoft PowerToys needs three clicks, through the module's page and a dialog. TailoredPowerToys needs one click on the main page.](docs/media/1-change-shortcut.gif)

**Find a clash**

![Two modules get the same shortcut in TailoredPowerToys. Both turn red, and one click on the reset icon clears the conflict.](docs/media/2-find-a-clash.gif)

**Searchable Shortcut Guide**

![The shortcuts for File Explorer: a long scrolling list in Microsoft PowerToys, one sheet with three columns in TailoredPowerToys.](docs/media/3-shortcut-guide.gif)

<details class="orca-details">
<summary>More: PowerRename, Image Resizer and Peek</summary>

**PowerRename**

![Replacing IMG_ with Trip_ in six file names, with a live preview in both versions.](docs/media/4-powerrename.gif)

**Image Resizer**

![Resizing six photos to fit 1200 x 1200 pixels in both versions.](docs/media/5-image-resizer.gif)

**Peek**

![Previewing a Markdown file and three photos in both versions.](docs/media/6-peek.gif)

</details>

## 🤖 Usage

Since it's fully vibecoded with only small effort, anyone can customize this to their liking with AI services. Feel free to fork this and start your own Tailored project.  

## 🔨 Utilities

TailoredPowerToys has 14 modules. Mouse Without Borders, Window Hopper and ZoomIt are off by default. Links to Microsoft's documentation describe the original modules, so details can differ.


| Module                                                                        | What it does                                                    |
| ----------------------------------------------------------------------------- | --------------------------------------------------------------- |
| [Always On Top](https://aka.ms/PowerToysOverview_AoT)                         | Keeps a window above the others                                 |
| [Awake](https://aka.ms/PowerToysOverview_Awake)                               | Keeps the PC awake                                              |
| [Color Picker](https://aka.ms/PowerToysOverview_ColorPicker)                  | Picks a color anywhere on the screen                            |
| [Display Toggle](https://github.com/YongHee-Kim/DisplayToggle)                | Switches between PC screen, second screen, extend and duplicate |
| [File Explorer Add-ons](https://aka.ms/PowerToysOverview_FileExplorerAddOns)  | SVG, Markdown and PDF previews; SVG and PDF thumbnails          |
| [Grab And Move](https://aka.ms/PowerToysOverview_GrabAndMove)                 | Moves and resizes windows from any point                        |
| [Image Resizer](https://aka.ms/PowerToysOverview_ImageResizer)                | Resizes images from File Explorer                               |
| [Mouse Without Borders](https://aka.ms/PowerToysOverview_MouseWithoutBorders) | Shares one mouse and keyboard between PCs                       |
| [Peek](https://aka.ms/PowerToysOverview_Peek)                                 | Previews the selected file                                      |
| [Power Display](https://aka.ms/PowerToysOverview_PowerDisplay)                | Controls monitor settings such as brightness                    |
| [PowerRename](https://aka.ms/PowerToysOverview_PowerRename)                   | Renames many files at once                                      |
| [Shortcut Guide](docs/specs/shortcut-guide.md)                                | Shows the shortcuts of the focused app and Windows              |
| [Window Hopper](https://aka.ms/PowerToysOverview_WindowHopper)                | Switches between the windows of one app                         |
| [ZoomIt](https://aka.ms/PowerToysOverview_ZoomIt)                             | Zooms, draws and records the screen                             |


## 📦 Installation

> [!WARNING]
> Exit Microsoft PowerToys first. The two can't run at the same time.

You need Windows 11 on x64 or ARM64. This fork keeps its own settings in `%LOCALAPPDATA%\TailoredPowerToys`.

### Option 1: Build it yourself (recommended)

Windows Defender SmartScreen can warn about downloaded files. Building it yourself avoids that.

1. Install Visual Studio 2022 (17.4 or later) or 2026 with the C++ desktop tools, the vcpkg component and the Windows 11 SDK (10.0.26100).
2. Get the code and build it:
   ```powershell
    git clone -b tailored https://github.com/YongHee-Kim/TailoredPowerToys.git
    cd TailoredPowerToys
    .\tools\build\build.cmd -Configuration Release
   ```
3. Run `PowerToys.exe` from `artifacts\bin\x64\Release`, or `artifacts\bin\ARM64\Release` on ARM64.

You can also give the [build guidelines](tools/build/BUILD-GUIDELINES.md) to an AI agent and let it do the build.

### Option 2: Download

1. Download the `.zip` for your PC (`x64` or `ARM64`) from [Releases](https://github.com/YongHee-Kim/TailoredPowerToys/releases) and extract it to a folder you want to keep.
2. The files are signed with a self-signed certificate, which Windows doesn't trust by default. To trust it, open `TailoredPowerToys-SigningCert.cer` from the same release and install it for the local machine under **Trusted Root Certification Authorities**. Windows will then trust anything signed with this certificate.
3. Run `PowerToys.exe`.

### Updating

Open the settings window and choose `About` &gt; `Update`. If you built it yourself, you can also pull the latest code and build again.

## 🛣️ Roadmap

- The [taskboard](TASKBOARD.md) has the details.



## 📄 License

[MIT](LICENSE). Third-party software is listed in [NOTICE.md](NOTICE.md).

## ❤️ Acknowledgements

I have been using PowerToys for years, and it has become an essential part of my daily workflows. I am truly grateful to everyone in the PowerToys Community for their hard work, generosity to create such a wonderful software and distribute for free. 